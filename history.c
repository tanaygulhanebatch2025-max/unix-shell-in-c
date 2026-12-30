#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int lock_history(int fd, short type)
{
    struct flock lock = {
        .l_type = type,
        .l_whence = SEEK_SET,
        .l_start = 0,
        .l_len = 0
    };
    while (fcntl(fd, F_SETLKW, &lock) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return 0;
}

static int write_all(int fd, const char *buffer, size_t length)
{
    size_t written = 0;
    while (written < length) {
        ssize_t amount = write(fd, buffer + written, length - written);
        if (amount < 0 && errno == EINTR) continue;
        if (amount < 0) return -1;
        if (amount == 0) {
            errno = EIO;
            return -1;
        }
        written += (size_t)amount;
    }
    return 0;
}

int history_init(History *history)
{
    memset(history, 0, sizeof(*history));
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') return 0;
    size_t length = strlen(home) + sizeof("/.my_shell_history");
    history->path = malloc(length);
    if (history->path == NULL) return -1;
    snprintf(history->path, length, "%s/.my_shell_history", home);
    int fd = open(history->path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) return 0;
        perror("history: open");
        return -1;
    }
    if (lock_history(fd, F_RDLCK) < 0) {
        perror("history: lock");
        close(fd);
        return -1;
    }
    FILE *file = fdopen(fd, "r");
    if (file == NULL) {
        perror("history: fdopen");
        close(fd);
        return -1;
    }
    char *line = NULL;
    size_t capacity = 0;
    int result = 0;
    while (getline(&line, &capacity, file) >= 0) {
        line[strcspn(line, "\n")] = '\0';
        char *copy = strdup(line);
        if (copy == NULL) {
            perror("history: strdup");
            result = -1;
            break;
        }
        if (history->count == MAX_HISTORY_ENTRIES) {
            free(history->entries[0]);
            memmove(history->entries, history->entries + 1,
                    (MAX_HISTORY_ENTRIES - 1) * sizeof(history->entries[0]));
            history->count--;
        }
        history->entries[history->count++] = copy;
    }
    if (ferror(file)) {
        perror("history: read");
        result = -1;
    }
    free(line);
    if (fclose(file) < 0) {
        perror("history: close");
        result = -1;
    }
    return result;
}


void history_add(History *history, const char *line)
{
    char *copy = strdup(line);
    if (copy == NULL) {
        perror("history: strdup");
        return;
    }
    if (history->count == MAX_HISTORY_ENTRIES) {
        free(history->entries[0]);
        memmove(history->entries, history->entries + 1,
                (MAX_HISTORY_ENTRIES - 1) * sizeof(history->entries[0]));
        history->count--;
    }
    history->entries[history->count++] = copy;
    if (history->path != NULL) {
        int fd = open(history->path, O_WRONLY | O_CREAT | O_APPEND, S_IRUSR | S_IWUSR);
        if (fd < 0) {
            perror("history");
            return;
        }
        if (fchmod(fd, S_IRUSR | S_IWUSR) < 0) {
            perror("history: protect history file");
            close(fd);
            return;
        }
        if (lock_history(fd, F_WRLCK) < 0) {
            perror("history: lock");
            close(fd);
            return;
        }
        off_t original_end = lseek(fd, 0, SEEK_END);
        if (original_end < 0) {
            perror("history: seek");
            close(fd);
            return;
        }
        if (write_all(fd, line, strlen(line)) < 0 || write_all(fd, "\n", 1) < 0) {
            perror("history: write");
            if (ftruncate(fd, original_end) < 0)
                perror("history: remove incomplete entry");
        }
        if (close(fd) < 0) perror("history: close");
    }
}

void history_print(const History *history)
{
    for (size_t i = 0; i < history->count; i++)
        printf("%zu  %s\n", i + 1, history->entries[i]);
}

void history_destroy(History *history)
{
    for (size_t i = 0; i < history->count; i++) free(history->entries[i]);
    free(history->path);
    memset(history, 0, sizeof(*history));
}
