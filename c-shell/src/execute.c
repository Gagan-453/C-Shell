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

    int out_fds[1024];
    int out_count = 0;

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
        else if (tlist->tokens[i].type == TOKEN_GT || tlist->tokens[i].type == TOKEN_GTGT) {
            if (i+1 < tlist->count && tlist->tokens[i+1].type == TOKEN_WORD) {
                int flags = O_WRONLY | O_CREAT;
                if (tlist->tokens[i].type == TOKEN_GT) {
                    flags|=O_TRUNC;
                }
                else {
                    flags |= O_APPEND;
                }
                int fd = open(tlist->tokens[i+1].value, flags, 0644);
                if (fd<0) {
                    fprintf(stderr, "cshell: unable to create file for writing\n");
                    for (int j = 0; j < out_count; j++) close(out_fds[j]);
                    free(filtered_list.tokens);
                    return;
                }
                out_fds[out_count++] = fd;
                i++;
            }
        }
        else {
            filtered_list.tokens[filtered_list.count++] = tlist->tokens[i];
        }
    }

    if (filtered_list.count == 0 || filtered_list.tokens[0].type != TOKEN_WORD) {
        for (int j=0; j<out_count; j++) close(out_fds[j]);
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

    int saved_stdout = -1;
    int out_tmp_fd = -1;
    if (out_count > 0) {
        char temp_filename[] = "/tmp/cshell_out_XXXXXX";
        out_tmp_fd = mkstemp(temp_filename);
        if (out_tmp_fd < 0) {
            fprintf(stderr, "cshell: unable to create file for writing\n");
            if (saved_stdin != -1) { dup2(saved_stdin, STDIN_FILENO); close(saved_stdin); }
            for (int j = 0; j < out_count; j++) close(out_fds[j]);
            free(filtered_list.tokens);
            return;
        }
        unlink(temp_filename);
        saved_stdout = dup(STDOUT_FILENO);
        dup2(out_tmp_fd, STDOUT_FILENO);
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

    if (out_count > 0) {
        fflush(stdout);
        dup2(saved_stdout, STDOUT_FILENO);
        close(saved_stdout);
        
        lseek(out_tmp_fd, 0, SEEK_SET);
        char buf[4096];
        ssize_t bytes;
        while ((bytes = read(out_tmp_fd, buf, sizeof(buf))) > 0) {
            for (int i = 0; i < out_count; i++) {
                write(out_fds[i], buf, bytes);
            }
        }
        close(out_tmp_fd);
        for (int i = 0; i < out_count; i++) {
            close(out_fds[i]);
        }
    }

    //give control back to keyabord
    if (saved_stdin != -1) {
        dup2(saved_stdin, STDIN_FILENO);
        close(saved_stdin);
    }

    free(filtered_list.tokens);
}