#ifndef MY_SHELL_HEADERS_H
#define MY_SHELL_HEADERS_H

#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

#define MAX_LINE_LENGTH 4096
#define MAX_ARGUMENTS 128
#define MAX_PIPE_COMMANDS 32
#define MAX_JOBS 64
#define MAX_HISTORY_ENTRIES 500
#define SHELL_PENDING_SIGINT 1
#define SHELL_PENDING_SIGTSTP 2

typedef struct {
    char *entries[MAX_HISTORY_ENTRIES];
    size_t count;
    char *path;
} History;

typedef struct {
    unsigned long id;
    pid_t pgid;
    pid_t pids[MAX_PIPE_COMMANDS];
    int states[MAX_PIPE_COMMANDS];
    int exit_statuses[MAX_PIPE_COMMANDS];
    size_t process_count;
    char command[MAX_LINE_LENGTH + 1];
} Job;

typedef struct {
    pid_t shell_pgid;
    int interactive;
    int last_status;
    int should_exit;
    int exit_status;
    History history;
    Job jobs[MAX_JOBS];
    size_t job_count;
    unsigned long next_job_id;
} ShellState;

typedef struct {
    char *argv[MAX_ARGUMENTS];
    size_t argc;
    char *input_path;
    char *output_path;
    int append_output;
} Command;

typedef struct {
    char *text;
    int is_operator;
} Token;

typedef struct {
    Command commands[MAX_PIPE_COMMANDS];
    size_t command_count;
    int background;
    char text[MAX_LINE_LENGTH + 1];
} Pipeline;

extern volatile sig_atomic_t foreground_process_group;
extern volatile sig_atomic_t pending_foreground_signals;

void print_prompt(void);
int initialize_prompt(void);
int read_interactive_line(ShellState *shell, char *line, size_t capacity);
void restore_prompt_terminal(void);
int tokenize(const char *line, int last_status, Token **tokens_out, size_t *count_out,
             size_t *consumed_out, int *background_out);
int validate_command_list(const char *line);
void free_tokens(Token *tokens, size_t count);
int parse_next_pipeline(Token *tokens, size_t token_count, size_t *position, Pipeline *pipeline);
int execute_pipeline(ShellState *shell, Pipeline *pipeline);
int run_builtin(ShellState *shell, Command *command, int in_parent, int *handled);
int history_init(History *history);
void history_add(History *history, const char *line);
void history_print(const History *history);
void history_destroy(History *history);
int apply_redirections(const Command *command);
int initialize_shell(ShellState *shell);
int child_event_fd(void);
void drain_child_events(void);
void close_child_events(void);
void reap_jobs(ShellState *shell, int notify);
void shutdown_jobs(ShellState *shell);
int add_job(ShellState *shell, pid_t pgid, const pid_t *pids, size_t count, const char *command);
int find_job(const ShellState *shell, const char *spec);
int wait_for_job(ShellState *shell, size_t index);
int resume_job(ShellState *shell, size_t index, int foreground);
void remove_job(ShellState *shell, size_t index);
void print_jobs(const ShellState *shell);

#endif
