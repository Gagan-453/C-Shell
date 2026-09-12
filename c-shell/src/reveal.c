#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <dirent.h>
#include <sys/stat.h>
#include "reveal.h"
#include "hop.h"

extern char shell_home[PATH_MAX];

static int compare_strings(const void *a, const void *b) {
    return strcmp(*(const char **)a, *(const char **)b);
}

/* Q30: names containing blanks are quoted the way `ls` does it, i.e. with
 * single quotes. Q27 / B2.6: the trailing '/' is only for -t. */
static void print_entry(const char *name, int is_dir, int mark_dir) {
    int quote = (strpbrk(name, " \t") != NULL);
    printf("%s%s%s%s\n", quote ? "'" : "", name, quote ? "'" : "",
           (is_dir && mark_dir) ? "/" : "");
}

static void reveal_dir(const char *base_path, const char *prefix, int show_hidden, int recursive) {
    DIR *dir = opendir(base_path);
    if (!dir) {
        fprintf(stderr, "reveal: no such directory\n");
        return;
    }

    char **entries = NULL;
    int count = 0;
    int capacity = 16;
    entries = malloc(capacity * sizeof(char *));

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!show_hidden && entry->d_name[0] == '.') {
            continue;
        }
        if (show_hidden && (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)) {
            continue;
        }
        if (count >= capacity) {
            capacity *= 2;
            entries = realloc(entries, capacity * sizeof(char *));
        }
        entries[count] = strdup(entry->d_name);
        count++;
    }
    closedir(dir);

    qsort(entries, count, sizeof(char *), compare_strings);

    for (int i = 0; i < count; i++) {
        char full_path[PATH_MAX];
        char print_name[PATH_MAX];
        
        snprintf(full_path, PATH_MAX, "%s/%s", base_path, entries[i]);
        snprintf(print_name, PATH_MAX, "%s%s", prefix, entries[i]);

        struct stat st, lst;
        if (stat(full_path, &st) == 0) {
            int is_dir = S_ISDIR(st.st_mode);
            int is_symlink = (lstat(full_path, &lst) == 0 && S_ISLNK(lst.st_mode));

            print_entry(print_name, is_dir, recursive);

            if (is_dir && recursive && !is_symlink) {
                char new_prefix[PATH_MAX];
                int np = snprintf(new_prefix, PATH_MAX, "%s/", print_name);
                (void)np;
                reveal_dir(full_path, new_prefix, show_hidden, recursive);
            }
        }
        free(entries[i]);
    }
    free(entries);
}

void execute_reveal(TokenList *tlist) {
    int show_hidden = 0;
    int recursive = 0;
    char target[PATH_MAX] = ".";
    int target_set = 0;
    char *home = shell_home;

    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;
        
        char *arg = tlist->tokens[i].value;
            
        if (arg[0] == '-' && strlen(arg) > 1) {
            int is_flag = 1;
            for (size_t j = 1; j < strlen(arg); j++) {
                if (arg[j] != 'a' && arg[j] != 't') {
                    is_flag = 0;
                    break;
                }
            }

            if (!is_flag) {
                fprintf(stderr, "reveal: invalid syntax\n");
                return;
            }
            for (size_t j = 1; j < strlen(arg); j++) {
                if (arg[j] == 'a') show_hidden = 1;
                if (arg[j] == 't') recursive = 1;
            }
            continue;
         }

        if (target_set) {
            fprintf(stderr, "reveal: invalid syntax\n");
            return;
        }
        
        if (strcmp(arg, "~") == 0) {
            if (home) strcpy(target, home);
        } else if (arg[0] == '~' && arg[1] == '/') {
            snprintf(target, PATH_MAX, "%s%s", home, arg + 1);
        } else if (strcmp(arg, "-") == 0) {
            const char *prev = get_prev_dir();
            if (strlen(prev) == 0) {
                fprintf(stderr, "reveal: no such directory\n");
                return;
            }
            strcpy(target, prev);
        } else {
            /* A WORD token can be far longer than PATH_MAX (the lexer's
             * buffer is 8192 bytes), so copying it into a PATH_MAX-sized
             * buffer unconditionally is a stack overflow -- `reveal` on a
             * long enough argument used to crash the whole shell (verified:
             * SIGSEGV). No real path can be this long anyway, so treat it
             * the same as a nonexistent directory. */
            if (strlen(arg) >= sizeof(target)) {
                fprintf(stderr, "reveal: no such directory\n");
                return;
            }
            strcpy(target, arg);
        }
        target_set = 1;
    }

    /* B2.7: anything that is not an existing directory -- including a
     * regular file -- is "no such directory". */
    struct stat st;
    if (stat(target, &st) == 0 && S_ISDIR(st.st_mode)) {
        reveal_dir(target, "", show_hidden, recursive);
    } else {
        fprintf(stderr, "reveal: no such directory\n");
    }
}