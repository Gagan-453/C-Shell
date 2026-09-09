#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include "execute.h"
#include "hop.h"
#include "reveal.h"
#include "peek.h"
#include "locate.h"
#include "external.h"
#include "activities.h"
#include "jobs.h"

#define MAX_STAGES 256
#define MAX_REDIR  256
#define IOBUF      4096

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

static int route_command(TokenList *tlist) {
    if (tlist->count == 0) return 0;

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0)          { execute_hop(tlist); return 0; }
    else if (strcmp(cmd, "reveal") == 0)  { execute_reveal(tlist); return 0; }
    else if (strcmp(cmd, "peek") == 0)    { execute_peek(tlist); return 0; }
    else if (strcmp(cmd, "locate") == 0)  { execute_locate(tlist); return 0; }
    else if (strcmp(cmd, "activities") == 0) { execute_activities(tlist); return 0; }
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

/* A plain foreground command line: unchanged from before this round of
 * fixes, other than being pulled out into its own function. A single stage
 * never forks (builtins like hop must affect the shell's own process); a
 * real pipeline forks each stage and waits for all of them here. */
static int execute_foreground(TokenList *tlist) {
    static Stage stages[MAX_STAGES];
    Token *wordbuf;
    int nstages = build_stages(tlist, stages, &wordbuf);
    if (nstages == 0) return 1;

    if (open_redirections(stages, nstages) != 0) { free(wordbuf); return 1; }

    int pipeline_status = 0;

    if (nstages == 1) {
        pipeline_status = run_stage(&stages[0]);
    } else {
        int pipes[MAX_STAGES][2];
        for (int i = 0; i < nstages - 1; i++) {
            if (pipe(pipes[i]) < 0) { perror("pipe"); nstages = i + 1; break; }
        }

        for (int i = 0; i < nstages; i++) {
            pid_t pid = fork();
            if (pid < 0) { perror("fork"); continue; }

            if (pid == 0) {
                if (i > 0)              dup2(pipes[i - 1][0], STDIN_FILENO);
                if (i < nstages - 1)    dup2(pipes[i][1], STDOUT_FILENO);
                for (int j = 0; j < nstages - 1; j++) {
                    close(pipes[j][0]);
                    close(pipes[j][1]);
                }
                for (int a = 0; a < nstages; a++)
                    if (a != i)
                        for (int b = 0; b < stages[a].nout; b++) close(stages[a].out_fds[b]);

                int ret = run_stage(&stages[i]);
                for (int b = 0; b < stages[i].nout; b++) close(stages[i].out_fds[b]);
                exit(ret);
            }
        }

        for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }

        for (int i = 0; i < nstages; i++) {
            int status;
            wait(&status);
            if (WIFEXITED(status) && WEXITSTATUS(status) != 0) pipeline_status = 1;
        }
    }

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

    int pipes[MAX_STAGES][2];
    for (int i = 0; i < nstages - 1; i++) {
        if (pipe(pipes[i]) < 0) {
            perror("pipe");
            close_all_outputs(stages, nstages);
            free(wordbuf);
            return 1;
        }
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
            continue;
        }

        if (pid == 0) {
            sigprocmask(SIG_SETMASK, &old_set, NULL);   /* children run unblocked */
            setpgid(0, i == 0 ? 0 : pgid);               /* child's own call (E1.1) */

            if (i == 0) {                                /* D2.12: no terminal input */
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

        if (i == 0) {
            pgid = pid;
            setpgid(pid, pid);
            jobs_start_bg(pid, stages[0].words[0].value);
        } else {
            setpgid(pid, pgid);
            jobs_add_bg_proc(pgid, pid, stages[i].words[0].value);
        }

        sigprocmask(SIG_SETMASK, &old_set, NULL);
    }

    for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }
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
