#ifndef PING_H
#define PING_H

#include "lexer.h"

/* Sends a signal to one of the shell's processes or job groups. Runs in
 * the shell itself, since it resolves targets against the job table. */
void execute_ping(TokenList *tlist);

#endif
