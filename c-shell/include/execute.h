#ifndef EXECUTE_H
#define EXECUTE_H

#include "lexer.h"

static void route_command(TokenList *tlist);
void execute_command(TokenList *tlist);
#endif