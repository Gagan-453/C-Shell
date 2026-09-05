#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "peek.h"

static void peek_normal(FILE *f, int show_lines) {
    char *line = NULL;
    size_t len = 0;
    int line_num = 1;
    ssize_t read;
    
    while ((read = getline(&line, &len, f)) != -1) {
        int empty = (read == 0) || (read == 1 && line[0] == '\n');
        if (show_lines && !empty) {
            printf("%d ", line_num++);
         }
        printf("%s", line);
        if (line[read - 1] != '\n') {
            printf("\n");
        }
    }
    free(line);
}

static void peek_reverse_stream(FILE *f, int show_lines) {
    char **lines = NULL;
    int capacity = 16;
    int count = 0;
    lines = malloc(capacity * sizeof(char *));
    
    char *line = NULL;
    size_t len = 0;
    ssize_t read;
    
    while ((read = getline(&line, &len, f)) != -1) {
        if (count >= capacity) {
            capacity *= 2;
            lines = realloc(lines, capacity * sizeof(char *));
        }
        lines[count++] = strdup(line);
    }
    free(line);
    
    for (int i = count - 1; i >= 0; i--) {
        if (show_lines) {
            printf("%d ", i + 1);
        }
        printf("%s", lines[i]);
        if (lines[i][strlen(lines[i]) - 1] != '\n') {
            printf("\n");
        }
        free(lines[i]);
    }
    free(lines);
}

static int count_lines(int fd) {
    lseek(fd, 0, SEEK_SET);
    char buf[4096];
    int lines = 0;
    ssize_t bytes;
    int last_was_nl = 1;
    
    while ((bytes = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < bytes; i++) {
            if (buf[i] == '\n') lines++;
        }
        if (bytes > 0) last_was_nl = (buf[bytes - 1] == '\n');
    }
    if (!last_was_nl) lines++;
    return lines;
}

static void peek_reverse_seekable(int fd, int show_lines) {
    int total_lines = 1;
    if (show_lines) total_lines = count_lines(fd);

    off_t pos = lseek(fd, 0, SEEK_END);
    if (pos == 0) return;

    char buf[4096];
    char *leftover = malloc(1);
    leftover[0] = '\0';

    int is_last_char = 1;
    off_t file_size = pos;

    while (pos > 0) {
        size_t to_read = (pos > 4096) ? 4096 : pos;
        pos -= to_read;
        lseek(fd, pos, SEEK_SET);
        ssize_t bytes = read(fd, buf, to_read);

        ssize_t chunk_end = bytes;
        for (ssize_t i = bytes - 1; i >= 0; i--) {
            if (buf[i] == '\n') {
                if (is_last_char && i == bytes - 1 && pos + to_read == (size_t)file_size) {
                     chunk_end = i;
                     is_last_char = 0;
                     continue;
                }
                
                if (show_lines) printf("%d ", total_lines--);
                
                for (ssize_t j = i + 1; j < chunk_end; j++) {
                    putchar(buf[j]);
                }
                printf("%s\n", leftover);
                
                free(leftover);
                leftover = malloc(1);
                leftover[0] = '\0';
                
                chunk_end = i;
            }
            is_last_char = 0;
        }

        if (chunk_end > 0) {
            char *new_leftover = malloc(chunk_end + strlen(leftover) + 1);
            memcpy(new_leftover, buf, chunk_end);
            strcpy(new_leftover + chunk_end, leftover);
            free(leftover);
            leftover = new_leftover;
        }
    }

    if (strlen(leftover) > 0) {
        if (show_lines) printf("%d ", total_lines--);
        printf("%s\n", leftover);
    }
    free(leftover);
}

void execute_peek(TokenList *tlist) {
    int show_lines = 0;
    int reverse = 0;
    int files_start_idx = -1;

    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;
        
        char *arg = tlist->tokens[i].value;
        
        if (arg[0] == '-' && strlen(arg) > 1) {
            int is_flag = 1;
            for (size_t j = 1; j < strlen(arg); j++) {
                if (arg[j] != 'n' && arg[j] != 'r') {
                    is_flag = 0;
                    break;
                }
            }
            if (is_flag) {
                for (size_t j = 1; j < strlen(arg); j++) {
                    if (arg[j] == 'n') show_lines = 1;
                    if (arg[j] == 'r') reverse = 1;
                }
                continue;
            }
        }
        files_start_idx = i;
        break;
    }

    if (files_start_idx == -1) {
        if (reverse) {
            peek_reverse_stream(stdin, show_lines);
        } else {
            peek_normal(stdin, show_lines);
        }
        return;
    }

    for (int i = files_start_idx; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;
        
        char *filepath = tlist->tokens[i].value;

        if (strcmp(filepath, "-") == 0) {
            if (reverse) {
                peek_reverse_stream(stdin, show_lines);
            } else {
                peek_normal(stdin, show_lines);
            }
            continue;
        }

        struct stat st;
        if (stat(filepath, &st) == -1) {
            fprintf(stderr, "peek: no such file or directory\n");
            continue;
        }
        
        if (S_ISDIR(st.st_mode)) {
            fprintf(stderr, "peek: is a directory\n");
            continue;
        }

        if (reverse) {
            int fd = open(filepath, O_RDONLY);
            if (fd != -1) {
                peek_reverse_seekable(fd, show_lines);
                close(fd);
            }
        } else {
            FILE *f = fopen(filepath, "r");
            if (f) {
                peek_normal(f, show_lines);
                fclose(f);
            }
        }
    }
}