#include "stdio.h"
#include "string.h"
#include "execute.h"
#include "hop.h"
#include "reveal.h"
#include "peek.h"
#include "locate.h"

void execute_command(TokenList *tlist) {
    if (tlist->count == 0 || tlist->tokens[0].type != TOKEN_WORD) {
        return;
    }

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0) {
        execute_hop(tlist);
    } else if (strcmp(cmd, "reveal") == 0) {
        execute_reveal(tlist);
    } else if (strcmp(cmd, "peek") == 0) {
        execute_peek(tlist);
    } else if (strcmp(cmd, "locate") == 0) {
        execute_locate(tlist);
    } else {
        fprintf(stderr, "cshell: command not found: %s\n", cmd);
    }
}