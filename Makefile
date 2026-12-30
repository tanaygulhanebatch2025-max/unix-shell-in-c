CC = clang
PYTHON ?= python3
CFLAGS = -Wall -Wextra -Wpedantic -std=c11 -O2
TARGET = my-shell
SOURCES = shell.c prompt.c tokenize.c parse.c execute_command.c builtin.c \
	history.c pipe_redirection.c signal_handlers.c process_management.c
OBJECTS = $(SOURCES:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(CFLAGS) $(OBJECTS) -o $(TARGET)

%.o: %.c headers.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJECTS)

test: $(TARGET)
	$(PYTHON) tests/test_shell.py ./$(TARGET)

debug:
	$(MAKE) clean
	$(MAKE) CFLAGS="-Wall -Wextra -Wpedantic -std=c11 -O0 -g3" $(TARGET)

.PHONY: all clean test debug
