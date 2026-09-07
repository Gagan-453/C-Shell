#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include "external.h"

static int is_executable(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0) {
        if (S_ISREG(st.st_mode) && (access(path, X_OK) == 0)) return 1;
    }
    return 0;
}

static char* resolve_command_path(const char* cmd) {
    // if the command includes / search for executable at the exact location
    if (strchr(cmd, '/')!=NULL) {
        if (is_executable(cmd)) {
            return strdup(cmd);
        }
        return NULL;
    }
    int skip_cwd = 0;
    const char *search_cmd = cmd;

    if (cmd[0] == '%') {
        skip_cwd = 1;
        search_cmd = cmd+1; // skip % char move to next
    }

    if (!skip_cwd) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) != NULL) {
            char full_path[PATH_MAX];
            
           int n = snprintf(full_path, PATH_MAX, "%s/%s", cwd, search_cmd);
           if (n > 0 && n < PATH_MAX && is_executable(full_path)) {
              return strdup(full_path);
           }
        }
    }
    char *path_env = getenv("PATH");
    if (path_env != NULL) {
        char *path_copy = strdup(path_env);
        char *dir = strtok(path_copy, ":");

        while (dir != NULL) {
            char full_path[PATH_MAX];
            int n = snprintf(full_path, PATH_MAX, "%s/%s", dir, search_cmd);
            if (n > 0 && n < PATH_MAX && is_executable(full_path)) {
                free(path_copy);
                return strdup(full_path);
             }
            dir = strtok(NULL, ":");
        }
        free(path_copy);
    }

    return NULL;
}

int execute_external(TokenList *tlist) {
    char *cmd_name = tlist->tokens[0].value;
    char *resolved_path = resolve_command_path(cmd_name);

    // if there is no path for the given command
    if (resolved_path == NULL) {
        fprintf(stderr, "cshell: command not found (%s)\n", cmd_name);
        return 1; //failure
    }

    int arg_count = 0;
    for (int i = 0; i < tlist->count; i++) {
        if (tlist->tokens[i].type == TOKEN_WORD) {
            arg_count++;
        }
    }

    char **argv = malloc((arg_count + 1) * sizeof(char *));
    argv[0] = strdup(cmd_name[0] == '%' ? cmd_name + 1 : cmd_name);
    int arg_idx = 1;
    for (int i = 1; i < tlist->count; i++) {
        if (tlist->tokens[i].type == TOKEN_WORD) {
            argv[arg_idx++] = strdup(tlist->tokens[i].value);
        }
    }
    argv[arg_count] = NULL;

    fflush(stdout);

    pid_t pid = fork();

    if (pid < 0) {
        perror("fork failed");
    } else if (pid == 0) {
        execv(resolved_path, argv);
        perror("execv failed"); 
        exit(EXIT_FAILURE);
    } else {
        int status;
        waitpid(pid, &status, 0);
    }

    free(resolved_path);
    for (int i = 0; i < arg_count; i++) {
        free(argv[i]);
    }
    free(argv);
    return 0; //successful execution
}