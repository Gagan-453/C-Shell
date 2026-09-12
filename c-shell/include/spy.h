#ifndef SPY_H
#define SPY_H

#include "lexer.h"

/* Part F1: "spy [pid]" -- lists a process's open files, read out of the
 * /proc filesystem. With no argument it reports on the shell itself. */
void execute_spy(TokenList *tlist);

#endif
