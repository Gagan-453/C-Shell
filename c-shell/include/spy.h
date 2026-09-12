#ifndef SPY_H
#define SPY_H

#include "lexer.h"

/* Lists a process's open files from /proc, defaulting to the shell. */
void execute_spy(TokenList *tlist);

#endif
