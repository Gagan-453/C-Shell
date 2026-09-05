#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lexer.h"

typedef enum {
    STATE_NORMAL,
    STATE_IN_DQUOTE,
    STATE_IN_SQUOTE,
    STATE_ESCAPE_NORMAL,
    STATE_ESCAPE_DQUOTE
} LexState;

static void add_token(TokenList *list, TokenType type, const char *val) {
    if (list->count >= list->capacity) {
        list->capacity = list->capacity == 0 ? 16 : list->capacity * 2;
        list->tokens = realloc(list->tokens, list->capacity * sizeof(Token));
    }
    list->tokens[list->count].type = type;
    if (val) {
        list->tokens[list->count].value = strdup(val);
    } else {
        list->tokens[list->count].value = NULL;
    }
    list->count++;
}

TokenList tokenize(const char *input) {
    TokenList list = {NULL, 0, 0, 0};
    LexState state = STATE_NORMAL;
    char buffer[8192];
    const int BUFMAX = 8191;
    int buf_idx = 0;
    int had_quote = 0;  
    int i = 0;
    char c;

    while ((c = input[i]) != '\0') {
        switch (state) {
            case STATE_NORMAL:
                if (c == '"') {
                    state = STATE_IN_DQUOTE;
                    had_quote = 1;
                } else if (c == '\'') {
                    state = STATE_IN_SQUOTE;
                    had_quote = 1;
                } else if (c == '\\') {
                    state = STATE_ESCAPE_NORMAL;
                } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    if (buf_idx > 0 || had_quote) {
                        buffer[buf_idx] = '\0';
                        add_token(&list, TOKEN_WORD, buffer);
                        buf_idx = 0;
                        had_quote = 0;
                    }
                } else if (c == '>' || c == '<' || c == '|' || c == ';' || c == '&') {
                    if (buf_idx > 0 || had_quote) {
                        buffer[buf_idx] = '\0';
                        add_token(&list, TOKEN_WORD, buffer);
                        buf_idx = 0;
                        had_quote = 0;
                    }
                    if (c == '>' && input[i+1] == '>') {
                        add_token(&list, TOKEN_GTGT, NULL);
                        i++;
                    } else if (c == '>') {
                        add_token(&list, TOKEN_GT, NULL);
                    } else if (c == '<') {
                        add_token(&list, TOKEN_LT, NULL);
                    } else if (c == '|') {
                        add_token(&list, TOKEN_PIPE, NULL);
                    } else if (c == ';') {
                        add_token(&list, TOKEN_SEMI, NULL);
                    } else if (c == '&') {
                        add_token(&list, TOKEN_AMP, NULL);
                    }
                } else {
                    if (buf_idx < BUFMAX) buffer[buf_idx++] = c;
                }
                break;

            case STATE_IN_DQUOTE:
                if (c == '"') {
                    state = STATE_NORMAL;
                } else if (c == '\\') {
                    state = STATE_ESCAPE_DQUOTE;
                } else {
                    if (buf_idx < BUFMAX) buffer[buf_idx++] = c;
                }
                break;

            case STATE_IN_SQUOTE:
                if (c == '\'') {
                    state = STATE_NORMAL;
                } else {
                    if (buf_idx < BUFMAX) buffer[buf_idx++] = c;
                }
                break;

            case STATE_ESCAPE_NORMAL:
                if (buf_idx < BUFMAX) buffer[buf_idx++] = c;
                state = STATE_NORMAL;
                break;

            case STATE_ESCAPE_DQUOTE:
                if (c != '"' && c != '\\') {
                    if (buf_idx < BUFMAX) buffer[buf_idx++] = '\\';
                }
                if (buf_idx < BUFMAX) buffer[buf_idx++] = c;
                state = STATE_IN_DQUOTE;
                break;
        }
        i++;
    }

    if (state != STATE_NORMAL) {
        fprintf(stderr, "cshell: invalid syntax\n");
        list.error = 1;
        return list;
    }

    if (buf_idx > 0 || had_quote) {
        buffer[buf_idx] = '\0';
        add_token(&list, TOKEN_WORD, buffer);
    }

    return list;
}

void free_token_list(TokenList *list) {
    for (int i = 0; i < list->count; i++) {
        if (list->tokens[i].value) {
            free(list->tokens[i].value);
        }
    }
    free(list->tokens);
    list->tokens = NULL;
    list->count = 0;
    list->capacity = 0;
}