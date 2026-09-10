#ifndef SHELL_H
#define SHELL_H

void print_prompt(void);
void shell_loop(void);

extern pid_t shell_pgid;
extern int shell_is_interactive;


#endif