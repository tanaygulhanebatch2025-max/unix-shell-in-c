#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <stdio.h>
#include <string.h>

static int is_separator(const Token *token)
{
    return token->is_operator &&
           (strcmp(token->text, ";") == 0 || strcmp(token->text, "&") == 0);
}


int parse_next_pipeline(Token *tokens, size_t token_count, size_t *position, Pipeline *pipeline)
{
    memset(pipeline, 0, sizeof(*pipeline));
    size_t start = *position;
    while (*position < token_count && !is_separator(&tokens[*position])) (*position)++;
    size_t end = *position;
    if (*position < token_count) {
        pipeline->background = strcmp(tokens[*position].text, "&") == 0;
        (*position)++;
    }
    while (*position < token_count && is_separator(&tokens[*position])) (*position)++;
    if (start == end) return *position >= token_count ? 0 : parse_next_pipeline(tokens, token_count, position, pipeline);

    for (size_t i = start; i < end; i++) {
        size_t used = strlen(pipeline->text);
        if (used && used < MAX_LINE_LENGTH) pipeline->text[used++] = ' ';
        size_t copy = strlen(tokens[i].text);
        if (copy > MAX_LINE_LENGTH - used) copy = MAX_LINE_LENGTH - used;
        memcpy(pipeline->text + used, tokens[i].text, copy);
        pipeline->text[used + copy] = '\0';
    }

    pipeline->command_count = 1;
    Command *command = &pipeline->commands[0];
    for (size_t i = start; i < end; i++) {
        const char *token = tokens[i].text;
        if (tokens[i].is_operator && strcmp(token, "|") == 0) {
            if (command->argc == 0 || pipeline->command_count == MAX_PIPE_COMMANDS) {
                fprintf(stderr, "my-shell: invalid or too-long pipeline\n"); return -1;
            }
            command = &pipeline->commands[pipeline->command_count++];
            continue;
        }
        if (tokens[i].is_operator &&
            (strcmp(token, "<") == 0 || strcmp(token, ">") == 0 || strcmp(token, ">>") == 0)) {
            int input = strcmp(token, "<") == 0;
            if (++i >= end ||
                (tokens[i].is_operator &&
                 (strcmp(tokens[i].text, "|") == 0 || is_separator(&tokens[i]) ||
                  strcmp(tokens[i].text, "<") == 0 || strcmp(tokens[i].text, ">") == 0 ||
                  strcmp(tokens[i].text, ">>") == 0))) {
                fprintf(stderr, "my-shell: redirection requires a filename\n"); return -1;
            }
            if (input) {
                if (command->input_path) { fprintf(stderr, "my-shell: duplicate input redirection\n"); return -1; }
                command->input_path = tokens[i].text;
            } else {
                if (command->output_path) { fprintf(stderr, "my-shell: duplicate output redirection\n"); return -1; }
                command->output_path = tokens[i].text;
                command->append_output = strcmp(token, ">>") == 0;
            }
            continue;
        }
        if (command->argc >= MAX_ARGUMENTS - 1) { fprintf(stderr, "my-shell: too many arguments\n"); return -1; }
        command->argv[command->argc++] = tokens[i].text;
        command->argv[command->argc] = NULL;
    }
    for (size_t i = 0; i < pipeline->command_count; i++) {
        if (pipeline->commands[i].argc == 0) { fprintf(stderr, "my-shell: empty command in pipeline\n"); return -1; }
    }
    return 1;
}
