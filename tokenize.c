#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} Buffer;

static int buffer_char(Buffer *buffer, char value)
{
    if (buffer->length + 1 >= buffer->capacity) {
        size_t next = buffer->capacity ? buffer->capacity * 2 : 32;
        char *grown = realloc(buffer->data, next);
        if (grown == NULL) return -1;
        buffer->data = grown;
        buffer->capacity = next;
    }
    buffer->data[buffer->length++] = value;
    return 0;
}


static int buffer_text(Buffer *buffer, const char *value, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (buffer_char(buffer, value[i]) < 0) return -1;
    return 0;
}

static int append_token(Token **tokens, size_t *count, size_t *capacity,
                        const char *value, int is_operator)
{
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 16;
        Token *grown = realloc(*tokens, next * sizeof(**tokens));
        if (grown == NULL) return -1;
        *tokens = grown;
        *capacity = next;
    }
    (*tokens)[*count].text = strdup(value);
    if ((*tokens)[*count].text == NULL) return -1;
    (*tokens)[*count].is_operator = is_operator;
    (*count)++;
    return 0;
}

static int expand_variable(const char *line, size_t *position, int last_status, Buffer *word)
{
    (*position)++;
    if (line[*position] == '?') {
        char status_text[32];
        int length = snprintf(status_text, sizeof(status_text), "%d", last_status);
        (*position)++;
        return buffer_text(word, status_text, (size_t)length);
    }
    size_t start;
    size_t length;
    if (line[*position] == '{') {
        start = ++(*position);
        while (line[*position] && line[*position] != '}') (*position)++;
        if (line[*position] != '}') {
            return -2;
        }
        length = *position - start;
        (*position)++;
    } else {
        start = *position;
        if (!(isalpha((unsigned char)line[*position]) || line[*position] == '_'))
            return buffer_char(word, '$');
        while (isalnum((unsigned char)line[*position]) || line[*position] == '_') (*position)++;
        length = *position - start;
    }
    if (length == 0) return 0;
    char *name = strndup(line + start, length);
    if (name == NULL) return -1;
    const char *value = getenv(name);
    free(name);
    return value ? buffer_text(word, value, strlen(value)) : 0;
}

static int is_operator(char value)
{
    return value == ';' || value == '|' || value == '&' || value == '<' || value == '>';
}

int tokenize(const char *line, int last_status, Token **tokens_out, size_t *count_out,
             size_t *consumed_out, int *background_out)
{
    Token *tokens = NULL;
    size_t count = 0, capacity = 0, position = 0;
    Buffer word = { 0 };
    *background_out = 0;
    while (line[position]) {
        while (isspace((unsigned char)line[position])) position++;
        if (!line[position]) break;
        if (line[position] == ';' || line[position] == '&') {
            if (line[position] == '&') {
                size_t next = position + 1;
                while (isspace((unsigned char)line[next])) next++;
                if (line[next] == '&') {
                    fprintf(stderr, "my-shell: && is not supported\n");
                    goto syntax_failure;
                }
            }
            *background_out = line[position] == '&';
            position++;
            break;
        }
        if (is_operator(line[position])) {
            char op[3] = { line[position++], '\0', '\0' };
            if (op[0] == '>' && line[position] == '>') op[1] = line[position++];
            if (append_token(&tokens, &count, &capacity, op, 1) < 0) goto failure;
            continue;
        }
        word.length = 0;
        int started = 0;
        char quote = '\0';
        while (line[position]) {
            char current = line[position];
            if (!quote && (isspace((unsigned char)current) || is_operator(current))) break;
            if (!quote && (current == '\'' || current == '"')) {
                quote = current; started = 1; position++; continue;
            }
            if (quote && current == quote) { quote = '\0'; position++; continue; }
            if (current == '\\' && quote != '\'') {
                char next = line[position + 1];
                int escapable = quote != '"' || next == '$' || next == '"' || next == '\\';
                if (next && escapable) {
                    position++;
                    if (buffer_char(&word, line[position++]) < 0) goto failure;
                    started = 1; continue;
                }
            }
            if (current == '$' && quote != '\'') {
                int result = expand_variable(line, &position, last_status, &word);
                if (result == -2) {
                    fprintf(stderr, "my-shell: unterminated variable expansion\n");
                    goto syntax_failure;
                }
                if (result < 0) goto failure;
                started = 1; continue;
            }
            if (buffer_char(&word, current) < 0) goto failure;
            started = 1; position++;
        }
        if (quote) {
            fprintf(stderr, "my-shell: unclosed quote\n");
            goto syntax_failure;
        }
        if (started) {
            if (buffer_char(&word, '\0') < 0 ||
                append_token(&tokens, &count, &capacity, word.data, 0) < 0)
                goto failure;
        }
    }
    free(word.data);
    *tokens_out = tokens;
    *count_out = count;
    *consumed_out = position;
    return 0;

failure:
    fprintf(stderr, "my-shell: allocation failure while tokenizing input\n");
    free(word.data);
    free_tokens(tokens, count);
    return -1;

syntax_failure:
    free(word.data);
    free_tokens(tokens, count);
    return -1;
}

void free_tokens(Token *tokens, size_t count)
{
    for (size_t i = 0; i < count; i++) free(tokens[i].text);
    free(tokens);
}

int validate_command_list(const char *line)
{
    char quote = '\0';
    int escaped = 0;
    int segment_has_content = 0;
    int separator_pending = 0;

    for (size_t i = 0; line[i] != '\0'; i++) {
        char current = line[i];
        if (escaped) {
            escaped = 0;
            segment_has_content = 1;
            separator_pending = 0;
            continue;
        }
        if (current == '\\' && quote != '\'') {
            escaped = 1;
            continue;
        }
        if (quote != '\0') {
            if (current == quote) quote = '\0';
            segment_has_content = 1;
            separator_pending = 0;
            continue;
        }
        if (current == '\'' || current == '"') {
            quote = current;
            segment_has_content = 1;
            separator_pending = 0;
            continue;
        }
        if (current == '&' && line[i + 1] == '&') {
            fprintf(stderr, "my-shell: && is not supported\n");
            return -1;
        }
        if (current == ';' || current == '&') {
            if (!segment_has_content || separator_pending) {
                fprintf(stderr, "my-shell: unexpected command separator\n");
                return -1;
            }
            segment_has_content = 0;
            separator_pending = 1;
            continue;
        }
        if (!isspace((unsigned char)current)) {
            segment_has_content = 1;
            separator_pending = 0;
        }
    }

    if (escaped || quote != '\0') {
        return 0;
    }
    return 0;
}
