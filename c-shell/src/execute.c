#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include "execute.h"
#include "hop.h"
#include "reveal.h"
#include "peek.h"
#include "locate.h"
#include "external.h"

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

static void route_command(TokenList *tlist) {
    if (tlist->count == 0) return;

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0)         execute_hop(tlist);
    else if (strcmp(cmd, "reveal") == 0) execute_reveal(tlist);
    else if (strcmp(cmd, "peek") == 0)   execute_peek(tlist);
    else if (strcmp(cmd, "locate") == 0) execute_locate(tlist);
    else                                 execute_external(tlist);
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

static void run_stage(Stage *s) {
    int saved_stdin = -1, saved_stdout = -1, out_tmp = -1;

    if (apply_inputs(s, &saved_stdin) != 0) return;
    if (apply_outputs(s, &saved_stdout, &out_tmp) != 0) {
        if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
        return;
    }

    TokenList tl = { s->words, s->nwords, s->nwords, 0 };
    route_command(&tl);

    finish_outputs(s, saved_stdout, out_tmp);
    if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
}

void execute_command(TokenList *tlist) {
    if (tlist->count == 0) return;

    static Stage stages[MAX_STAGES];
    int nstages = 0;

    Token *wordbuf = malloc((size_t)tlist->count * sizeof(Token));
    int wordpos = 0;

    memset(&stages[0], 0, sizeof(Stage));
    stages[0].words = wordbuf;
    nstages = 1;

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
                    s->out_files[s->nout]    = tlist->tokens[i + 1].value;
                    s->out_append[s->nout]   = (t == TOKEN_GTGT);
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
            return;
        }
    }

    /* --- validate every input BEFORE creating/truncating any output file --- */
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nin; j++) {
            int fd = open(stages[i].in_files[j], O_RDONLY);
            if (fd < 0) {
                fprintf(stderr, "cshell: no such file or directory\n");
                free(wordbuf);
                return;
            }
            close(fd);
        }
    }

    /* --- now open the outputs --- */
    for (int i = 0; i < nstages; i++) {
        for (int j = 0; j < stages[i].nout; j++) {
            int flags = O_WRONLY | O_CREAT | (stages[i].out_append[j] ? O_APPEND : O_TRUNC);
            int fd = open(stages[i].out_files[j], flags, 0644);
            if (fd < 0) {
                fprintf(stderr, "cshell: unable to create file for writing\n");
                for (int a = 0; a <= i; a++)
                    for (int b = 0; b < stages[a].nout && !(a == i && b >= j); b++)
                        close(stages[a].out_fds[b]);
                free(wordbuf);
                return;
            }
            stages[i].out_fds[j] = fd;
        }
    }

    if (nstages == 1) {
        run_stage(&stages[0]); 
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

                run_stage(&stages[i]);
                for (int b = 0; b < stages[i].nout; b++) close(stages[i].out_fds[b]);
                exit(EXIT_SUCCESS);
            }
        }

        for (int i = 0; i < nstages - 1; i++) { close(pipes[i][0]); close(pipes[i][1]); }
        for (int i = 0; i < nstages; i++) wait(NULL);
    }

    for (int i = 0; i < nstages; i++)
        for (int j = 0; j < stages[i].nout; j++) close(stages[i].out_fds[j]);

    free(wordbuf);
}
