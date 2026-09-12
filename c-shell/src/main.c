/* Shell entry point: sets up job control and signal handling, then runs
 * the read-parse-execute loop until end of input. */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include <signal.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/wait.h>
#include "shell.h"
#include "lexer.h"
#include "parser.h"
#include "execute.h"
#include "jobs.h"

char shell_home[PATH_MAX];

/* The shell leads its own process group, but may only touch the terminal
 * when stdin is a tty; with input piped from a file there is no job
 * control and every tcsetpgrp() is skipped. */
pid_t shell_pgid;
int shell_is_interactive;

/* Reaps finished children and nothing else: the completion messages are
 * queued and printed by the main loop, since printf() is not safe here.
 * errno is preserved because waitpid() would otherwise overwrite the
 * value the interrupted code is about to check. */
static void sigchld_handler(int sig) {
    (void)sig;
    int saved_errno = errno;
    jobs_sigchld_reap();
    errno = saved_errno;
}

static volatile sig_atomic_t g_prompt_interrupted = 0;

/* Keeps Ctrl-C and Ctrl-Z from killing the shell: raising the flag makes
 * the blocking wait below return EINTR so the prompt can be redrawn. A
 * foreground job owns the terminal, so those signals go to it instead. */
static void interactive_signal_handler(int sig) {
    (void)sig;
    g_prompt_interrupted = 1;
}

/* Waits for a line on stdin, returning -1 when a signal or a finished
 * background job should interrupt the prompt instead.
 *
 * pselect() restores the mask with SIGCHLD unblocked for exactly the
 * duration of the wait, so a child that exits between the queue check and
 * the start of the wait stays pending rather than being missed. */
static int wait_for_input(void) {
    sigset_t block, orig;
    sigemptyset(&block);
    sigaddset(&block, SIGCHLD);
    sigprocmask(SIG_BLOCK, &block, &orig);

    if (jobs_notifications_pending()) {
        sigprocmask(SIG_SETMASK, &orig, NULL);
        errno = EINTR;
        return -1;
    }

    g_prompt_interrupted = 0;
    int r, saved;
    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        r = pselect(STDIN_FILENO + 1, &rfds, NULL, NULL, NULL, &orig);
        saved = errno;
        if (r >= 0 || saved != EINTR) break;
        /* Redraw only if there is something to show; a child event with
         * nothing printable just resumes waiting. */
        if (g_prompt_interrupted || jobs_notifications_pending()) break;
    }

    sigprocmask(SIG_SETMASK, &orig, NULL);
    errno = saved;
    if (r < 0 && saved == EINTR) return -1;
    return 0;   /* ready (or some other error: let getline() report it) */
}

/* Prompt, read, tokenize, parse, execute, repeat. */
void shell_loop(void) {
    char *line = NULL;
    size_t len = 0;
    ssize_t nread;
    int eof_streak = 0; /* consecutive EOFs refused because jobs are stopped */

    while (1) {
        jobs_flush_notifications();
        print_prompt();

        if (wait_for_input() < 0) {
            /* Interrupted at an idle prompt: move off the prompt line and
             * let the next iteration redraw it. */
            printf("\n");
            fflush(stdout);
            continue;
        }

        errno = 0;
        nread = getline(&line, &len, stdin);

        if (nread == -1) {
            if (errno == EINTR) {
                clearerr(stdin);
                printf("\n");
                continue;
            }

            /* Real end of input. The first one is refused while jobs are
             * still stopped; a second one in a row exits anyway. */
            if (jobs_has_stopped_jobs() && eof_streak == 0) {
                fprintf(stderr, "cshell: there are stopped jobs\n");
                eof_streak = 1;
                clearerr(stdin);
                continue;
            }
            printf("\n");
            break;
        }

        eof_streak = 0;

        if (line[nread - 1] == '\n') {
            line[nread - 1] = '\0';
        }

        TokenList tlist = tokenize(line);

        if (!tlist.error) {
            if (!parse(&tlist)) {
                fprintf(stderr, "cshell: invalid syntax\n");
            } else {
                execute_command(&tlist);
            }
        }

        free_token_list(&tlist);
    }
    free(line);
}

int main(void) {
    /* The directory the shell starts in is what `~` means from now on. */
    if (getcwd(shell_home, sizeof(shell_home)) == NULL) {
        perror("getcwd failed");
        return 1;
    }

    /* Unbuffered stdin: a forked child would inherit a copy of the buffer
     * and swallow input meant for the shell, and pselect() can only see
     * bytes the kernel still holds, not ones sitting in a stdio buffer. */
    setvbuf(stdin, NULL, _IONBF, 0);

    shell_pgid = getpid();
    setpgid(shell_pgid, shell_pgid); /* harmless no-op if we already are one */
    shell_is_interactive = isatty(STDIN_FILENO);

    /* Ignored so that handing the terminal to a job, or a background read,
     * cannot stop the shell itself. Children restore the defaults. */
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);

    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid);

    struct sigaction sa_int;
    sa_int.sa_handler = interactive_signal_handler;
    sigemptyset(&sa_int.sa_mask);
    sa_int.sa_flags = 0; /* no SA_RESTART: the prompt wait must see EINTR */
    if (sigaction(SIGINT, &sa_int, NULL) == -1)  { perror("sigaction"); return 1; }
    if (sigaction(SIGTSTP, &sa_int, NULL) == -1) { perror("sigaction"); return 1; }

    struct sigaction sa_alarm;
    sa_alarm.sa_handler = execute_alarm_handler;
    sigemptyset(&sa_alarm.sa_mask);
    sa_alarm.sa_flags = 0; /* no SA_RESTART: the timeout must break the wait */
    if (sigaction(SIGALRM, &sa_alarm, NULL) == -1) { perror("sigaction"); return 1; }

    jobs_init();   /* before the SIGCHLD handler can ever look at the table */

    struct sigaction sa_chld;
    sa_chld.sa_handler = sigchld_handler;
    sigemptyset(&sa_chld.sa_mask);
    /* SA_RESTART so a finishing job does not make a read() inside a running
     * builtin fail; the prompt uses pselect(), which wakes up regardless.
     * SA_NOCLDSTOP is left off so stops and continues are reported too. */
    sa_chld.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa_chld, NULL) == -1) { perror("sigaction"); return 1; }

    shell_loop();

    jobs_kill_all();
    return 0;
}
