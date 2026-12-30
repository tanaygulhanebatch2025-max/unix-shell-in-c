#define _POSIX_C_SOURCE 200809L
#include "headers.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int history_init(History *history)
{
    memset(history, 0, sizeof(*history));
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') return 0;
    size_t length = strlen(home) + sizeof("/.my_shell_history");
    history->path = malloc(length);
    if (history->path == NULL) return -1;
    snprintf(history->path, length, "%s/.my_shell_history", home);
    FILE *file = fopen(history->path, "r");
    if (file == NULL) return 0;
    char *line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, file) >= 0) {
        line[strcspn(line, "\n")] = '\0';
        if (history->count == MAX_HISTORY_ENTRIES) {
            free(history->entries[0]);
            memmove(history->entries, history->entries + 1,
                    (MAX_HISTORY_ENTRIES - 1) * sizeof(history->entries[0]));
            history->count--;
        }
        history->entries[history->count] = strdup(line);
        if (history->entries[history->count] == NULL) break;
        history->count++;
    }
    free(line);
    fclose(file);
    return 0;
}


void history_add(History *history, const char *line)
{
    if (history->count == MAX_HISTORY_ENTRIES) {
        free(history->entries[0]);
        memmove(history->entries, history->entries + 1,
                (MAX_HISTORY_ENTRIES - 1) * sizeof(history->entries[0]));
        history->count--;
    }
    char *copy = strdup(line);
    if (copy == NULL) return;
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
        size_t length = strlen(line);
        size_t written = 0;
        while (written < length) {
            ssize_t amount = write(fd, line + written, length - written);
            if (amount < 0 && errno == EINTR) continue;
            if (amount <= 0) { perror("history: write"); break; }
            written += (size_t)amount;
        }
        if (written == length && write(fd, "\n", 1) != 1) perror("history: write");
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
