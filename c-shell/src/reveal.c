/* The reveal builtin: lists a directory, optionally including hidden
 * entries and optionally descending into subdirectories. */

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

/* Prints one entry, quoting names that contain blanks. The trailing
 * slash marks directories and is only used in the recursive listing. */
static void print_entry(const char *name, int is_dir, int mark_dir) {
    int quote = (strpbrk(name, " \t") != NULL);
    printf("%s%s%s%s\n", quote ? "'" : "", name, quote ? "'" : "",
           (is_dir && mark_dir) ? "/" : "");
}

/* Lists one directory in name order, recursing if asked. `prefix` is the
 * path built up so far, which nested entries are printed relative to. */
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
        /* "." and ".." are never listed, which also stops the recursion
         * from walking back up into itself. */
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

    /* Sorted on the bare name, before any trailing slash is added. */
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

            /* Symlinked directories are listed but not entered, since a
             * link pointing at an ancestor would recurse forever. */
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

/* reveal [-a] [-t] [~|.|..|-|path] -- at most one path, after the flags. */
void execute_reveal(TokenList *tlist) {
    int show_hidden = 0;
    int recursive = 0;
    char target[PATH_MAX] = ".";
    int target_set = 0;
    char *home = shell_home;

    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;

        char *arg = tlist->tokens[i].value;

        /* Flags come before the path, so once the path has been seen
         * anything else -- a second path or a late flag -- is invalid. */
        if (target_set) {
            fprintf(stderr, "reveal: invalid syntax\n");
            return;
        }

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
            /* Flags accumulate, so repeats and combinations are harmless. */
            for (size_t j = 1; j < strlen(arg); j++) {
                if (arg[j] == 'a') show_hidden = 1;
                if (arg[j] == 't') recursive = 1;
            }
            continue;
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
            /* A word can be longer than PATH_MAX, so copying it in blindly
             * would overflow target; no such path can exist anyway. */
            if (strlen(arg) >= sizeof(target)) {
                fprintf(stderr, "reveal: no such directory\n");
                return;
            }
            strcpy(target, arg);
        }
        target_set = 1;
    }

    /* Anything that is not an existing directory, a regular file
     * included, is reported the same way. */
    struct stat st;
    if (stat(target, &st) == 0 && S_ISDIR(st.st_mode)) {
        reveal_dir(target, "", show_hidden, recursive);
    } else {
        fprintf(stderr, "reveal: no such directory\n");
    }
}
