#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int child_pipe[2] = { -1, -1 };
volatile sig_atomic_t foreground_process_group = 0;
volatile sig_atomic_t pending_foreground_signals = 0;

static void child_signal_handler(int signal_number)
{
    (void)signal_number;
    int saved_errno = errno;
    unsigned char event = 1;
    if (child_pipe[1] >= 0)
        (void)write(child_pipe[1], &event, sizeof(event));
    errno = saved_errno;
}

static void terminal_signal_handler(int signal_number)
{
    int saved_errno = errno;
    sig_atomic_t bit = signal_number == SIGINT ? SHELL_PENDING_SIGINT : SHELL_PENDING_SIGTSTP;
    pid_t pgid = (pid_t)foreground_process_group;
    if (pgid <= 0 || kill(-pgid, signal_number) < 0)
        pending_foreground_signals |= bit;
    errno = saved_errno;
}


static int set_action(int signal_number, void (*handler)(int), int flags)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = handler;
    action.sa_flags = flags;
    sigemptyset(&action.sa_mask);
    return sigaction(signal_number, &action, NULL);
}

int initialize_shell(ShellState *shell)
{
    if (pipe(child_pipe) < 0) {
        perror("pipe for child notifications");
        return -1;
    }
    for (size_t i = 0; i < 2; i++) {
        int flags = fcntl(child_pipe[i], F_GETFL);
        int descriptor_flags = fcntl(child_pipe[i], F_GETFD);
        if (flags < 0 || descriptor_flags < 0 ||
            fcntl(child_pipe[i], F_SETFL, flags | O_NONBLOCK) < 0 ||
            fcntl(child_pipe[i], F_SETFD, descriptor_flags | FD_CLOEXEC) < 0) {
            perror("fcntl child notification pipe");
            close(child_pipe[0]);
            close(child_pipe[1]);
            child_pipe[0] = child_pipe[1] = -1;
            return -1;
        }
    }
    if (shell->interactive) {
        while (tcgetpgrp(STDIN_FILENO) != (shell->shell_pgid = getpgrp()))
            kill(-shell->shell_pgid, SIGTTIN);
        shell->shell_pgid = getpid();
        if (setpgid(shell->shell_pgid, shell->shell_pgid) < 0 && errno != EACCES && errno != EPERM)
            perror("setpgid");
        if (tcsetpgrp(STDIN_FILENO, shell->shell_pgid) < 0) perror("tcsetpgrp");
        if (set_action(SIGINT, terminal_signal_handler, 0) < 0 ||
            set_action(SIGTSTP, terminal_signal_handler, 0) < 0) {
            perror("sigaction terminal signals");
            close_child_events();
            return -1;
        }
        set_action(SIGTTIN, SIG_IGN, 0);
        set_action(SIGTTOU, SIG_IGN, 0);
    } else {
        shell->shell_pgid = getpgrp();
        set_action(SIGINT, SIG_IGN, 0);
        set_action(SIGTSTP, SIG_IGN, 0);
    }
    if (set_action(SIGCHLD, child_signal_handler, SA_RESTART) < 0) {
        perror("sigaction SIGCHLD");
        close_child_events();
        return -1;
    }
    return 0;
}

int child_event_fd(void)
{
    return child_pipe[0];
}

void drain_child_events(void)
{
    unsigned char events[128];
    while (read(child_pipe[0], events, sizeof(events)) > 0) {}
}

void close_child_events(void)
{
    if (child_pipe[0] >= 0) close(child_pipe[0]);
    if (child_pipe[1] >= 0) close(child_pipe[1]);
    child_pipe[0] = child_pipe[1] = -1;
}
