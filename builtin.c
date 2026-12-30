#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int builtin_ls(Command *command)
{
    int show_hidden = 0;
    const char *path = NULL;
    for (size_t i = 1; i < command->argc; i++) {
        if (strcmp(command->argv[i], "-a") == 0) show_hidden = 1;
        else if (path == NULL) path = command->argv[i];
        else { fprintf(stderr, "ls: accepts one directory and optional -a\n"); return 2; }
    }
    if (path == NULL) path = ".";
    DIR *directory = opendir(path);
    if (directory == NULL) { fprintf(stderr, "ls: %s: %s\n", path, strerror(errno)); return 1; }
    struct dirent *entry;
    int first = 1;
    while ((entry = readdir(directory)) != NULL) {
        if (!show_hidden && entry->d_name[0] == '.') continue;
        printf("%s%s", first ? "" : "  ", entry->d_name);
        first = 0;
    }
    if (!first) putchar('\n');
    closedir(directory);
    return 0;
}

static int parse_signal(const char *text)
{
    if (!strcmp(text, "INT") || !strcmp(text, "SIGINT")) return SIGINT;
    if (!strcmp(text, "TERM") || !strcmp(text, "SIGTERM")) return SIGTERM;
    if (!strcmp(text, "KILL") || !strcmp(text, "SIGKILL")) return SIGKILL;
    if (!strcmp(text, "HUP") || !strcmp(text, "SIGHUP")) return SIGHUP;
    if (!strcmp(text, "STOP") || !strcmp(text, "SIGSTOP")) return SIGSTOP;
    if (!strcmp(text, "CONT") || !strcmp(text, "SIGCONT")) return SIGCONT;
    char *end = NULL;
    long number = strtol(text, &end, 10);
    return *end == '\0' && number > 0 && number <= 64 ? (int)number : -1;
}


static int builtin_kill(ShellState *shell, Command *command)
{
    int signal_number = SIGTERM;
    size_t target = 1;
    if (command->argc == 4 && !strcmp(command->argv[1], "-s")) {
        signal_number = parse_signal(command->argv[2]); target = 3;
    } else if (command->argc == 3 && command->argv[1][0] == '-') {
        signal_number = parse_signal(command->argv[1] + 1); target = 2;
    }
    if (signal_number < 0 || target >= command->argc || target + 1 != command->argc) {
        fprintf(stderr, "usage: kill [-SIGNAL | -s SIGNAL] PID|%%JOB\n"); return 2;
    }
    pid_t pid;
    int job_target = 0;
    int stopped_process = 0;
    if (command->argv[target][0] == '%') {
        int index = find_job(shell, command->argv[target]);
        if (index < 0) { fprintf(stderr, "kill: no such job: %s\n", command->argv[target]); return 1; }
        const Job *job = &shell->jobs[index];
        pid = -job->pgid;
        job_target = 1;
        for (size_t i = 0; i < job->process_count; i++) {
            if (job->states[i] == 1) {
                stopped_process = 1;
                break;
            }
        }
    } else {
        char *end = NULL;
        errno = 0;
        long value = strtol(command->argv[target], &end, 10);
        if (end == command->argv[target] || *end || errno == ERANGE || value <= 0 || value > INT_MAX) {
            fprintf(stderr, "kill: invalid PID\n"); return 2;
        }
        pid = (pid_t)value;
    }
    if (kill(pid, signal_number) < 0) {
        if (errno == ESRCH && job_target) {
            reap_jobs(shell, 0);
            return 0;
        }
        perror("kill");
        return 1;
    }
    if (job_target && stopped_process && signal_number != SIGCONT &&
        signal_number != SIGSTOP && signal_number != SIGKILL) {
        if (kill(pid, SIGCONT) < 0) {
            if (errno == ESRCH) reap_jobs(shell, 0);
            else {
                perror("kill(SIGCONT)");
                return 1;
            }
        }
    }
    return 0;
}

int run_builtin(ShellState *shell, Command *command, int in_parent, int *handled)
{
    *handled = 1;
    char **argv = command->argv;
    size_t argc = command->argc;
    if (!strcmp(argv[0], "cd")) {
        if (argc > 2) { fprintf(stderr, "cd: too many arguments\n"); return 2; }
        const char *target = argc == 1 ? getenv("HOME") : argv[1];
        if (target == NULL) { fprintf(stderr, "cd: HOME is not set\n"); return 1; }
        char old_path[MAX_LINE_LENGTH];
        int got_old = getcwd(old_path, sizeof(old_path)) != NULL;
        if (chdir(target) < 0) { fprintf(stderr, "cd: %s: %s\n", target, strerror(errno)); return 1; }
        char new_path[MAX_LINE_LENGTH];
        if (getcwd(new_path, sizeof(new_path)) != NULL) {
            if (got_old) setenv("OLDPWD", old_path, 1);
            setenv("PWD", new_path, 1);
        }
        return 0;
    }
    if (!strcmp(argv[0], "pwd")) {
        char cwd[MAX_LINE_LENGTH];
        if (getcwd(cwd, sizeof(cwd)) == NULL) { perror("pwd"); return 1; }
        puts(cwd); return 0;
    }
    if (!strcmp(argv[0], "echo")) {
        size_t first = argc > 1 && !strcmp(argv[1], "-n") ? 2 : 1;
        for (size_t i = first; i < argc; i++) printf("%s%s", i == first ? "" : " ", argv[i]);
        if (first == 1 || argc <= 1 || strcmp(argv[1], "-n") != 0) putchar('\n');
        return 0;
    }
    if (!strcmp(argv[0], "ls")) return builtin_ls(command);
    if (!strcmp(argv[0], "history")) { history_print(&shell->history); return 0; }
    if (!strcmp(argv[0], "jobs")) { reap_jobs(shell, 0); print_jobs(shell); return 0; }
    if (!strcmp(argv[0], "setenv")) {
        if (argc < 2 || argc > 3) { fprintf(stderr, "usage: setenv NAME [VALUE]\n"); return 2; }
        if (setenv(argv[1], argc == 3 ? argv[2] : "", 1) < 0) { perror("setenv"); return 1; }
        return 0;
    }
    if (!strcmp(argv[0], "unsetenv")) {
        if (argc != 2) { fprintf(stderr, "usage: unsetenv NAME\n"); return 2; }
        if (unsetenv(argv[1]) < 0) { perror("unsetenv"); return 1; }
        return 0;
    }
    if (!strcmp(argv[0], "fg") || !strcmp(argv[0], "bg")) {
        if (!in_parent) { fprintf(stderr, "%s: must run in the shell process\n", argv[0]); return 2; }
        if (argc > 2) { fprintf(stderr, "usage: %s [%%JOB]\n", argv[0]); return 2; }
        int index = find_job(shell, argc == 2 ? argv[1] : NULL);
        if (index < 0) { fprintf(stderr, "%s: no such job\n", argv[0]); return 1; }
        if (!strcmp(argv[0], "fg")) {
            printf("%s\n", shell->jobs[index].command);
            return resume_job(shell, (size_t)index, 1);
        }
        return resume_job(shell, (size_t)index, 0);
    }
    if (!strcmp(argv[0], "kill")) return builtin_kill(shell, command);
    if (!strcmp(argv[0], "exit")) {
        if (argc > 2) { fprintf(stderr, "usage: exit [status]\n"); return 2; }
        int status = shell->last_status;
        if (argc == 2) {
            char *end = NULL;
            errno = 0;
            long value = strtol(argv[1], &end, 10);
            if (end == argv[1] || *end || errno == ERANGE) {
                fprintf(stderr, "exit: numeric status required\n"); return 2;
            }
            status = (unsigned char)value;
        }
        if (in_parent) { shell->should_exit = 1; shell->exit_status = status; }
        return status;
    }
    *handled = 0;
    return 0;
}
