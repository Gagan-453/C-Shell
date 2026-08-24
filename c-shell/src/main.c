#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include "shell.h"
#include "lexer.h"
#include "parser.h"
#include "execute.h"

char shell_home[PATH_MAX];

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

    shell_loop();
    return 0;
}