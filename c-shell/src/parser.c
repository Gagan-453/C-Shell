#include <stdio.h>
#include "parser.h"

int parse_LINE(TokenList *list, int *pos);
int parse_ARG(TokenList *list, int *pos);
int parse_CMD(TokenList *list, int *pos);
int parse_TGT(TokenList *list, int *pos);
int parse_BG(TokenList *list, int *pos);

int parse(TokenList *list) {
    int pos = 0;
    
    if (list->count == 0) {
        return 1;
    }
    
    if (!parse_LINE(list, &pos)) {
        return 0;
    }
    
    if (pos < list->count) {
        return 0;
    }
    
    return 1;
}

int parse_LINE(TokenList *list, int *pos) {
    if (*pos >= list->count) {
        return 1;
    }
    
    if (list->tokens[*pos].type == TOKEN_WORD) {
        (*pos)++;
        return parse_ARG(list, pos);
    }
    
    return 1;
}

int parse_ARG(TokenList *list, int *pos) {
    if (*pos >= list->count) {
        return 1;
    }

    TokenType type = list->tokens[*pos].type;

    if (type == TOKEN_WORD) {
        (*pos)++;
        return parse_ARG(list, pos);
    } else if (type == TOKEN_LT || type == TOKEN_GT || type == TOKEN_GTGT) {
        (*pos)++;
        return parse_TGT(list, pos);
    } else if (type == TOKEN_PIPE || type == TOKEN_SEMI) {
        (*pos)++;
        return parse_CMD(list, pos);
    } else if (type == TOKEN_AMP) {
        (*pos)++;
        return parse_BG(list, pos);
    }
    
    return 0;
}

int parse_CMD(TokenList *list, int *pos) {
    if (*pos >= list->count) {
        return 0;
    }
    
    if (list->tokens[*pos].type == TOKEN_WORD) {
        (*pos)++;
        return parse_ARG(list, pos);
    }
    
    return 0;
}

int parse_TGT(TokenList *list, int *pos) {
    if (*pos >= list->count) {
        return 0;
    }
    
    if (list->tokens[*pos].type == TOKEN_WORD) {
        (*pos)++;
        return parse_ARG(list, pos);
    }
    
    return 0;
}

int parse_BG(TokenList *list, int *pos) {
    if (*pos >= list->count) {
        return 1;
    }
    
    if (list->tokens[*pos].type == TOKEN_WORD) {
        (*pos)++;
        return parse_ARG(list, pos);
    }
    
    return 1;
}