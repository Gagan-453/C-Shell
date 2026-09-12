/* Command execution: splits a parsed line into pipeline stages, applies
 * redirections, forks each stage into a job-controlled process group, and
 * waits for or backgrounds the result. */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>
#include "execute.h"
#include "hop.h"
#include "reveal.h"
#include "peek.h"
#include "locate.h"
#include "external.h"
#include "activities.h"
#include "resume.h"
#include "ping.h"
#include "spy.h"
#include "snoop.h"
#include "jobs.h"
#include "shell.h"

#define MAX_STAGES 256
#define MAX_REDIR  256
#define IOBUF      4096

/* Lets the foreground wait tell a timeout apart from any other EINTR. */
static volatile sig_atomic_t g_execute_alarm_fired = 0;

void execute_alarm_handler(int sig) {
    (void)sig;
    g_execute_alarm_fired = 1;
}

/* One pipeline stage: its words (argv) plus its own redirections. */
typedef struct {
    Token *words;
    int    nwords;
    char  *in_files[MAX_REDIR];
    int    nin;
    char  *out_files[MAX_REDIR];
    int    out_append[MAX_REDIR];
    int    out_fds[MAX_REDIR];
    int    nout;
} Stage;

static int is_builtin_name(const char *cmd) {
    return strcmp(cmd, "hop") == 0 || strcmp(cmd, "reveal") == 0 ||
           strcmp(cmd, "peek") == 0 || strcmp(cmd, "locate") == 0 ||
           strcmp(cmd, "activities") == 0 || strcmp(cmd, "resume") == 0 ||
           strcmp(cmd, "ping") == 0 || strcmp(cmd, "spy") == 0 ||
           strcmp(cmd, "snoop") == 0;
}

static int route_command(TokenList *tlist) {
    if (tlist->count == 0) return 0;

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0)             { execute_hop(tlist); return 0; }
    else if (strcmp(cmd, "reveal") == 0)     { execute_reveal(tlist); return 0; }
    else if (strcmp(cmd, "peek") == 0)       { execute_peek(tlist); return 0; }
    else if (strcmp(cmd, "locate") == 0)     { execute_locate(tlist); return 0; }
    else if (strcmp(cmd, "activities") == 0) { execute_activities(tlist); return 0; }
    else if (strcmp(cmd, "resume") == 0)     { execute_resume(tlist); return 0; }
    else if (strcmp(cmd, "ping") == 0)       { execute_ping(tlist); return 0; }
    else if (strcmp(cmd, "spy") == 0)        { execute_spy(tlist); return 0; }
    else if (strcmp(cmd, "snoop") == 0)      { execute_snoop(tlist); return 0; }
    else                                      return execute_external(tlist);
}

/* Concatenates every input file into one unlinked temp file and makes it
 * fd 0, so several `<` targets read as a single stream. */
static int apply_inputs(Stage *s, int *saved_stdin) {
    if (s->nin == 0) return 0;

    char tmpname[] = "/tmp/cshell_in_XXXXXX";
    int tmp = mkstemp(tmpname);
    if (tmp < 0) { fprintf(stderr, "cshell: no such file or directory\n"); return -1; }
    unlink(tmpname);

    for (int i = 0; i < s->nin; i++) {
        int fd = open(s->in_files[i], O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "cshell: no such file or directory\n");
            close(tmp);
            return -1;
        }
        char buf[IOBUF];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) {
            if (write(tmp, buf, (size_t)n) != n) break;
        }
        close(fd);
    }
    lseek(tmp, 0, SEEK_SET);

    *saved_stdin = dup(STDIN_FILENO);
    dup2(tmp, STDIN_FILENO);
    close(tmp);
    return 0;
}

/* Parks stdout in a temp file so finish_outputs() can fan it out to every
 * target afterwards. Only needed when there is more than one target. */
static int apply_outputs(Stage *s, int *saved_stdout, int *out_tmp) {
    if (s->nout == 0) return 0;

    char tmpname[] = "/tmp/cshell_out_XXXXXX";
    int tmp = mkstemp(tmpname);
    if (tmp < 0) { fprintf(stderr, "cshell: unable to create file for writing\n"); return -1; }
    unlink(tmpname);

    fflush(stdout);                     /* nothing buffered may leak into the file */
    *saved_stdout = dup(STDOUT_FILENO);
    dup2(tmp, STDOUT_FILENO);
    *out_tmp = tmp;
    return 0;
}

/* Restores stdout and copies the parked output into each target file. */
static void finish_outputs(Stage *s, int saved_stdout, int out_tmp) {
    if (s->nout == 0) return;

    fflush(stdout);
    dup2(saved_stdout, STDOUT_FILENO);
    close(saved_stdout);

    lseek(out_tmp, 0, SEEK_SET);
    char buf[IOBUF];
    ssize_t n;
    while ((n = read(out_tmp, buf, sizeof buf)) > 0) {
        for (int i = 0; i < s->nout; i++) {
            if (write(s->out_fds[i], buf, (size_t)n) != n) { /* ignore short write */ }
        }
    }
    close(out_tmp);
}

static void close_stage_outputs(Stage *s) {
    for (int b = 0; b < s->nout; b++) close(s->out_fds[b]);
}

/* Runs one stage in the current process: applies its redirections, then
 * execs it (external) or calls it inline and undoes them (builtin). */
static int run_stage(Stage *s) {
    int saved_stdin = -1, saved_stdout = -1, out_tmp = -1;

    if (apply_inputs(s, &saved_stdin) != 0) return 1;

    TokenList tl = { s->words, s->nwords, s->nwords, 0 };

    /* execve() replaces this process, so every fd must already be final
     * and every unneeded one closed before route_command() is reached. */
    if (s->nwords > 0 && !is_builtin_name(s->words[0].value)) {
        if (saved_stdin != -1) { close(saved_stdin); saved_stdin = -1; }

        if (s->nout == 1) {
            dup2(s->out_fds[0], STDOUT_FILENO);
            close(s->out_fds[0]);
            return route_command(&tl);              /* execs; returns only on failure */
        }
        if (s->nout > 1) {
            if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) return 1;

            /* An exec'd program cannot come back to fan the temp file out,
             * so it runs one level deeper and this process does the copy. */
            pid_t copier_child = fork();
            if (copier_child == 0) {
                close(saved_stdout);
                close(out_tmp);                     /* fd 1 still refers to it */
                close_stage_outputs(s);
                _exit(route_command(&tl));
            }

            int st = 0;
            if (copier_child > 0)
                while (waitpid(copier_child, &st, 0) < 0 && errno == EINTR) { }

            finish_outputs(s, saved_stdout, out_tmp);
            return (copier_child > 0 && WIFEXITED(st)) ? WEXITSTATUS(st) : 1;
        }
        return route_command(&tl);
    }

    if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) {
        if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
        return 1;
    }

    int status = route_command(&tl);

    finish_outputs(s, saved_stdout, out_tmp);
    if (saved_stdin != -1) {
        dup2(saved_stdin, STDIN_FILENO);
        close(saved_stdin);
        /* The builtin read the redirected input to EOF, which set the EOF
         * flag on the shell's own stdin stream; restoring fd 0 does not
         * clear it, and the next getline() would look like Ctrl-D. */
        clearerr(stdin);
    }

    return status;
}

/* Cuts a segment at each `|` and attaches every redirection and its target
 * word to the stage being built. Ownership of wordbuf passes to the caller. */
static int build_stages(TokenList *tlist, Stage *stages, Token **out_wordbuf) {
    Token *wordbuf = malloc((size_t)tlist->count * sizeof(Token));
    int wordpos = 0;
    int nstages = 1;

    memset(&stages[0], 0, sizeof(Stage));
    stages[0].words = wordbuf;

    for (int i = 0; i < tlist->count; i++) {
        TokenType t = tlist->tokens[i].type;

        if (t == TOKEN_PIPE) {
            if (nstages >= MAX_STAGES) break;
            memset(&stages[nstages], 0, sizeof(Stage));
            stages[nstages].words = wordbuf + wordpos;
            nstages++;
        } else if (t == TOKEN_LT) {
            if (i + 1 < tlist->count && tlist->tokens[i + 1].type == TOKEN_WORD) {
                Stage *s = &stages[nstages - 1];
                if (s->nin < MAX_REDIR) s->in_files[s->nin++] = tlist->tokens[i + 1].value;
                i++;
            }
        } else if (t == TOKEN_GT || t == TOKEN_GTGT) {
            if (i + 1 < tlist->count && tlist->tokens[i + 1].type == TOKEN_WORD) {
                Stage *s = &stages[nstages - 1];
                if (s->nout < MAX_REDIR) {
                    s->out_files[s->nout]  = tlist->tokens[i + 1].value;
                    s->out_append[s->nout] = (t == TOKEN_GTGT);
                    s->nout++;
                }
                i++;
            }
        } else {
            wordbuf[wordpos++] = tlist->tokens[i];
            stages[nstages - 1].nwords++;
        }
    }

    for (int i = 0; i < nstages; i++) {
        if (stages[i].nwords == 0 || stages[i].words[0].type != TOKEN_WORD) {
            free(wordbuf);
            *out_wordbuf = NULL;
            return 0;
        }
    }
    *out_wordbuf = wordbuf;
    return nstages;
}

/* Opens every redirection in the parent so the children inherit the fds.
 * All inputs are checked first, so a missing `<` file never truncates a
 * `>` file that would have been created afterwards. */
static int open_redirections(Stage *stages, int nstages) {
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nin; j++) {
            int fd = open(stages[i].in_files[j], O_RDONLY);
            if (fd < 0) { fprintf(stderr, "cshell: no such file or directory\n"); return -1; }
            close(fd);
        }
    }
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nout; j++) {
            int flags = O_WRONLY | O_CREAT | (stages[i].out_append[j] ? O_APPEND : O_TRUNC);
            int fd = open(stages[i].out_files[j], flags, 0644);
            if (fd < 0) {
                fprintf(stderr, "cshell: unable to create file for writing\n");
                for (int a = 0; a <= i; a++)
                    for (int b = 0; b < stages[a].nout && !(a == i && b >= j); b++)
                        close(stages[a].out_fds[b]);
                return -1;
            }
            stages[i].out_fds[j] = fd;
        }
    }
    return 0;
}

static void close_all_outputs(Stage *stages, int nstages) {
    for (int i = 0; i < nstages; i++) close_stage_outputs(&stages[i]);
}

/* Rebuilds the segment's text ("cat | sort") for the job-status messages. */
static void reconstruct_cmdline(TokenList *tlist, char *buf, size_t bufsz) {
    size_t used = 0;
    buf[0] = '\0';

    for (int i = 0; i < tlist->count; i++) {
        const char *piece;
        switch (tlist->tokens[i].type) {
            case TOKEN_PIPE: piece = "|";  break;
            case TOKEN_LT:   piece = "<";  break;
            case TOKEN_GT:   piece = ">";  break;
            case TOKEN_GTGT: piece = ">>"; break;
            default:         piece = tlist->tokens[i].value; break;
        }
        size_t plen = strlen(piece);
        if (used + plen + 2 >= bufsz) break;
        if (used > 0) buf[used++] = ' ';
        memcpy(buf + used, piece, plen);
        used += plen;
        buf[used] = '\0';
    }
}

/* Forks every stage into one new process group led by the first stage,
 * wiring the pipes between them. The group is created by both the child
 * and the parent so neither side can race the other, and a foreground
 * group is handed the terminal before anything can exec. */
static int fork_stages(Stage *stages, int nstages, int background,
                       const char *cmdline, pid_t *out_pgid,
                       pid_t *pids, char names[][256]) {
    int pipes[MAX_STAGES][2];
    for (int i = 0; i < nstages - 1; i++) {
        if (pipe(pipes[i]) < 0) {
            perror("pipe");
            for (int k = 0; k < i; k++) { close(pipes[k][0]); close(pipes[k][1]); }
            return -1;
        }
    }

    /* Holds the first background child until the parent has announced it. */
    int sync_fd[2] = { -1, -1 };
    if (background && pipe(sync_fd) < 0) { sync_fd[0] = sync_fd[1] = -1; }

    sigset_t block_set, old_set;
    sigemptyset(&block_set);
    sigaddset(&block_set, SIGCHLD);

    pid_t pgid = 0;

    for (int i = 0; i < nstages; i++) {
        /* Registering the child with jobs.c under a blocked SIGCHLD keeps a
         * child that exits immediately from being reaped before it exists. */
        sigprocmask(SIG_BLOCK, &block_set, &old_set);

        fflush(stdout);                 /* don't duplicate buffered output into the child */
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            sigprocmask(SIG_SETMASK, &old_set, NULL);
            pids[i] = -1;
            names[i][0] = '\0';
            continue;
        }

        if (pid == 0) {
            /* ---------------- child ---------------- */
            sigprocmask(SIG_SETMASK, &old_set, NULL);
            pid_t my_pgid = (i == 0) ? getpid() : pgid;
            setpgid(0, my_pgid);

            if (!background && shell_is_interactive)
                tcsetpgrp(STDIN_FILENO, my_pgid);

            /* The shell's signal handling protects the shell only. */
            signal(SIGINT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);
            signal(SIGTTOU, SIG_DFL);
            signal(SIGTTIN, SIG_DFL);
            signal(SIGCHLD, SIG_DFL);

            /* Without job control a background stage would otherwise eat
             * the rest of the shell's own input. */
            if (background && i == 0 && !shell_is_interactive) {
                int devnull = open("/dev/null", O_RDONLY);
                if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
            }
            if (i > 0)           dup2(pipes[i - 1][0], STDIN_FILENO);
            if (i < nstages - 1) dup2(pipes[i][1], STDOUT_FILENO);
            for (int j = 0; j < nstages - 1; j++) {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            for (int a = 0; a < nstages; a++)
                if (a != i) close_stage_outputs(&stages[a]);

            if (sync_fd[1] >= 0) close(sync_fd[1]);
            if (sync_fd[0] >= 0) {
                if (i == 0) {
                    char c;
                    while (read(sync_fd[0], &c, 1) < 0 && errno == EINTR) { }
                }
                close(sync_fd[0]);
            }

            exit(run_stage(&stages[i]));
        }

        /* ---------------- parent ---------------- */
        pids[i] = pid;
        strncpy(names[i], stages[i].words[0].value, 255);
        names[i][255] = '\0';

        if (i == 0) {
            pgid = pid;
            setpgid(pid, pid);
            if (!background && shell_is_interactive) tcsetpgrp(STDIN_FILENO, pgid);
            if (background) {
                jobs_start_bg(pid, names[0], cmdline);
                if (sync_fd[1] >= 0) { close(sync_fd[1]); sync_fd[1] = -1; }  /* release child */
            }
        } else {
            setpgid(pid, pgid);
            if (background) jobs_add_bg_proc(pgid, pid, names[i]);
        }

        sigprocmask(SIG_SETMASK, &old_set, NULL);
    }

    for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }
    if (sync_fd[1] >= 0) close(sync_fd[1]);
    if (sync_fd[0] >= 0) close(sync_fd[0]);
    *out_pgid = pgid;
    return 0;
}

/* Gives a process group the terminal and waits for it to finish, stop or
 * run out of time, then takes the terminal back. */
void execute_wait_foreground(int job_id, pid_t pgid, int num_procs, pid_t *pids,
                             char names[][256], const char *cmdline,
                             int timeout_secs, int send_cont) {
    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, pgid);
    if (send_cont) kill(-pgid, SIGCONT);  /* only after it owns the terminal */

    g_execute_alarm_fired = 0;
    if (timeout_secs > 0) alarm((unsigned)timeout_secs);

    int alive[MAX_STAGES];
    int remaining = 0;
    for (int i = 0; i < num_procs; i++) {
        alive[i] = (pids[i] > 0);
        remaining += alive[i];
    }
    int stopped = 0;
    int saw_sigint = 0;

    while (remaining > 0) {
        if (timeout_secs > 0 && g_execute_alarm_fired) break;

        int status;
        pid_t w = waitpid(-pgid, &status, WUNTRACED);  /* WUNTRACED: also report Ctrl-Z */
        if (w < 0) {
            if (errno == EINTR) continue;   /* the alarm; re-checked at loop top */
            break;                          /* ECHILD: nothing left to wait for */
        }
        if (WIFSTOPPED(status)) { stopped = 1; break; }

        if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) saw_sigint = 1;
        for (int i = 0; i < num_procs; i++) {
            if (pids[i] == w && alive[i]) { alive[i] = 0; remaining--; break; }
        }
    }

    if (timeout_secs > 0) alarm(0);

    if (timeout_secs > 0 && g_execute_alarm_fired && !stopped && remaining > 0) {
        pid_t left[MAX_STAGES];
        int nleft = 0;
        for (int i = 0; i < num_procs; i++) if (alive[i]) left[nleft++] = pids[i];
        jobs_add_orphans(left, nleft);      /* still ours to reap, silently */
        kill(-pgid, SIGTERM);
        fprintf(stderr, "resume: job timed out\n");
    } else if (stopped) {
        pid_t left_pids[MAX_STAGES];
        char left_names[MAX_STAGES][256];
        int nleft = 0;
        for (int i = 0; i < num_procs; i++) {
            if (!alive[i]) continue;
            left_pids[nleft] = pids[i];
            strncpy(left_names[nleft], names[i], 255);
            left_names[nleft][255] = '\0';
            nleft++;
        }
        int id = jobs_add_stopped_fg(job_id, pgid, nleft, left_pids, left_names, cmdline);
        if (shell_is_interactive) printf("\n");                 /* get off the "^Z" line */
        printf("[%d] + Stopped    %s\n", id, cmdline);
        fflush(stdout);
    } else if (saw_sigint && shell_is_interactive) {
        printf("\n");                                           /* get off the "^C" line */
        fflush(stdout);
    }

    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid);
}

/* Runs one segment and waits for it. Returns non-zero only when the shell
 * could not start the command at all, which is what stops a `;` chain;
 * a command that ran and failed returns 0. */
static int execute_foreground(TokenList *tlist) {
    static Stage stages[MAX_STAGES];
    Token *wordbuf;
    int nstages = build_stages(tlist, stages, &wordbuf);
    if (nstages == 0) return 1;

    if (open_redirections(stages, nstages) != 0) { free(wordbuf); return 1; }

    /* A lone builtin runs here, in the shell, so that hop can change the
     * shell's own directory and activities can see its own job table. */
    if (nstages == 1 && is_builtin_name(stages[0].words[0].value)) {
        run_stage(&stages[0]);
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return 0;
    }

    /* Resolved before forking: a child's exit code cannot distinguish
     * "never started" from a program that ran and exited with 127. */
    if (nstages == 1) {
        char *path = resolve_command_path(stages[0].words[0].value);
        if (path == NULL) {
            fprintf(stderr, "cshell: command not found (%s)\n",
                    command_display_name(stages[0].words[0].value));
            close_all_outputs(stages, nstages);
            free(wordbuf);
            return 1;
        }
        free(path);
    }

    char cmdline[512];
    reconstruct_cmdline(tlist, cmdline, sizeof(cmdline));

    pid_t pids[MAX_STAGES];
    char names[MAX_STAGES][256];
    pid_t pgid;
    if (fork_stages(stages, nstages, /*background=*/0, cmdline, &pgid, pids, names) != 0) {
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return 1;
    }
    close_all_outputs(stages, nstages);     /* the children hold their own copies */

    execute_wait_foreground(0, pgid, nstages, pids, names, cmdline, 0, 0);

    free(wordbuf);
    return 0;
}

/* Launches one segment as a background job without waiting for it. */
static int execute_background(TokenList *tlist) {
    static Stage stages[MAX_STAGES];
    Token *wordbuf;
    int nstages = build_stages(tlist, stages, &wordbuf);
    if (nstages == 0) return 1;

    if (open_redirections(stages, nstages) != 0) { free(wordbuf); return 1; }

    char cmdline[512];
    reconstruct_cmdline(tlist, cmdline, sizeof(cmdline));

    pid_t pids[MAX_STAGES];
    char names[MAX_STAGES][256];
    pid_t pgid;
    int rc = fork_stages(stages, nstages, /*background=*/1, cmdline, &pgid, pids, names);

    close_all_outputs(stages, nstages);
    free(wordbuf);
    return rc == 0 ? 0 : 1;
}

/* Splits the line at each `;` and `&` and runs the segments in order,
 * stopping the chain only when a foreground segment could not start. */
void execute_command(TokenList *tlist) {
    if (tlist->count == 0) return;

    int start = 0;
    for (int i = 0; i <= tlist->count; i++) {
        if (i == tlist->count || tlist->tokens[i].type == TOKEN_SEMI || tlist->tokens[i].type == TOKEN_AMP) {
            int count = i - start;
            if (count > 0) {
                int is_bg = (i < tlist->count && tlist->tokens[i].type == TOKEN_AMP);

                TokenList segment;
                segment.tokens   = &tlist->tokens[start];
                segment.count    = count;
                segment.capacity = count;
                segment.error    = tlist->error;

                int ret = is_bg ? execute_background(&segment) : execute_foreground(&segment);

                if (!is_bg && ret != 0) break;
            }
            start = i + 1;
        }
    }
}
