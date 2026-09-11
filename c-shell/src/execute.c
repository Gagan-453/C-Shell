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

/* Set by execute_alarm_handler (installed by main() as the SIGALRM handler)
 * so execute_wait_foreground can tell a real timeout apart from any other
 * reason waitpid() might have returned EINTR. */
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

/* Every intrinsic. A standalone one (no `|`, not `&`) runs directly in the
 * shell's own process -- hop must change the shell's own cwd, activities
 * must read the shell's own job table, and so on. */
static int is_builtin_name(const char *cmd) {
    return strcmp(cmd, "hop") == 0 || strcmp(cmd, "reveal") == 0 ||
           strcmp(cmd, "peek") == 0 || strcmp(cmd, "locate") == 0 ||
           strcmp(cmd, "activities") == 0 || strcmp(cmd, "resume") == 0 ||
           strcmp(cmd, "ping") == 0 || strcmp(cmd, "spy") == 0 ||
           strcmp(cmd, "snoop") == 0;
}

/* Dispatch: builtins (Q22 -- they are ordinary CMDs) or an external program. */
static int route_command(TokenList *tlist) {
    if (tlist->count == 0) return 0;

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0)             { execute_hop(tlist); return 0; }        /* B1 */
    else if (strcmp(cmd, "reveal") == 0)     { execute_reveal(tlist); return 0; }     /* B2 */
    else if (strcmp(cmd, "peek") == 0)       { execute_peek(tlist); return 0; }       /* B3 */
    else if (strcmp(cmd, "locate") == 0)     { execute_locate(tlist); return 0; }     /* B4 */
    else if (strcmp(cmd, "activities") == 0) { execute_activities(tlist); return 0; } /* E1 */
    else if (strcmp(cmd, "resume") == 0)     { execute_resume(tlist); return 0; }     /* E3 */
    else if (strcmp(cmd, "ping") == 0)       { execute_ping(tlist); return 0; }       /* E4 */
    else if (strcmp(cmd, "spy") == 0)        { execute_spy(tlist); return 0; }        /* F1 */
    else if (strcmp(cmd, "snoop") == 0)      { execute_snoop(tlist); return 0; }      /* F2 */
    else                                      return execute_external(tlist);          /* C1 */
}

/* C2.1-C2.4: concatenate every `<` file, in order, into one anonymous temp
 * file and make that fd 0. The temp file is unlink()ed immediately, so it
 * disappears on its own once the last fd to it closes. */
static int apply_inputs(Stage *s, int *saved_stdin) {
    if (s->nin == 0) return 0;

    char tmpname[] = "/tmp/cshell_in_XXXXXX";
    int tmp = mkstemp(tmpname);
    if (tmp < 0) { fprintf(stderr, "cshell: no such file or directory\n"); return -1; }
    unlink(tmpname);

    for (int i = 0; i < s->nin; i++) {
        int fd = open(s->in_files[i], O_RDONLY);                 /* C2.1 */
        if (fd < 0) {
            fprintf(stderr, "cshell: no such file or directory\n");  /* C2.2 */
            close(tmp);
            return -1;
        }
        char buf[IOBUF];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) {
            if (write(tmp, buf, (size_t)n) != n) break;
        }
        close(fd);                                               /* C2.5 */
    }
    lseek(tmp, 0, SEEK_SET);

    *saved_stdin = dup(STDIN_FILENO);
    dup2(tmp, STDIN_FILENO);                                     /* C2.4 */
    close(tmp);                                                  /* C2.5 */
    return 0;
}

/* C3 (builtins / several targets): stdout goes to one temp file; afterwards
 * finish_outputs() copies it into every target (Q31 allows a temp file). */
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

static void finish_outputs(Stage *s, int saved_stdout, int out_tmp) {
    if (s->nout == 0) return;

    fflush(stdout);
    dup2(saved_stdout, STDOUT_FILENO);
    close(saved_stdout);

    lseek(out_tmp, 0, SEEK_SET);
    char buf[IOBUF];
    ssize_t n;
    while ((n = read(out_tmp, buf, sizeof buf)) > 0) {
        for (int i = 0; i < s->nout; i++) {                       /* C3.1 */
            if (write(s->out_fds[i], buf, (size_t)n) != n) { /* ignore short write */ }
        }
    }
    close(out_tmp);
}

static void close_stage_outputs(Stage *s) {
    for (int b = 0; b < s->nout; b++) close(s->out_fds[b]);
}

/* Runs ONE stage in the current process: applies its redirections, then
 * either execs it (external) or runs it inline and undoes the redirections
 * (builtin). */
static int run_stage(Stage *s) {
    int saved_stdin = -1, saved_stdout = -1, out_tmp = -1;

    if (apply_inputs(s, &saved_stdin) != 0) return 1;

    TokenList tl = { s->words, s->nwords, s->nwords, 0 };

    /* External command: execve() replaces this process, so nothing after
     * route_command() runs -- stdout must point at its final destination
     * BEFORE the exec, and every fd the program does not need must be
     * closed first (C2.5), including the saved copy of stdin. */
    if (s->nwords > 0 && !is_builtin_name(s->words[0].value)) {
        if (saved_stdin != -1) { close(saved_stdin); saved_stdin = -1; }

        if (s->nout == 1) {                         /* plain `cmd > f` / `cmd >> f` */
            dup2(s->out_fds[0], STDOUT_FILENO);
            close(s->out_fds[0]);
            return route_command(&tl);              /* execve()s; returns only on failure */
        }
        if (s->nout > 1) {                          /* C3.1: several targets */
            if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) return 1;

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
        return route_command(&tl);                  /* no output redirection */
    }

    /* Builtin: returns normally, so the staged-output path works. */
    if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) {
        if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
        return 1;
    }

    int status = route_command(&tl);

    finish_outputs(s, saved_stdout, out_tmp);
    if (saved_stdin != -1) {
        dup2(saved_stdin, STDIN_FILENO);
        close(saved_stdin);
        /* A builtin run inline read to EOF on the redirected input, which set
         * the EOF flag on the shell's OWN stdin stream. Restoring fd 0 does
         * not clear it; without this the next getline() would return -1 and
         * the shell would treat `peek < f` like Ctrl-D. */
        clearerr(stdin);
    }

    return status;
}

/* Splits one `;`/`&` segment into pipeline stages (C4), attaching each
 * `<`/`>`/`>>` + its target WORD to whichever stage is current. Returns the
 * stage count (0 on an empty stage) and hands wordbuf's ownership to the
 * caller. */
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

/* Validates every input file across every stage before creating/truncating
 * any output file, so a bad "<" never destroys a "> file". Output fds are
 * opened here, in the parent, and inherited by the children (C3.2, C3.4). */
static int open_redirections(Stage *stages, int nstages) {
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nin; j++) {
            int fd = open(stages[i].in_files[j], O_RDONLY);
            if (fd < 0) { fprintf(stderr, "cshell: no such file or directory\n"); return -1; } /* C2.2 */
            close(fd);
        }
    }
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nout; j++) {
            int flags = O_WRONLY | O_CREAT | (stages[i].out_append[j] ? O_APPEND : O_TRUNC); /* C3.2 */
            int fd = open(stages[i].out_files[j], flags, 0644);
            if (fd < 0) {
                fprintf(stderr, "cshell: unable to create file for writing\n");            /* C3.4 */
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

/* Rebuilds the segment's command text ("sleep 100", "cat | sort") for the
 * E2.5 Stopped line, the E3.10 Running line and the E3.11 fg echo. */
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

/* Forks each stage into one shared new process group whose pgid is the
 * first stage's pid (E1.1: setpgid in the child AND in the parent, so
 * neither side races the other). Wires the pipes (C4.1-C4.6). Every child
 * resets SIGINT/SIGTSTP/SIGTTOU/SIGTTIN to default -- E2.1 only protects the
 * shell -- and a builtin stage runs inline in its own child (Q43).
 *
 * Foreground (interactive): the terminal is handed to the new group before
 * anything can exec -- by the first child itself and again by the parent --
 * so a program that reads the tty immediately is never hit by SIGTTIN.
 *
 * Background: the group never gets the terminal (E2.4); if it reads the tty
 * it is stopped by SIGTTIN (D2.12, E1 example). When the shell is NOT
 * interactive there is no job control, so the first stage reads /dev/null
 * instead of eating the rest of the shell's input. The first child also
 * blocks on a sync pipe until the parent has printed "[n] pid", so that line
 * always comes first (D2.3). Each stage is registered with jobs.c while
 * SIGCHLD is blocked, so a child that exits instantly is never "lost".
 */
static int fork_stages(Stage *stages, int nstages, int background,
                       const char *cmdline, pid_t *out_pgid,
                       pid_t *pids, char names[][256]) {
    int pipes[MAX_STAGES][2];
    for (int i = 0; i < nstages - 1; i++) {
        if (pipe(pipes[i]) < 0) {                                  /* C4.1 */
            perror("pipe");
            for (int k = 0; k < i; k++) { close(pipes[k][0]); close(pipes[k][1]); }
            return -1;
        }
    }

    int sync_fd[2] = { -1, -1 };
    if (background && pipe(sync_fd) < 0) { sync_fd[0] = sync_fd[1] = -1; }

    sigset_t block_set, old_set;
    sigemptyset(&block_set);
    sigaddset(&block_set, SIGCHLD);

    pid_t pgid = 0;

    for (int i = 0; i < nstages; i++) {
        sigprocmask(SIG_BLOCK, &block_set, &old_set);

        fflush(stdout);                 /* don't duplicate buffered output into the child */
        pid_t pid = fork();                                        /* C4.2 */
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
            setpgid(0, my_pgid);                                   /* E1.1 (child side) */

            if (!background && shell_is_interactive)
                tcsetpgrp(STDIN_FILENO, my_pgid);   /* E2.2; SIGTTOU still ignored here */

            signal(SIGINT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);
            signal(SIGTTOU, SIG_DFL);
            signal(SIGTTIN, SIG_DFL);
            signal(SIGCHLD, SIG_DFL);

            if (background && i == 0 && !shell_is_interactive) {
                int devnull = open("/dev/null", O_RDONLY);
                if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
            }
            if (i > 0)           dup2(pipes[i - 1][0], STDIN_FILENO);   /* C4.4 */
            if (i < nstages - 1) dup2(pipes[i][1], STDOUT_FILENO);      /* C4.3 */
            for (int j = 0; j < nstages - 1; j++) {                      /* C4.6 */
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            for (int a = 0; a < nstages; a++)
                if (a != i) close_stage_outputs(&stages[a]);

            if (sync_fd[1] >= 0) close(sync_fd[1]);
            if (sync_fd[0] >= 0) {
                if (i == 0) {           /* wait until the parent printed "[n] pid" */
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
            setpgid(pid, pid);                                     /* E1.1 (parent side) */
            if (!background && shell_is_interactive) tcsetpgrp(STDIN_FILENO, pgid);
            if (background) {
                jobs_start_bg(pid, names[0], cmdline);             /* prints "[n] pid" (D2.3) */
                if (sync_fd[1] >= 0) { close(sync_fd[1]); sync_fd[1] = -1; }  /* release child */
            }
        } else {
            setpgid(pid, pgid);
            if (background) jobs_add_bg_proc(pgid, pid, names[i]);
        }

        sigprocmask(SIG_SETMASK, &old_set, NULL);
    }

    for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }  /* C4.5 */
    if (sync_fd[1] >= 0) close(sync_fd[1]);
    if (sync_fd[0] >= 0) close(sync_fd[0]);
    *out_pgid = pgid;
    return 0;
}

void execute_wait_foreground(int job_id, pid_t pgid, int num_procs, pid_t *pids,
                             char names[][256], const char *cmdline,
                             int timeout_secs, int send_cont) {
    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, pgid);   /* E2.2 / E3.3 */
    if (send_cont) kill(-pgid, SIGCONT);                        /* E3.2, after tcsetpgrp */

    g_execute_alarm_fired = 0;
    if (timeout_secs > 0) alarm((unsigned)timeout_secs);        /* E3.5 */

    int alive[MAX_STAGES];
    int remaining = 0;
    for (int i = 0; i < num_procs; i++) {
        alive[i] = (pids[i] > 0);
        remaining += alive[i];
    }
    int stopped = 0;
    int saw_sigint = 0;

    while (remaining > 0) {                                     /* C4.7 */
        if (timeout_secs > 0 && g_execute_alarm_fired) break;   /* E3.6 */

        int status;
        pid_t w = waitpid(-pgid, &status, WUNTRACED);           /* E2.5 */
        if (w < 0) {
            if (errno == EINTR) continue;   /* SIGALRM: re-checked at loop top */
            break;                          /* ECHILD: nothing left to wait for */
        }
        if (WIFSTOPPED(status)) { stopped = 1; break; }         /* Ctrl-Z */

        if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) saw_sigint = 1;
        for (int i = 0; i < num_procs; i++) {
            if (pids[i] == w && alive[i]) { alive[i] = 0; remaining--; break; }
        }
    }

    if (timeout_secs > 0) alarm(0);                             /* E3.7 */

    if (timeout_secs > 0 && g_execute_alarm_fired && !stopped && remaining > 0) {
        pid_t left[MAX_STAGES];
        int nleft = 0;
        for (int i = 0; i < num_procs; i++) if (alive[i]) left[nleft++] = pids[i];
        jobs_add_orphans(left, nleft);      /* reaped silently later: no zombies */
        kill(-pgid, SIGTERM);                                   /* E3.6 */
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
        printf("[%d] + Stopped    %s\n", id, cmdline);          /* E2.5 */
        fflush(stdout);
    } else if (saw_sigint && shell_is_interactive) {
        printf("\n");                                           /* get off the "^C" line */
        fflush(stdout);
    }

    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid);  /* E2.3 */
}

/* A single builtin with no pipe runs directly in the shell. Everything else
 * is launched through fork_stages() as a job-controlled process group.
 * Returns 1 only when the shell could not START the command (D1.3): a
 * standalone external name that does not resolve, or a redirection that
 * could not be opened. Non-zero exits, signals, stops and a failing stage
 * inside a pipeline (C4.8) all return 0, so a `;` chain continues (D1.4). */
static int execute_foreground(TokenList *tlist) {
    static Stage stages[MAX_STAGES];
    Token *wordbuf;
    int nstages = build_stages(tlist, stages, &wordbuf);
    if (nstages == 0) return 1;

    if (open_redirections(stages, nstages) != 0) { free(wordbuf); return 1; }

    if (nstages == 1 && is_builtin_name(stages[0].words[0].value)) {
        run_stage(&stages[0]);
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return 0;
    }

    /* D1.3: decide "cannot start" here, in the shell, before forking --
     * not from the child's exit code, which a program that DID run could
     * legitimately produce too (e.g. `sh -c 'exit 127'`). */
    if (nstages == 1) {
        char *path = resolve_command_path(stages[0].words[0].value);
        if (path == NULL) {
            fprintf(stderr, "cshell: command not found (%s)\n",
                    command_display_name(stages[0].words[0].value));   /* C1.5 / D1.3 */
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
    return rc == 0 ? 0 : 1;   /* D2.1: never wait for a background job here */
}

/* D1 / D2: walk the line, cutting it at every `;` (run in foreground, in
 * order, stop only on "failed to start") and every `&` (launch in
 * background, keep going -- Q45). */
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

                if (!is_bg && ret != 0) break;                   /* D1.3 */
            }
            start = i + 1;
        }
    }
}
