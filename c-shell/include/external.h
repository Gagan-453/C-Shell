#ifndef EXTERNAL_H
#define EXTERNAL_H

#include "lexer.h"

int execute_external(TokenList *tlist);


char *resolve_command_path(const char *cmd);

const char *command_display_name(const char *cmd);

#endif
