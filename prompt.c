#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static struct termios original_terminal;
static int terminal_saved;

static int write_all(const char *text, size_t length)
{
    size_t written = 0;
    while (written < length) {
        ssize_t amount = write(STDOUT_FILENO, text + written, length - written);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return -1;
        written += (size_t)amount;
    }
    return 0;
}

void print_prompt(void)
{
    char cwd[MAX_LINE_LENGTH];
    if (getcwd(cwd, sizeof(cwd)) != NULL)
        printf("my-shell:%s$ ", cwd);
    else
        printf("my-shell$ ");
    fflush(stdout);
}

int initialize_prompt(void)
{
    if (tcgetattr(STDIN_FILENO, &original_terminal) < 0) {
        perror("tcgetattr");
        return -1;
    }
    terminal_saved = 1;
    return 0;
}

void restore_prompt_terminal(void)
{
    if (terminal_saved && tcsetattr(STDIN_FILENO, TCSADRAIN, &original_terminal) < 0)
        perror("tcsetattr");
}

static void clear_input_line(void)
{
    static const char clear_line[] = "\r\033[2K\r\n";
    (void)write_all(clear_line, sizeof(clear_line) - 1);
    fflush(stdout);
}

int read_interactive_line(ShellState *shell, char *line, size_t capacity)
{
    struct termios input_mode = original_terminal;
    input_mode.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    input_mode.c_cc[VMIN] = 1;
    input_mode.c_cc[VTIME] = 0;
    if (!terminal_saved || tcsetattr(STDIN_FILENO, TCSANOW, &input_mode) < 0) {
        perror("tcsetattr");
        return -1;
    }

    size_t length = 0;
    int overflow = 0;
    int result = -1;
    line[0] = '\0';
    for (;;) {
        struct pollfd descriptors[2] = {
            { .fd = STDIN_FILENO, .events = POLLIN },
            { .fd = child_event_fd(), .events = POLLIN }
        };
        int ready = poll(descriptors, 2, -1);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) { perror("poll"); break; }

        if (descriptors[1].revents & (POLLIN | POLLERR | POLLHUP)) {
            drain_child_events();
            clear_input_line();
            reap_jobs(shell, 1);
            fflush(stdout);
            print_prompt();
            (void)write_all(line, length);
        }

        if (descriptors[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            unsigned char character;
            ssize_t amount = read(STDIN_FILENO, &character, 1);
            if (amount < 0 && errno == EINTR) continue;
            if (amount < 0) { perror("read"); break; }
            if (amount == 0) { result = 0; break; }

            if (character == '\r' || character == '\n') {
                static const char newline[] = "\r\n";
                (void)write_all(newline, sizeof(newline) - 1);
                if (overflow) {
                    fprintf(stderr, "my-shell: input line exceeds %d bytes\n", MAX_LINE_LENGTH);
                    result = -2;
                } else {
                    line[length] = '\0';
                    result = 1;
                }
                break;
            }
            if (character == 3 || character == 26) {
                static const char canceled[] = "^C\r\n";
                static const char suspended[] = "^Z\r\n";
                const char *message = character == 3 ? canceled : suspended;
                size_t message_length = character == 3 ? sizeof(canceled) - 1 : sizeof(suspended) - 1;
                (void)write_all(message, message_length);
                length = 0;
                overflow = 0;
                line[0] = '\0';
                print_prompt();
                continue;
            }
            if (character == 4) {
                if (length == 0) { result = 0; break; }
                character = 127;
            }
            if (character == 127 || character == 8) {
                if (!overflow && length > 0) {
                    length--;
                    line[length] = '\0';
                    static const char erase[] = "\b \b";
                    (void)write_all(erase, sizeof(erase) - 1);
                }
                continue;
            }
            if (character == 21) {
                while (length > 0) {
                    length--;
                    static const char erase[] = "\b \b";
                    (void)write_all(erase, sizeof(erase) - 1);
                }
                overflow = 0;
                line[0] = '\0';
                continue;
            }
            if (character < 32) continue;
            if (length + 1 >= capacity) {
                overflow = 1;
                (void)write_all("\a", 1);
                continue;
            }
            if (!overflow) {
                line[length++] = (char)character;
                line[length] = '\0';
                (void)write_all((const char *)&character, 1);
            }
        }
    }
    restore_prompt_terminal();
    return result;
}
