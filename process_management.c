#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int all_done(const Job *job)
{
    for (size_t i = 0; i < job->process_count; i++) if (job->states[i] != 2) return 0;
    return 1;
}


static int has_running(const Job *job)
{
    for (size_t i = 0; i < job->process_count; i++) if (job->states[i] == 0) return 1;
    return 0;
}

static int all_stopped_or_done(const Job *job)
{
    for (size_t i = 0; i < job->process_count; i++)
        if (job->states[i] == 0) return 0;
    return 1;
}

void remove_job(ShellState *shell, size_t index)
{
    if (index >= shell->job_count) return;
    memmove(&shell->jobs[index], &shell->jobs[index + 1],
            (shell->job_count - index - 1) * sizeof(shell->jobs[0]));
    shell->job_count--;
}

int add_job(ShellState *shell, pid_t pgid, const pid_t *pids, size_t count, const char *command)
{
    if (shell->job_count == MAX_JOBS) { fprintf(stderr, "my-shell: job table is full\n"); return -1; }
    if (shell->next_job_id == 0) {
        fprintf(stderr, "my-shell: job identifier space exhausted\n");
        return -1;
    }
    Job *job = &shell->jobs[shell->job_count++];
    memset(job, 0, sizeof(*job));
    job->id = shell->next_job_id++;
    job->pgid = pgid;
    job->process_count = count;
    memcpy(job->pids, pids, count * sizeof(*pids));
    snprintf(job->command, sizeof(job->command), "%s", command);
    return 0;
}

static void update_state(ShellState *shell, pid_t pid, int status)
{
    for (size_t j = 0; j < shell->job_count; j++) {
        Job *job = &shell->jobs[j];
        for (size_t i = 0; i < job->process_count; i++) {
            if (job->pids[i] != pid) continue;
            if (WIFEXITED(status)) {
                job->states[i] = 2;
                job->exit_statuses[i] = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                job->states[i] = 2;
                job->exit_statuses[i] = 128 + WTERMSIG(status);
            }
            else if (WIFSTOPPED(status)) job->states[i] = 1;
            else if (WIFCONTINUED(status)) job->states[i] = 0;
            return;
        }
    }
}

void reap_jobs(ShellState *shell, int notify)
{
    int status;
    pid_t pid;
    for (;;) {
        pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
        if (pid > 0) {
            update_state(shell, pid, status);
            continue;
        }
        if (pid < 0 && errno == EINTR) continue;
        if (pid < 0 && errno != ECHILD) perror("waitpid while reaping jobs");
        break;
    }
    for (size_t i = 0; i < shell->job_count;) {
        if (all_done(&shell->jobs[i])) {
            if (notify) printf("[%lu] done  %s\n", shell->jobs[i].id, shell->jobs[i].command);
            remove_job(shell, i);
        } else i++;
    }
}

static long milliseconds_until(const struct timespec *deadline)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return 0;
    long milliseconds = (long)(deadline->tv_sec - now.tv_sec) * 1000L;
    milliseconds += (deadline->tv_nsec - now.tv_nsec) / 1000000L;
    return milliseconds > 0 ? milliseconds : 0;
}

void shutdown_jobs(ShellState *shell)
{
    for (size_t i = 0; i < shell->job_count; i++) {
        Job *job = &shell->jobs[i];
        (void)kill(-job->pgid, SIGTERM);
        for (size_t j = 0; j < job->process_count; j++)
            if (job->states[j] != 2) (void)kill(job->pids[j], SIGTERM);
        (void)kill(-job->pgid, SIGCONT);
    }

    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) == 0) {
        deadline.tv_sec += 1;
        while (shell->job_count > 0) {
            reap_jobs(shell, 0);
            if (shell->job_count == 0) break;
            long remaining = milliseconds_until(&deadline);
            if (remaining <= 0) break;
            int wait_ms = remaining < 50 ? (int)remaining : 50;
            (void)poll(NULL, 0, wait_ms);
        }
    }

    for (size_t i = 0; i < shell->job_count; i++) {
        Job *job = &shell->jobs[i];
        (void)kill(-job->pgid, SIGKILL);
        for (size_t j = 0; j < job->process_count; j++)
            if (job->states[j] != 2) (void)kill(job->pids[j], SIGKILL);
    }
    for (size_t i = 0; i < shell->job_count; i++) {
        Job *job = &shell->jobs[i];
        for (size_t j = 0; j < job->process_count; j++) {
            pid_t result;
            do {
                result = waitpid(job->pids[j], NULL, 0);
            } while (result < 0 && errno == EINTR);
            if (result < 0 && errno != ECHILD) perror("waitpid during shell shutdown");
        }
    }
    shell->job_count = 0;
}

int find_job(const ShellState *shell, const char *spec)
{
    if (shell->job_count == 0) return -1;
    if (spec == NULL || spec[0] == '\0') {
        size_t newest = 0;
        for (size_t i = 1; i < shell->job_count; i++)
            if (shell->jobs[i].id > shell->jobs[newest].id) newest = i;
        return (int)newest;
    }
    if (spec[0] != '%') return -1;
    char *end = NULL;
    errno = 0;
    unsigned long requested = strtoul(spec + 1, &end, 10);
    if (spec[1] == '\0' || *end || errno == ERANGE || requested == 0) return -1;
    for (size_t i = 0; i < shell->job_count; i++)
        if (shell->jobs[i].id == requested) return (int)i;
    return -1;
}

int wait_for_job(ShellState *shell, size_t index)
{
    if (index >= shell->job_count) return 1;
    Job *job = &shell->jobs[index];
    foreground_process_group = (sig_atomic_t)job->pgid;
    /* The terminal sends keyboard signals to the process group that owns it. */
    if (shell->interactive && tcsetpgrp(STDIN_FILENO, job->pgid) < 0) {
        perror("tcsetpgrp foreground job");
        if (tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0)
            perror("tcsetpgrp shell after failed handoff");
        foreground_process_group = 0;
        return 1;
    }
    while (has_running(job)) {
        int status;
        pid_t pid = waitpid(-job->pgid, &status, WUNTRACED | WCONTINUED);
        if (pid > 0) {
            update_state(shell, pid, status);
            if (WIFSTOPPED(status) && all_stopped_or_done(job)) break;
        } else if (pid < 0 && errno == EINTR) continue;
        else if (pid < 0 && errno == ECHILD) {
            for (size_t i = 0; i < job->process_count; i++) if (job->states[i] != 2) job->states[i] = 2;
            break;
        } else if (pid < 0) { perror("waitpid"); break; }
    }
    int terminal_restored = 1;
    if (shell->interactive && tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0) {
        perror("tcsetpgrp shell");
        terminal_restored = 0;
        shell->should_exit = 1;
        shell->exit_status = 1;
    }
    if (terminal_restored) foreground_process_group = 0;
    if (all_done(job)) {
        int result = job->exit_statuses[job->process_count - 1];
        remove_job(shell, index);
        return result;
    }
    return 128 + SIGTSTP;
}

int resume_job(ShellState *shell, size_t index, int foreground)
{
    if (index >= shell->job_count) return 1;
    Job *job = &shell->jobs[index];
    if (foreground) foreground_process_group = (sig_atomic_t)job->pgid;
    if (foreground && shell->interactive && tcsetpgrp(STDIN_FILENO, job->pgid) < 0) {
        foreground_process_group = 0;
        perror("tcsetpgrp");
        return 1;
    }
    if (kill(-job->pgid, SIGCONT) < 0) {
        perror("kill(SIGCONT)");
        if (foreground && shell->interactive && tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0)
            perror("tcsetpgrp");
        if (foreground) foreground_process_group = 0;
        return 1;
    }
    for (size_t i = 0; i < job->process_count; i++) if (job->states[i] == 1) job->states[i] = 0;
    if (foreground) return wait_for_job(shell, index);
    printf("[%lu] %ld  %s\n", job->id, (long)job->pgid, job->command);
    return 0;
}

void print_jobs(const ShellState *shell)
{
    for (size_t i = 0; i < shell->job_count; i++) {
        int stopped = 1;
        for (size_t j = 0; j < shell->jobs[i].process_count; j++)
            if (shell->jobs[i].states[j] == 0) stopped = 0;
        printf("[%lu] %-8s %ld  %s\n", shell->jobs[i].id, stopped ? "stopped" : "running",
               (long)shell->jobs[i].pgid, shell->jobs[i].command);
    }
}
