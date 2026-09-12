#ifndef SNOOP_H
#define SNOOP_H

#include "lexer.h"

/* Traces a process's system calls with ptrace and prints a summary when
 * it finishes, or when Ctrl-C detaches from it. */
void execute_snoop(TokenList *tlist);

#endif
