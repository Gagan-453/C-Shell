#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include "hop.h"
#include "frecency.h"

static char prev_dir[PATH_MAX] = "";
extern char shell_home[PATH_MAX];

void execute_hop(TokenList *tlist) {
    char cwd[PATH_MAX];
    char target[PATH_MAX]; // stores the dir path to jump into
    char *home = shell_home;

    if (tlist->count == 1) {
        getcwd(cwd, sizeof(cwd));
        // chdir to change directory
        // only hop -> change to home dir
        if (chdir(home) == 0) {
            strcpy(prev_dir, cwd);
            getcwd(cwd, sizeof(cwd));
            update_frecency(cwd);
        } else {
            fprintf(stderr, "hop: no such directory\n");
        }
        return;
    }

    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;

        char *arg = tlist->tokens[i].value;
        getcwd(cwd, sizeof(cwd));

        if (strcmp(arg, "~") == 0) {
            strcpy(target, home);
        } else if (strcmp(arg, "-") == 0) {
            /* B1: "-" is a no-op when there is no previous directory yet,
             * same as ".." at the root -- not an error. */
            if (strlen(prev_dir) == 0) {
                continue;
            }
            strcpy(target, prev_dir);
        } else if (arg[0] == '~' && arg[1] == '/') {
            snprintf(target, PATH_MAX, "%s%s", home, arg + 1);
        } else {
            /* A WORD token can be far longer than PATH_MAX (the lexer's
             * buffer is 8192 bytes), so copying it into a PATH_MAX-sized
             * buffer unconditionally is a stack overflow -- `hop` on a long
             * enough argument used to crash the whole shell (verified:
             * stack smashing / SIGABRT). No real path can be this long
             * anyway, so treat it the same as a nonexistent directory. */
            if (strlen(arg) >= sizeof(target)) {
                fprintf(stderr, "hop: no such directory\n");
                return;
            }
            strcpy(target, arg);
        }

        // change to target dir
        if (chdir(target) == 0) {
            strcpy(prev_dir, cwd);
            getcwd(cwd, sizeof(cwd));
            
            if (strcmp(arg, ".") != 0) update_frecency(cwd);
        } else {
            char *frecency_target = find_frecency_match(arg);
            if (frecency_target != NULL && chdir(frecency_target) == 0) {
                strcpy(prev_dir, cwd);
                getcwd(cwd, sizeof(cwd));
                update_frecency(cwd);
                printf("%s\n", cwd);
            } else {
                fprintf(stderr, "hop: no such directory\n");
                return; 
            }
        }
    }
}

const char* get_prev_dir(void) {
    return prev_dir;
}