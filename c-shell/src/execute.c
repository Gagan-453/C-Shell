#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include "execute.h"
#include "hop.h"
#include "reveal.h"
#include "peek.h"
#include "locate.h"
#include "external.h"

void execute_command(TokenList *tlist) {
    if (tlist->count == 0 ) {
        return;
    }
    char *input_files[1024];
    int input_count = 0;

    TokenList filtered_list;
    filtered_list.tokens = malloc(sizeof(Token)*tlist->count);
    filtered_list.count = 0;
    filtered_list.error = tlist->error;

    for (int i=0; i<tlist->count; i++) {
        if (tlist->tokens[i].type == TOKEN_LT) {
            if (i+1 < tlist->count && tlist->tokens[i+1].type == TOKEN_WORD) {
                input_files[input_count++] = tlist->tokens[i+1].value;
                i++;
            }
        }
        else {
            filtered_list.tokens[filtered_list.count++] = tlist->tokens[i];
        }
    }

    if (filtered_list.count == 0 || filtered_list.tokens[0].type != TOKEN_WORD) {
        free(filtered_list.tokens);
        return;
    }

    int saved_stdin = -1;
    int tmp_fd = -1;

    if (input_count > 0) {
        char temp_filename[] = "/tmp/cshell_in_XXXXXX";
        tmp_fd = mkstemp(temp_filename); //create a temporary file
        if (tmp_fd < 0) {
            fprintf(stderr, "cshell: no such file or directory\n");
            free(filtered_list.tokens);
            return;
        }
        unlink(temp_filename); // delete the temp file
    

    //write contents of input files to temporary file
    for (int i = 0; i < input_count; i++) {
            int fd = open(input_files[i], O_RDONLY);
            if (fd < 0) {
                fprintf(stderr, "cshell: no such file or directory\n");
                close(tmp_fd);
                free(filtered_list.tokens);
                return;
            }
            char buf[4096];
            ssize_t bytes;
            while ((bytes = read(fd, buf, sizeof(buf))) > 0) {
                write(tmp_fd, buf, bytes);
            }
            close(fd);
        }

        lseek(tmp_fd, 0, SEEK_SET);

        saved_stdin = dup(STDIN_FILENO); //STDIN_FILENO = 0. make a clone of fd 0
        dup2(tmp_fd, STDIN_FILENO); // overwrite new_fd so that it points wherever old_fd is pointing
        close(tmp_fd);
    }


    char *cmd = filtered_list.tokens[0].value;

    if (strcmp(cmd, "hop") == 0) {
        execute_hop(&filtered_list);
    } else if (strcmp(cmd, "reveal") == 0) {
        execute_reveal(&filtered_list);
    } else if (strcmp(cmd, "peek") == 0) {
        execute_peek(&filtered_list);
    } else if (strcmp(cmd, "locate") == 0) {
        execute_locate(&filtered_list);
    } else {
        execute_external(&filtered_list);
    }

    //give control back to keyabord
    if (saved_stdin != -1) {
        dup2(saved_stdin, STDIN_FILENO);
        close(saved_stdin);
    }

    free(filtered_list.tokens);
}