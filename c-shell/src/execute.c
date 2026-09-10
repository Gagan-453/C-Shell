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
#include "jobs.h"
#include "shell.h"

#define MAX_STAGES 256
#define MAX_REDIR  256
#define IOBUF      4096
#define CMD_NOT_FOUND_STATUS 127  /* external.c's exit code when resolution
                                     fails -- the traditional shell sentinel
                                     for "failed to start" (D1.3/D1.4),
                                     distinguishable from a program's own
                                     ordinary nonzero exit status. */

/* Set by execute_alarm_handler (installed by main() as the SIGALRM
 * handler) so execute_wait_foreground can tell a real timeout apart from
 * any other reason waitpid() might have returned EINTR. */
volatile sig_atomic_t g_execute_alarm_fired = 0;

void execute_alarm_handler(int sig) {
    (void)sig;
    g_execute_alarm_fired = 1;
}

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

/* Every builtin that can appear as a standalone foreground command (no `|`)
 * and must therefore run directly in the shell's own process -- see
 * is_builtin_name() below for why. */
static int is_builtin_name(const char *cmd) {
    return strcmp(cmd, "hop") == 0 || strcmp(cmd, "reveal") == 0 ||
           strcmp(cmd, "peek") == 0 || strcmp(cmd, "locate") == 0 ||
           strcmp(cmd, "activities") == 0 || strcmp(cmd, "resume") == 0;
}

static int route_command(TokenList *tlist) {
    if (tlist->count == 0) return 0;

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0)          { execute_hop(tlist); return 0; }
    else if (strcmp(cmd, "reveal") == 0)  { execute_reveal(tlist); return 0; }
    else if (strcmp(cmd, "peek") == 0)    { execute_peek(tlist); return 0; }
    else if (strcmp(cmd, "locate") == 0)  { execute_locate(tlist); return 0; }
    else if (strcmp(cmd, "activities") == 0) { execute_activities(tlist); return 0; }
    else if (strcmp(cmd, "resume") == 0)  { execute_resume(tlist); return 0; }
    else                                   return execute_external(tlist);
}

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

static int apply_outputs(Stage *s, int *saved_stdout, int *out_tmp) {
    if (s->nout == 0) return 0;

    char tmpname[] = "/tmp/cshell_out_XXXXXX";
    int tmp = mkstemp(tmpname);
    if (tmp < 0) { fprintf(stderr, "cshell: unable to create file for writing\n"); return -1; }
    unlink(tmpname);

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
        for (int i = 0; i < s->nout; i++) {
            if (write(s->out_fds[i], buf, (size_t)n) != n) { /* ignore short write */ }
        }
    }
    close(out_tmp);
}

static int run_stage(Stage *s) {
    int saved_stdin = -1, saved_stdout = -1, out_tmp = -1;

    if (apply_inputs(s, &saved_stdin) != 0) return 1;
    if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) {
        if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
        return 1;
    }

    TokenList tl = { s->words, s->nwords, s->nwords, 0 };
    int status = route_command(&tl);

    finish_outputs(s, saved_stdout, out_tmp);
    if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }

    return status;
}

/* Splits tlist into pipeline stages, attaching each </>/>> to whichever
 * stage was current when it was seen. On a hard grammar error (an empty
 * stage) returns 0 and frees wordbuf itself; otherwise returns the stage
 * count and hands wordbuf's ownership to the caller. */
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
 * any output file, so a bad "<" can never destroy a "> file" that was about
 * to be (re)written. Returns 0 on success. */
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
    for (int i = 0; i < nstages; i++)
        for (int j = 0; j < stages[i].nout; j++) close(stages[i].out_fds[j]);
}

/* Rebuilds the pipeline's original command text (words and operators,
 * space-separated) for two purposes: the message printed if a freshly
 * launched foreground job gets stopped (E2.5), and `resume %n fg`'s
 * pre-wait echo of a job started long ago (E3.11, via jobs_start_bg /
 * jobs_add_stopped_fg storing this same text). */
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

/* Forks each stage of `stages` into one shared new process group -- the
 * first stage's own pid becomes the pgid, exactly as E1.1 requires, using
 * the standard double setpgid() (once in the child, once in the parent) so
 * neither side can race the other over whether the pgid exists yet. Every
 * external stage execve()s directly (see external.c -- there is exactly
 * one fork per stage, never two); a builtin stage runs inline in that
 * stage's own child, which then exits with its return status (so e.g.
 * `hop` inside a pipe only ever affects that child, per the doubts doc's
 * Q43). Every child resets SIGINT/SIGTSTP/SIGTTOU/SIGTTIN to their default
 * disposition right after fork -- E2.1 only asks the *shell* to survive
 * these signals, an exec'd child must react to them normally.
 *
 * When `background` is set, the first child's stdin is /dev/null (D2.12,
 * so a bg job can never steal terminal input) and each stage is registered
 * with jobs.c (jobs_start_bg / jobs_add_bg_proc) while SIGCHLD is still
 * blocked for that fork, so a child that exits immediately can never be
 * "lost" before jobs.c knows about it.
 *
 * On success, *out_pgid is the new pgid and pids[]/names[] (both sized for
 * at least nstages entries) are filled in launch order. Returns 0 on
 * success, -1 if the pipes themselves could not be created.
 */
static int fork_stages(Stage *stages, int nstages, int background,
                        const char *cmdline, pid_t *out_pgid,
                        pid_t *pids, char names[][256]) {
    int pipes[MAX_STAGES][2];
    for (int i = 0; i < nstages - 1; i++) {
        if (pipe(pipes[i]) < 0) { perror("pipe"); return -1; }
    }

    sigset_t block_set, old_set;
    sigemptyset(&block_set);
    sigaddset(&block_set, SIGCHLD);

    pid_t pgid = 0;

    for (int i = 0; i < nstages; i++) {
        sigprocmask(SIG_BLOCK, &block_set, &old_set);

        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            sigprocmask(SIG_SETMASK, &old_set, NULL);
            pids[i] = -1;
            continue;
        }

        if (pid == 0) {
            sigprocmask(SIG_SETMASK, &old_set, NULL);
            setpgid(0, i == 0 ? 0 : pgid);

            signal(SIGINT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);
            signal(SIGTTOU, SIG_DFL);
            signal(SIGTTIN, SIG_DFL);

            if (background && i == 0) {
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
                if (a != i)
                    for (int b = 0; b < stages[a].nout; b++) close(stages[a].out_fds[b]);

            exit(run_stage(&stages[i]));
        }

        pids[i] = pid;
        strncpy(names[i], stages[i].words[0].value, 255);
        names[i][255] = '\0';

        if (i == 0) {
            pgid = pid;
            setpgid(pid, pid);
            if (background) jobs_start_bg(pid, names[0], cmdline);
        } else {
            setpgid(pid, pgid);
            if (background) jobs_add_bg_proc(pgid, pid, names[i]);
        }

        sigprocmask(SIG_SETMASK, &old_set, NULL);
    }

    for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }
    *out_pgid = pgid;
    return 0;
}

int execute_wait_foreground(pid_t pgid, int num_procs, pid_t *pids,
                             char names[][256], const char *cmdline,
                             int timeout_secs) {
    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, pgid);

    g_execute_alarm_fired = 0;
    if (timeout_secs > 0) alarm((unsigned)timeout_secs);

    int alive[MAX_STAGES];
    for (int i = 0; i < num_procs; i++) alive[i] = 1;
    int remaining = num_procs;
    int pipeline_status = 0;  
    int stopped = 0;

    while (remaining > 0) {
        int status;
        errno = 0;
        pid_t w = waitpid(-pgid, &status, WUNTRACED);
        if (w < 0) {
            if (errno == EINTR) {
                if (timeout_secs > 0 && g_execute_alarm_fired) break;
                continue;
            }
            break; /* ECHILD: nothing left of this group to wait for */
        }
        if (WIFSTOPPED(status)) { stopped = 1; break; } 
        for (int i = 0; i < num_procs; i++) {
            if (pids[i] == w && alive[i]) {
                alive[i] = 0;
                remaining--;
                if (WIFEXITED(status) && WEXITSTATUS(status) == CMD_NOT_FOUND_STATUS)
                    pipeline_status = 1;
                break;
            }
        }
    }

    if (timeout_secs > 0) alarm(0);

    if (timeout_secs > 0 && g_execute_alarm_fired && !stopped && remaining > 0) {
        kill(-pgid, SIGTERM); 
        fprintf(stderr, "resume: job timed out\n");
        pipeline_status = 1;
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
        int job_id = jobs_add_stopped_fg(pgid, nleft, left_pids, left_names, cmdline);
        printf("[%d] + Stopped    %s\n", job_id, nleft ? left_names[0] : "");
        fflush(stdout);
        pipeline_status = 1;
    }

    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid); 

    return pipeline_status;
}


static int execute_foreground(TokenList *tlist) {
    static Stage stages[MAX_STAGES];
    Token *wordbuf;
    int nstages = build_stages(tlist, stages, &wordbuf);
    if (nstages == 0) return 1;

    if (open_redirections(stages, nstages) != 0) { free(wordbuf); return 1; }

    if (nstages == 1 && is_builtin_name(stages[0].words[0].value)) {
        int status = run_stage(&stages[0]);
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return status;
    }

    pid_t pids[MAX_STAGES];
    char names[MAX_STAGES][256];
    pid_t pgid;
    if (fork_stages(stages, nstages, /*background=*/0, NULL, &pgid, pids, names) != 0) {
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return 1;
    }

    char cmdline[512];
    reconstruct_cmdline(tlist, cmdline, sizeof(cmdline));

    int pipeline_status = execute_wait_foreground(pgid, nstages, pids, names, cmdline, 0);

    close_all_outputs(stages, nstages);
    free(wordbuf);
    return pipeline_status;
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
    if (fork_stages(stages, nstages, /*background=*/1, cmdline, &pgid, pids, names) != 0) {
        close_all_outputs(stages, nstages);
        free(wordbuf);
        return 1;
    }

    close_all_outputs(stages, nstages);
    free(wordbuf);
    return 0;
}

void execute_command(TokenList *tlist) {
    if (tlist->count == 0) return;

    int start = 0;
    for (int i = 0; i <= tlist->count; i++) {
        if (i == tlist->count || tlist->tokens[i].type == TOKEN_SEMI || tlist->tokens[i].type == TOKEN_AMP) {
            int count = i - start;
            if (count > 0) {
                int is_bg = (i < tlist->count && tlist->tokens[i].type == TOKEN_AMP);

                TokenList segment;
                segment.tokens = &tlist->tokens[start];
                segment.count  = count;
                segment.error  = tlist->error;

                int ret = is_bg ? execute_background(&segment) : execute_foreground(&segment);

                if (!is_bg && ret != 0) break;
            }
            start = i + 1;
        }
    }
}
