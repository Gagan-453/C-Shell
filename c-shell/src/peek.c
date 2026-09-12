/* The peek builtin: prints files or standard input, optionally numbering
 * the lines and optionally in reverse order. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "peek.h"

#define CHUNK 4096

/* Prints one line without its newline. `num` is its position counting
 * only non-empty lines, which are the only ones that get numbered. */
static void emit_line(const char *s, size_t len, int show_lines, int num) {
    if (show_lines && len > 0) {
        printf("%d ", num);
    }
    fwrite(s, 1, len, stdout);
    putchar('\n');
}

/* Streams a source out in order, a line at a time. */
static void peek_normal(FILE *f, int show_lines, int *counter) {
    char *line = NULL;
    size_t len = 0;
    ssize_t n;

    while ((n = getline(&line, &len, f)) != -1) {
        if (n > 0 && line[n - 1] == '\n') n--;      /* strip newline */
        if (n > 0) (*counter)++;                    /* only non-empty lines count */
        emit_line(line, (size_t)n, show_lines, *counter);
    }
    free(line);
}

/* Reverses a source that cannot be seeked, such as a pipe or the
 * terminal, which leaves no choice but to hold it all in memory. */
static void peek_reverse_stream(FILE *f, int show_lines, int *counter) {
    char **lines = NULL;
    size_t *lens = NULL;
    int capacity = 16, count = 0;
    lines = malloc(capacity * sizeof(char *));
    lens  = malloc(capacity * sizeof(size_t));

    char *line = NULL;
    size_t len = 0;
    ssize_t n;

    while ((n = getline(&line, &len, f)) != -1) {
        if (n > 0 && line[n - 1] == '\n') n--;
        if (count >= capacity) {
            capacity *= 2;
            lines = realloc(lines, capacity * sizeof(char *));
            lens  = realloc(lens,  capacity * sizeof(size_t));
        }
        lines[count] = malloc((size_t)n + 1);
        memcpy(lines[count], line, (size_t)n);
        lines[count][n] = '\0';
        lens[count] = (size_t)n;
        count++;
    }
    free(line);

    /* Numbers follow the original order, so they are assigned going
     * forwards and then printed going backwards. */
    int *nums = malloc((size_t)(count > 0 ? count : 1) * sizeof(int));
    for (int i = 0; i < count; i++) {
        if (lens[i] > 0) (*counter)++;
        nums[i] = *counter;
    }
    for (int i = count - 1; i >= 0; i--) {
        emit_line(lines[i], lens[i], show_lines, nums[i]);
        free(lines[i]);
    }
    free(nums);
    free(lens);
    free(lines);
}

/* Reverses a regular file by seeking backwards through it a chunk at a
 * time, so the whole file never has to be held in memory. */
static void peek_reverse_seekable(int fd, int show_lines, int *counter) {
    off_t size = lseek(fd, 0, SEEK_END);
    if (size <= 0) return;

    /* A trailing newline ends the last line rather than starting a new
     * empty one, so it is dropped before the file is walked. */
    char last;
    lseek(fd, size - 1, SEEK_SET);
    if (read(fd, &last, 1) == 1 && last == '\n') size--;
    if (size == 0) { emit_line("", 0, show_lines, *counter); return; }

    /* Pass 1 counts the lines, since printing backwards means the highest
     * number is needed first. */
    int nonempty = 0;
    {
        char b[CHUNK];
        ssize_t n;
        off_t remaining = size;
        int cur_len = 0;
        lseek(fd, 0, SEEK_SET);
        while (remaining > 0 &&
               (n = read(fd, b, (size_t)(remaining < CHUNK ? remaining : CHUNK))) > 0) {
            remaining -= n;
            for (ssize_t i = 0; i < n; i++) {
                if (b[i] == '\n') { if (cur_len > 0) nonempty++; cur_len = 0; }
                else cur_len++;
            }
        }
        if (cur_len > 0) nonempty++;
    }
    int num = *counter + nonempty;
    *counter += nonempty;

    /* Pass 2 reads backwards; `tail` carries the piece of a line that was
     * split across a chunk boundary. */
    char buf[CHUNK];
    char *tail = malloc(1);
    size_t tail_len = 0;
    off_t pos = size;

    while (pos > 0) {
        size_t chunk = (size_t)(pos > CHUNK ? CHUNK : pos);
        pos -= chunk;
        lseek(fd, pos, SEEK_SET);
        ssize_t got = read(fd, buf, chunk);
        if (got <= 0) break;

        ssize_t end = got;
        for (ssize_t i = got - 1; i >= 0; i--) {
            if (buf[i] != '\n') continue;
            size_t head_len = (size_t)(end - (i + 1));
            char *whole = malloc(head_len + tail_len + 1);
            memcpy(whole, buf + i + 1, head_len);
            memcpy(whole + head_len, tail, tail_len);
            whole[head_len + tail_len] = '\0';
            emit_line(whole, head_len + tail_len, show_lines, num);
            if (head_len + tail_len > 0) num--;
            free(whole);
            free(tail);
            tail = malloc(1);
            tail_len = 0;
            end = i;
        }
        if (end > 0) { 
            char *nt = malloc((size_t)end + tail_len + 1);
            memcpy(nt, buf, (size_t)end);
            memcpy(nt + end, tail, tail_len);
            nt[(size_t)end + tail_len] = '\0';
            free(tail);
            tail = nt;
            tail_len = (size_t)end + tail_len;
        }
    }
    emit_line(tail, tail_len, show_lines, num);   /* the first line of the file */
    free(tail);
}

/* peek [-n] [-r] [file...] -- reads standard input if given no file. */
void execute_peek(TokenList *tlist) {
    int show_lines = 0;
    int reverse = 0;
    int files_start_idx = -1;
    int counter = 0; 

    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;

        char *arg = tlist->tokens[i].value;

        if (arg[0] == '-' && arg[1] != '\0') {
            for (size_t j = 1; arg[j] != '\0'; j++) {
                if (arg[j] != 'n' && arg[j] != 'r') {
                    fprintf(stderr, "peek: invalid syntax\n");
                    return;
                }
            }
            for (size_t j = 1; arg[j] != '\0'; j++) {
                if (arg[j] == 'n') show_lines = 1;
                if (arg[j] == 'r') reverse = 1;
            }
            continue;
        }
        files_start_idx = i;
        break;
    }

    if (files_start_idx == -1) {
        if (reverse) peek_reverse_stream(stdin, show_lines, &counter);
        else         peek_normal(stdin, show_lines, &counter);
        return;
    }

    for (int i = files_start_idx; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;

        char *filepath = tlist->tokens[i].value;

        if (strcmp(filepath, "-") == 0) {
            if (reverse) peek_reverse_stream(stdin, show_lines, &counter);
            else         peek_normal(stdin, show_lines, &counter);
            continue;
        }
        if (filepath[0] == '-') {   /* a lone "-" is stdin; anything else is not a name */
            fprintf(stderr, "peek: invalid syntax\n");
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

        if (reverse && S_ISREG(st.st_mode)) {           /* seekable: walk it backwards */
            int fd = open(filepath, O_RDONLY);
            if (fd != -1) { peek_reverse_seekable(fd, show_lines, &counter); close(fd); }
        } else if (reverse) {                           /* a fifo or device: buffer it */
            FILE *f = fopen(filepath, "r");
            if (f) { peek_reverse_stream(f, show_lines, &counter); fclose(f); }
        } else {
            FILE *f = fopen(filepath, "r");
            if (f) { peek_normal(f, show_lines, &counter); fclose(f); }
        }
    }
}
