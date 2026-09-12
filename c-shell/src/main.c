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

/* Part E2: the shell is always its own process group leader; whether it is
 * also the terminal's controlling process (and so may call tcsetpgrp() at
 * all) depends on stdin actually being a tty -- execute.c and this file
 * check shell_is_interactive before touching the terminal, so the shell
 * still runs correctly with input piped from a file. */
pid_t shell_pgid;
int shell_is_interactive;

/* D2.6 / D2.7: reap only. Everything it calls is async-signal-safe (waitpid
 * and plain memory writes); the messages are printed later by the main loop.
 * errno is saved/restored because waitpid() inside a handler would otherwise
 * clobber the errno that the interrupted code (e.g. the EINTR check after
 * pselect/getline below) is about to look at. */
static void sigchld_handler(int sig) {
    (void)sig;
    int saved_errno = errno;
    jobs_sigchld_reap();
    errno = saved_errno;
}

/* E2.1: installed for SIGINT and SIGTSTP so the shell itself is never killed
 * or stopped by them. It only raises a flag; its real job is to make the
 * blocking pselect()/getline() in shell_loop() return EINTR instead of the
 * process dying, so the loop can redraw the prompt. A foreground job never
 * delivers these signals here: once it owns the terminal (tcsetpgrp), the
 * kernel sends terminal-generated signals to ITS process group. */
static volatile sig_atomic_t g_prompt_interrupted = 0;

static void interactive_signal_handler(int sig) {
    (void)sig;
    g_prompt_interrupted = 1;
}

/* Blocks until stdin has a line (or EOF) ready, or until a signal arrives.
 * Returns 0 when input is ready, -1 (errno == EINTR) when interrupted by
 * Ctrl-C / Ctrl-Z at the prompt or by a background job finishing (D2.10:
 * "report its completion ... including when waiting for user input").
 *
 * pselect() atomically installs `orig` (SIGCHLD unblocked) for the duration
 * of the wait, so a SIGCHLD that lands between "check the queue" and "start
 * waiting" cannot be lost -- it stays pending while blocked and interrupts
 * pselect the instant the wait begins. */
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
        /* Interrupted. Redraw only for Ctrl-C/Ctrl-Z or a queued message;
         * a SIGCHLD that changed nothing printable (one stage of a pipeline
         * exiting, a bg job being stopped/continued) just keeps waiting. */
        if (g_prompt_interrupted || jobs_notifications_pending()) break;
    }

    sigprocmask(SIG_SETMASK, &orig, NULL);
    errno = saved;
    if (r < 0 && saved == EINTR) return -1;
    return 0;   /* ready (or some other error: let getline() report it) */
}

void shell_loop(void) {
    char *line = NULL;
    size_t len = 0;
    ssize_t nread;
    int eof_streak = 0; /* E2.7/E2.8: consecutive "EOF while stopped jobs
                            exist" events with no other input in between */

    while (1) {
        jobs_flush_notifications();  /* D2.8-D2.11: queued bg completions */
        print_prompt();              /* A1 */

        if (wait_for_input() < 0) {
            /* Ctrl-C/Ctrl-Z at an idle prompt (E2.1) or a bg job finished:
             * move off the prompt line; the next iteration prints any queued
             * messages and a fresh prompt. */
            printf("\n");
            fflush(stdout);
            continue;
        }

        errno = 0;
        nread = getline(&line, &len, stdin);   /* A2 */

        if (nread == -1) {
            if (errno == EINTR) {
                clearerr(stdin);
                printf("\n");
                continue;
            }

            /* Genuine EOF (Ctrl-D) on an empty line (E2.6, E2.9). */
            if (jobs_has_stopped_jobs() && eof_streak == 0) {
                fprintf(stderr, "cshell: there are stopped jobs\n"); /* E2.7 */
                eof_streak = 1;
                clearerr(stdin);
                continue;
            }
            printf("\n");
            break; /* E2.6 (no stopped jobs) or E2.8 (second Ctrl-D) */
        }

        eof_streak = 0; /* any successfully read line resets the streak */

        if (line[nread - 1] == '\n') {
            line[nread - 1] = '\0';
        }

        TokenList tlist = tokenize(line);      /* A3 lexer */

        if (!tlist.error) {
            if (!parse(&tlist)) {              /* A3 grammar */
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
    if (getcwd(shell_home, sizeof(shell_home)) == NULL) {   /* A1.2 */
        perror("getcwd failed");
        return 1;
    }

    /* Read stdin unbuffered. Two reasons: (1) every child the shell forks
     * inherits a copy of stdin's userspace buffer, so a buffered stdin would
     * leak the rest of a piped script into a builtin that reads stdin;
     * (2) wait_for_input() uses pselect() on fd 0, which can only see data
     * the kernel still holds -- bytes already sitting in a stdio buffer
     * would be invisible to it. */
    setvbuf(stdin, NULL, _IONBF, 0);

    shell_pgid = getpid();
    setpgid(shell_pgid, shell_pgid); /* harmless no-op if we already are one */
    shell_is_interactive = isatty(STDIN_FILENO);

    /* E2.1: SIGTTOU ignored so tcsetpgrp() from a background pgid does not
     * stop the shell. SIGTTIN too, for the same reason on reads. Children
     * reset both to SIG_DFL right after fork (execute.c). */
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);

    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid); /* E2 baseline */

    struct sigaction sa_int;
    sa_int.sa_handler = interactive_signal_handler;
    sigemptyset(&sa_int.sa_mask);
    sa_int.sa_flags = 0; /* no SA_RESTART: pselect()/getline() must return EINTR */
    if (sigaction(SIGINT, &sa_int, NULL) == -1)  { perror("sigaction"); return 1; }
    if (sigaction(SIGTSTP, &sa_int, NULL) == -1) { perror("sigaction"); return 1; }

    struct sigaction sa_alarm;
    sa_alarm.sa_handler = execute_alarm_handler;
    sigemptyset(&sa_alarm.sa_mask);
    sa_alarm.sa_flags = 0; /* no SA_RESTART: the fg wait loop must see EINTR (E3.5) */
    if (sigaction(SIGALRM, &sa_alarm, NULL) == -1) { perror("sigaction"); return 1; }

    jobs_init();   /* before the SIGCHLD handler can ever look at the table */

    struct sigaction sa_chld;
    sa_chld.sa_handler = sigchld_handler;
    sigemptyset(&sa_chld.sa_mask);
    /* SA_RESTART: a bg job finishing must not make read()/waitpid() inside
     * a running builtin or the foreground wait fail with EINTR. The prompt
     * wait uses pselect(), which is never restarted, so it still wakes up.
     * No SA_NOCLDSTOP: we want stop/continue reports for bg jobs (E1). */
    sa_chld.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa_chld, NULL) == -1) { perror("sigaction"); return 1; }

    shell_loop();

    jobs_kill_all(); /* E2.10: SIGHUP every remaining job, don't wait */
    return 0;
}
