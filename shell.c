#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    ShellState shell;
    memset(&shell, 0, sizeof(shell));
    shell.next_job_id = 1;
    shell.interactive = isatty(STDIN_FILENO);
    if (history_init(&shell.history) < 0) perror("history");
    if (initialize_shell(&shell) < 0) {
        history_destroy(&shell.history);
        return 1;
    }
    if (shell.interactive && initialize_prompt() < 0) {
        close_child_events();
        history_destroy(&shell.history);
        return 1;
    }

    char *line = NULL;
    size_t capacity = 0;
    if (shell.interactive) {
        capacity = MAX_LINE_LENGTH + 1;
        line = malloc(capacity);
        if (line == NULL) {
            perror("malloc input buffer");
            close_child_events();
            history_destroy(&shell.history);
            return 1;
        }
    }
    while (!shell.should_exit) {
        if (shell.interactive)
            pending_foreground_signals = 0;
        drain_child_events();
        reap_jobs(&shell, 1);
        if (shell.interactive) print_prompt();
        if (shell.interactive) {
            int read_result = read_interactive_line(&shell, line, capacity);
            if (read_result == 0) { putchar('\n'); break; }
            if (read_result == -2) { shell.last_status = 2; continue; }
            if (read_result < 0) break;
        } else {
            ssize_t length = getline(&line, &capacity, stdin);
            if (length < 0) {
                if (errno == EINTR) {
                    clearerr(stdin);
                    drain_child_events();
                    reap_jobs(&shell, 1);
                    continue;
                }
                break;
            }
            if (length > MAX_LINE_LENGTH) {
                fprintf(stderr, "my-shell: input line exceeds %d bytes\n", MAX_LINE_LENGTH);
                shell.last_status = 2;
                continue;
            }
            if (length > 0 && line[length - 1] == '\n') line[length - 1] = '\0';
        }
        if (line == NULL) {
            fprintf(stderr, "my-shell: input buffer unavailable\n");
            shell.last_status = 1;
            break;
        }
        if (line[0] == '\0') continue;
        if (validate_command_list(line) < 0) {
            shell.last_status = 2;
            continue;
        }
        history_add(&shell.history, line);

        size_t line_position = 0;
        size_t line_length = strlen(line);
        while (line_position < line_length && !shell.should_exit) {
            Token *tokens = NULL;
            size_t token_count = 0, consumed = 0;
            int background = 0;
            if (tokenize(line + line_position, shell.last_status, &tokens, &token_count,
                         &consumed, &background) < 0) {
                shell.last_status = 2;
                break;
            }
            if (consumed == 0) { free_tokens(tokens, token_count); break; }
            line_position += consumed;
            if (token_count == 0) { free_tokens(tokens, token_count); continue; }
            size_t position = 0;
            Pipeline pipeline;
            int result = parse_next_pipeline(tokens, token_count, &position, &pipeline);
            if (result < 0 || position != token_count) {
                shell.last_status = 2;
            } else if (result > 0) {
                pipeline.background = background;
                shell.last_status = execute_pipeline(&shell, &pipeline);
            }
            free_tokens(tokens, token_count);
        }
    }
    restore_prompt_terminal();
    shutdown_jobs(&shell);
    close_child_events();
    free(line);
    history_destroy(&shell.history);
    return shell.should_exit ? shell.exit_status : shell.last_status;
}
