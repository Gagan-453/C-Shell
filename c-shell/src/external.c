#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include "external.h"

static int is_executable(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0) {
        if (S_ISREG(st.st_mode) && (access(path, X_OK) == 0)) return 1;
    }
    return 0;
}

/* Exported (see external.h) so snoop can resolve a command with exactly the
 * same rules the shell itself uses -- cwd first unless the name is prefixed
 * with '%', then $PATH -- instead of falling back to execvp's plain PATH
 * search. Returns a malloc'd path, or NULL if nothing executable matched. */
char* resolve_command_path(const char* cmd) {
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

/* Resolves and execve()s the command directly -- it never forks. Every
 * caller (execute.c's run_stage(), always reached inside a child that
 * execute.c already forked specifically to run this one stage, whether a
 * standalone foreground command, one stage of a pipeline, or a background
 * job) is itself the dedicated process meant to become this command, so
 * there is exactly one fork per external command, and this function either
 * replaces that process's image (success) or hands back a status for the
 * caller's exit(run_stage(...)) to propagate (failure) -- it must NEVER
 * call exit()/fork() itself for the "not found" case, only return, or a
 * caller that runs this inline (there is none today, but the contract
 * matters) could be killed outright instead of just failing this command. */
const char *command_display_name(const char *cmd) {
    return (cmd[0] == '%') ? cmd + 1 : cmd;
}

int execute_external(TokenList *tlist) {
    char *cmd_name = tlist->tokens[0].value;
    char *resolved_path = resolve_command_path(cmd_name);

    // if there is no path for the given command
    if (resolved_path == NULL) {
        fprintf(stderr, "cshell: command not found (%s)\n", command_display_name(cmd_name)); /* C1.5 */
        return 127; /* traditional shell "command not found" exit code. The
                       `;`-chain decision (D1.3) is NOT taken from this: a
                       standalone command is resolved in the parent before
                       forking (execute.c), and a failing pipeline stage
                       never stops the chain (C4.8). */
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

    execv(resolved_path, argv);

    /* Only reached if execv() itself failed (e.g. permissions changed out
     * from under us between the access() check above and now). We are
     * already the dedicated child for this command, so exiting here is
     * correct -- it ends only this one process, not the shell. */
    perror("execv failed");
    exit(EXIT_FAILURE);
}
