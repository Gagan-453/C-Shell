#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include "locate.h"

static int is_executable(const char *path) {
    struct stat st; // stat gives file information, including permissions
    if (stat(path, &st) == 0) {
        if (S_ISREG(st.st_mode) && (access(path, X_OK) == 0)) {
            return 1;
        }
    }
    return 0;
}

void execute_locate(TokenList *tlist) {
    char cwd[PATH_MAX];

    int nargs = 0;
    for (int i = 1; i < tlist->count; i++)
        if (tlist->tokens[i].type == TOKEN_WORD) nargs++;
    if (nargs == 0) {
        fprintf(stderr, "locate: invalid syntax\n");
        return;
    }
    
    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type != TOKEN_WORD) continue;
        
        char *cmd_name = tlist->tokens[i].value;
        int found = 0;
        
        
        // first check current directory
        if (getcwd(cwd, sizeof(cwd)) != NULL) {
            char full_path[PATH_MAX];
            int n = snprintf(full_path, PATH_MAX, "%s/%s", cwd, cmd_name);
            if (n > 0 && n < PATH_MAX && is_executable(full_path)) {
                printf("%s\n", full_path);
                found = 1;
             }
        }
        
        // then check path variables
        char *path_env = getenv("PATH");
        if (path_env != NULL) {
            char *path_copy = strdup(path_env);
            char *dir = strtok(path_copy, ":");
            
            while (dir != NULL) {
                char full_path[PATH_MAX];
                int n = snprintf(full_path, PATH_MAX, "%s/%s", dir, cmd_name);
                if (n > 0 && n < PATH_MAX && is_executable(full_path)) {
                    printf("%s\n", full_path);
                    found = 1;
                 }
                dir = strtok(NULL, ":");
            }
            free(path_copy);
        }
        
        if (!found) {
            fprintf(stderr, "locate: command not found (%s)\n", cmd_name);
        }
    }
}