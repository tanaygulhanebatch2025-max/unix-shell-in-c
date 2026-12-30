#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int parent_builtin(const char *name)
{
    const char *names[] = { "cd", "pwd", "echo", "ls", "history", "jobs", "setenv",
                            "unsetenv", "fg", "bg", "kill", "exit" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(name, names[i])) return 1;
    return 0;
}


static int run_parent_builtin(ShellState *shell, Pipeline *pipeline)
{
    Command *command = &pipeline->commands[0];
    int saved_in = -1, saved_out = -1;
    fflush(NULL);
    if (command->input_path) {
        saved_in = dup(STDIN_FILENO);
        if (saved_in < 0 || apply_redirections(&(Command){ .input_path = command->input_path }) < 0) {
            if (saved_in >= 0) close(saved_in);
            return 1;
        }
    }
    if (command->output_path) {
        saved_out = dup(STDOUT_FILENO);
        if (saved_out < 0 || apply_redirections(&(Command){ .output_path = command->output_path,
                                                          .append_output = command->append_output }) < 0) {
            if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
            if (saved_out >= 0) close(saved_out);
            return 1;
        }
    }
    int handled = 0;
    int status = run_builtin(shell, command, 1, &handled);
    fflush(NULL);
    if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
    if (saved_out >= 0) { dup2(saved_out, STDOUT_FILENO); close(saved_out); }
    return handled ? status : 127;
}

static void terminate_spawned(pid_t pgid, const pid_t *pids, size_t count)
{
    if (pgid > 0) kill(-pgid, SIGKILL);
    for (size_t i = 0; i < count; i++) {
        while (waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {}
    }
}

int execute_pipeline(ShellState *shell, Pipeline *pipeline)
{
    if (pipeline->command_count == 1 && !pipeline->background &&
        parent_builtin(pipeline->commands[0].argv[0]))
        return run_parent_builtin(shell, pipeline);

    int previous_read = -1;
    pid_t pgid = 0, pids[MAX_PIPE_COMMANDS];
    size_t spawned = 0;
    int launch_gate[2] = { -1, -1 };
    if (shell->interactive && !pipeline->background && pipe(launch_gate) < 0) {
        perror("pipe launch gate");
        return 1;
    }
    fflush(NULL);
    for (size_t i = 0; i < pipeline->command_count; i++) {
        int pipe_fds[2] = { -1, -1 };
        /* Each pipe connects this stage's stdout to the next stage's stdin. */
        if (i + 1 < pipeline->command_count && pipe(pipe_fds) < 0) {
            perror("pipe");
            if (previous_read >= 0) close(previous_read);
            if (launch_gate[0] >= 0) close(launch_gate[0]);
            if (launch_gate[1] >= 0) close(launch_gate[1]);
            terminate_spawned(pgid, pids, spawned);
            return 1;
        }
        /* fork creates one child per stage; all stages join the same process group. */
        pid_t child = fork();
        if (child < 0) {
            perror("fork");
            if (previous_read >= 0) close(previous_read);
            if (pipe_fds[0] >= 0) close(pipe_fds[0]);
            if (pipe_fds[1] >= 0) close(pipe_fds[1]);
            if (launch_gate[0] >= 0) close(launch_gate[0]);
            if (launch_gate[1] >= 0) close(launch_gate[1]);
            terminate_spawned(pgid, pids, spawned);
            return 1;
        }
        if (child == 0) {
            pid_t child_pgid = pgid == 0 ? getpid() : pgid;
            if (setpgid(0, child_pgid) < 0 && getpgrp() != child_pgid) {
                perror("setpgid child");
                _exit(1);
            }
            if (launch_gate[1] >= 0) close(launch_gate[1]);
            signal(SIGINT, SIG_DFL); signal(SIGTSTP, SIG_DFL);
            signal(SIGTTIN, SIG_DFL); signal(SIGTTOU, SIG_DFL); signal(SIGCHLD, SIG_DFL);
            if (previous_read >= 0 && dup2(previous_read, STDIN_FILENO) < 0) { perror("dup2"); _exit(1); }
            if (pipe_fds[1] >= 0 && dup2(pipe_fds[1], STDOUT_FILENO) < 0) { perror("dup2"); _exit(1); }
            if (previous_read >= 0) close(previous_read);
            if (pipe_fds[0] >= 0) close(pipe_fds[0]);
            if (pipe_fds[1] >= 0) close(pipe_fds[1]);
            if (apply_redirections(&pipeline->commands[i]) < 0) _exit(1);
            if (launch_gate[0] >= 0) {
                unsigned char release_token;
                ssize_t amount;
                do {
                    amount = read(launch_gate[0], &release_token, sizeof(release_token));
                } while (amount < 0 && errno == EINTR);
                close(launch_gate[0]);
                if (amount != 1) _exit(1);
            }
            int handled = 0;
            int status = run_builtin(shell, &pipeline->commands[i], 0, &handled);
            if (handled) {
                fflush(NULL);
                _exit(status);
            }
            /* execvp replaces this child image and returns only when execution fails. */
            execvp(pipeline->commands[i].argv[0], pipeline->commands[i].argv);
            int error = errno;
            fprintf(stderr, "%s: %s\n", pipeline->commands[i].argv[0], strerror(error));
            _exit(error == ENOENT ? 127 : 126);
        }
        if (pgid == 0) pgid = child;
        pids[spawned++] = child;
        if (setpgid(child, pgid) < 0) {
            int error = errno;
            int already_in_group = error == EACCES && getpgid(child) == pgid;
            if (error != ESRCH && !already_in_group) {
                errno = error;
                perror("setpgid parent");
                if (previous_read >= 0) close(previous_read);
                if (pipe_fds[0] >= 0) close(pipe_fds[0]);
                if (pipe_fds[1] >= 0) close(pipe_fds[1]);
                if (launch_gate[0] >= 0) close(launch_gate[0]);
                if (launch_gate[1] >= 0) close(launch_gate[1]);
                foreground_process_group = 0;
                terminate_spawned(pgid, pids, spawned);
                return 1;
            }
        }
        if (shell->interactive && !pipeline->background)
            foreground_process_group = (sig_atomic_t)pgid;
        if (previous_read >= 0) close(previous_read);
        if (pipe_fds[1] >= 0) close(pipe_fds[1]);
        previous_read = pipe_fds[0];
    }
    if (previous_read >= 0) close(previous_read);
    if (launch_gate[0] >= 0) close(launch_gate[0]);
    if (add_job(shell, pgid, pids, spawned, pipeline->text) < 0) {
        if (launch_gate[1] >= 0) close(launch_gate[1]);
        foreground_process_group = 0;
        terminate_spawned(pgid, pids, spawned);
        return 1;
    }
    size_t index = shell->job_count - 1;
    if (launch_gate[1] >= 0) {
        if (tcsetpgrp(STDIN_FILENO, pgid) < 0) {
            perror("tcsetpgrp");
            foreground_process_group = 0;
            close(launch_gate[1]);
            remove_job(shell, index);
            terminate_spawned(pgid, pids, spawned);
            return 1;
        }
        sigset_t terminal_signals, previous_mask;
        sigemptyset(&terminal_signals);
        sigaddset(&terminal_signals, SIGINT);
        sigaddset(&terminal_signals, SIGTSTP);
        if (sigprocmask(SIG_BLOCK, &terminal_signals, &previous_mask) == 0) {
            sig_atomic_t pending = pending_foreground_signals;
            pending_foreground_signals = 0;
            (void)sigprocmask(SIG_SETMASK, &previous_mask, NULL);
            if (pending & SHELL_PENDING_SIGINT) (void)kill(-pgid, SIGINT);
            if (pending & SHELL_PENDING_SIGTSTP) (void)kill(-pgid, SIGTSTP);
        }
        unsigned char release_tokens[MAX_PIPE_COMMANDS] = { 0 };
        size_t released = 0;
        struct sigaction ignore_sigpipe, old_sigpipe;
        memset(&ignore_sigpipe, 0, sizeof(ignore_sigpipe));
        ignore_sigpipe.sa_handler = SIG_IGN;
        sigemptyset(&ignore_sigpipe.sa_mask);
        if (sigaction(SIGPIPE, &ignore_sigpipe, &old_sigpipe) < 0) {
            perror("sigaction SIGPIPE");
            close(launch_gate[1]);
            if (tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0)
                perror("tcsetpgrp shell after launch failure");
            foreground_process_group = 0;
            remove_job(shell, index);
            terminate_spawned(pgid, pids, spawned);
            return 1;
        }
        int write_failed = 0;
        while (released < spawned) {
            ssize_t amount = write(launch_gate[1], release_tokens, spawned - released);
            if (amount < 0 && errno == EINTR) continue;
            if (amount <= 0) {
                if (amount == 0) errno = EIO;
                perror("write launch gate");
                write_failed = 1;
                break;
            }
            released += (size_t)amount;
        }
        if (sigaction(SIGPIPE, &old_sigpipe, NULL) < 0) {
            perror("restore SIGPIPE action");
            write_failed = 1;
            shell->should_exit = 1;
            shell->exit_status = 1;
        }
        close(launch_gate[1]);
        if (write_failed) {
            if (tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0)
                perror("tcsetpgrp shell after launch failure");
            foreground_process_group = 0;
            remove_job(shell, index);
            terminate_spawned(pgid, pids, spawned);
            return 1;
        }
    }
    if (pipeline->background) {
        printf("[%lu] %ld\n", shell->jobs[index].id, (long)pgid);
        return 0;
    }
    return wait_for_job(shell, index);
}
