#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>
#include "shell.h"
#include "lexer.h"
#include "parser.h"
#include "execute.h"
#include "jobs.h"

char shell_home[PATH_MAX];

/* Part E2: the shell is always its own process group leader; whether it is
 * also the terminal's controlling process (and so may call tcsetpgrp() at
 * all) depends on stdin actually being a tty -- both execute.c and this
 * file check shell_is_interactive before touching the terminal, so the
 * shell still runs correctly with input piped from a file, as our own
 * testing does throughout. */
pid_t shell_pgid;
int shell_is_interactive;

void sigchld_handler(int sig) {
    (void)sig;
    pid_t bg_pids[1024];
    int n = jobs_collect_bg_pids(bg_pids, 1024);

    for (int i = 0; i < n; i++) {
        int status;
        pid_t r = waitpid(bg_pids[i], &status, WNOHANG);
        if (r > 0) jobs_on_status_change(r, status);
    }
}

/* E2.1: installed for SIGINT and SIGTSTP so the shell itself is never
 * killed or stopped by them. Deliberately empty -- the only thing that
 * needs to happen when the shell (not a foreground job) receives one of
 * these is that the blocking getline() in shell_loop() returns EINTR
 * instead of the process dying, so the main loop can redraw the prompt.
 * A foreground job never delivers these signals here in the first place:
 * once it owns the terminal (tcsetpgrp in execute_wait_foreground), the
 * kernel sends terminal-generated signals to ITS process group, not the
 * shell's -- this handler only ever fires while the shell itself is the
 * terminal's foreground process group (i.e. sitting at the prompt). */
static void interactive_signal_handler(int sig) {
    (void)sig;
}

void shell_loop(void) {
    char *line = NULL;
    size_t len = 0;
    ssize_t read;
    int eof_streak = 0; /* E2.7/E2.8: consecutive "EOF while stopped jobs
                            exist" events with no other input in between */

    while (1) {
        print_prompt();
        errno = 0;
        read = getline(&line, &len, stdin);

        if (read == -1) {
            if (errno == EINTR) {
                /* SIGINT/SIGTSTP interrupted an idle read (E2.1) -- redraw
                   the prompt, nothing was typed. */
                clearerr(stdin);
                continue;
            }

            /* Genuine EOF (Ctrl-D) on an empty line. */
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

        if (line[read - 1] == '\n') {
            line[read - 1] = '\0';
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
    if (getcwd(shell_home, sizeof(shell_home)) == NULL) {
        perror("getcwd failed");
        return 1;
    }

    shell_pgid = getpid();
    setpgid(shell_pgid, shell_pgid); /* harmless no-op if we already are one */
    shell_is_interactive = isatty(STDIN_FILENO);
    if (shell_is_interactive) tcsetpgrp(STDIN_FILENO, shell_pgid); /* E2.2 baseline */

    /* E2.1: SIGTTOU/SIGTTIN would otherwise stop the shell itself the
     * moment a background job's terminal I/O (or our own tcsetpgrp calls
     * from a non-foreground pgid in edge cases) crossed paths with it. */
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);

    struct sigaction sa_int;
    sa_int.sa_handler = interactive_signal_handler;
    sigemptyset(&sa_int.sa_mask);
    sa_int.sa_flags = 0; /* no SA_RESTART: getline() must return EINTR */
    if (sigaction(SIGINT, &sa_int, NULL) == -1)  { perror("sigaction"); return 1; }
    if (sigaction(SIGTSTP, &sa_int, NULL) == -1) { perror("sigaction"); return 1; }

    struct sigaction sa_alarm;
    sa_alarm.sa_handler = execute_alarm_handler;
    sigemptyset(&sa_alarm.sa_mask);
    sa_alarm.sa_flags = 0; /* no SA_RESTART: the fg wait loop must see EINTR */
    if (sigaction(SIGALRM, &sa_alarm, NULL) == -1) { perror("sigaction"); return 1; }

    struct sigaction sa_chld;
    sa_chld.sa_handler = sigchld_handler;
    sigemptyset(&sa_chld.sa_mask);
    sa_chld.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa_chld, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    jobs_init();
    shell_loop();

    jobs_kill_all(); /* E2.10: SIGHUP every remaining background/stopped job,
                         don't wait for them */
    return 0;
}
