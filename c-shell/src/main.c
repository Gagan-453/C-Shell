#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include <signal.h>
#include <sys/wait.h>
#include "shell.h"
#include "lexer.h"
#include "parser.h"
#include "execute.h"
#include "jobs.h"

char shell_home[PATH_MAX];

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

void shell_loop(void) {
    char *line = NULL;
    size_t len = 0;
    ssize_t read;

    while (1) {
        print_prompt();
        read = getline(&line, &len, stdin);
        
        if (read == -1) {
            printf("\n");
            break;
        }
        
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

    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    jobs_init();
    shell_loop();
    return 0;
}