#ifndef PING_H
#define PING_H

#include "lexer.h"

/* Part E4: "ping <target> <signal_number>". Runs directly in the shell's
 * own process -- it resolves targets against the shell's job table, which
 * only exists here. */
void execute_ping(TokenList *tlist);

#endif
