#ifndef SHELL_H
#define SHELL_H

#include <sys/types.h>   /* pid_t -- don't rely on the includer for it */

void print_prompt(void);
void shell_loop(void);

extern pid_t shell_pgid;
extern int shell_is_interactive;

#endif
