#include "stdio.h"
#include "string.h"
#include "execute.h"
#include "hop.h"

void execute_command(TokenList *tlist) {
    if (tlist->count == 0 || tlist->tokens[0].type != TOKEN_WORD) {
        return;
    }

    char *cmd = tlist->tokens[0].value;

    if (strcmp(cmd, "hop") == 0) {
        execute_hop(tlist);
    } else {
        fprintf(stderr, "cshell: command not found: %s\n", cmd);
    }
}