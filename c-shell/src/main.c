#include "stdio.h"
#include "stdlib.h"
#include "shell.h"
#include "lexer.h"
#include "parser.h"
#include "execute.h"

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
    shell_loop();
    return 0;
}