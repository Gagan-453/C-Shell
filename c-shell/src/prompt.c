#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <limits.h>
#include "shell.h"

#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX 255
#endif

void print_prompt(void) {
    char hostname[HOST_NAME_MAX];
    char cwd[PATH_MAX];
    char *username = getenv("USER");
    char *homedir = getenv("HOME");

    gethostname(hostname, sizeof(hostname));
    getcwd(cwd, sizeof(cwd));

    if (homedir != NULL && strncmp(cwd, homedir, strlen(homedir)) == 0) {
        printf("<%s@%s:~%s> ", username, hostname, cwd + strlen(homedir));
    } else {
        printf("<%s@%s:%s> ", username, hostname, cwd);
    }
    //fflush(stdout);
}