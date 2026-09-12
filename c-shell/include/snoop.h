#ifndef SNOOP_H
#define SNOOP_H

#include "lexer.h"

/* Part F2: "snoop command [args...]" or "snoop -p pid" -- traces a
 * process's system calls with ptrace() and prints a summary table when it
 * finishes (or when Ctrl-C detaches an attached trace). */
void execute_snoop(TokenList *tlist);

#endif
