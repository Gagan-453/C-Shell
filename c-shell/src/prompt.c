#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include <pwd.h>
#include <sys/types.h>
#include "shell.h"

#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX 255
#endif

extern char shell_home[PATH_MAX];

void print_prompt() {
    char cwd[PATH_MAX];
    char hostname[1024];
    char *username = getenv("USER");
    struct passwd *pw = getpwuid(getuid());
    if (!username) username = pw ? pw->pw_name : "unknown";
    
    gethostname(hostname, sizeof(hostname));
    getcwd(cwd, sizeof(cwd));

    printf("<%s@%s:", username, hostname);

    // Check if the current directory starts with the shell_home path
    size_t hlen = strlen(shell_home);
    if (strncmp(cwd, shell_home, hlen) == 0 &&
        (cwd[hlen] == '\0' || cwd[hlen] == '/')) {
        // Print the '~', then print everything in cwd AFTER the shell_home part
        printf("~%s", cwd + hlen);
    } else {
        // If we are completely outside the shell's home, print the absolute path
        printf("%s", cwd);
    }
    printf("> ");
    fflush(stdout);
}