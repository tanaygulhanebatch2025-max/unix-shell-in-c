#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int apply_redirections(const Command *command)
{
    if (command->input_path != NULL) {
        int fd = open(command->input_path, O_RDONLY);
        if (fd < 0) { fprintf(stderr, "%s: %s\n", command->input_path, strerror(errno)); return -1; }
        /* dup2 makes the opened file become this process's standard input. */
        if (dup2(fd, STDIN_FILENO) < 0) { perror("dup2"); close(fd); return -1; }
        close(fd);
    }
    if (command->output_path != NULL) {
        int flags = O_WRONLY | O_CREAT | (command->append_output ? O_APPEND : O_TRUNC);
        int fd = open(command->output_path, flags, 0666);
        if (fd < 0) { fprintf(stderr, "%s: %s\n", command->output_path, strerror(errno)); return -1; }
        /* The same descriptor replacement routes standard output to the file. */
        if (dup2(fd, STDOUT_FILENO) < 0) { perror("dup2"); close(fd); return -1; }
        close(fd);
    }
    return 0;
}
