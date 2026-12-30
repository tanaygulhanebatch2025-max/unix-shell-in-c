# Unix Shell in C

`unix-shell-in-c` is a modular, educational POSIX command shell written in C. It demonstrates process creation, pipelines, file-descriptor redirection, signals, process groups, and basic job control. The implementation uses portable POSIX interfaces and is designed to build with Clang on macOS, including Apple Silicon.

> This is an operating-systems learning project, not a drop-in replacement for Bash, Zsh, or another production shell.

## Features

- Interactive prompt and noninteractive input from pipes or scripts
- External command execution with `fork()`, `execvp()`, and `waitpid()`
- Built-ins: `cd`, `pwd`, `echo`, `ls`, `history`, `exit`, `setenv`, `unsetenv`, `jobs`, `fg`, `bg`, and `kill`
- Sequential command chaining with `;`
- Single- and double-quoted arguments, backslash escapes, and environment expansion (`$NAME`, `${NAME}`, and `$?`)
- Pipelines with multiple stages
- Input redirection (`<`), output redirection (`>`), and append redirection (`>>`)
- Background jobs (`&`) with process-group based job control
- Ctrl+C and Ctrl+Z handling for foreground jobs
- Completion notifications while waiting for interactive input, with partial-line redraw
- Persistent command history in `~/.my_shell_history`
- Graceful tracked-job cleanup on shell exit: `SIGTERM`, a one-second grace period, then `SIGKILL` and child reaping

The `ls` built-in supports one directory and the optional `-a` flag. It takes precedence over an external `ls` command.

## Architecture

```mermaid
flowchart TD
    User[User / terminal] --> Prompt[prompt.c<br/>prompt and interactive input]
    Prompt --> Shell[shell.c<br/>input and execution loop]
    Shell --> Tokenizer[tokenize.c<br/>quotes, escapes, expansion]
    Tokenizer --> Parser[parse.c<br/>commands, pipelines, redirection]
    Parser --> Executor[execute_command.c<br/>fork, exec, pipes, process groups]
    Executor --> Builtins[builtin.c<br/>built-in commands]
    Executor --> Redirection[pipe_redirection.c<br/>open and dup2]
    Executor --> Jobs[process_management.c<br/>jobs, waits, fg/bg, shutdown]
    Jobs --> Executor
    Signals[signal_handlers.c<br/>signals and self-pipe] --> Prompt
    Signals --> Jobs
    History[history.c<br/>persistent history] <--> Shell
    Header[headers.h<br/>shared types and interfaces] -. declarations .-> Shell
    Header -. declarations .-> Prompt
    Header -. declarations .-> Tokenizer
    Header -. declarations .-> Parser
    Header -. declarations .-> Executor
    Header -. declarations .-> Builtins
    Header -. declarations .-> Redirection
    Header -. declarations .-> Jobs
    Header -. declarations .-> Signals
    Header -. declarations .-> History
```

### Source files

| File | Responsibility |
| --- | --- |
| `shell.c` | Main input, tokenize/parse/execute loop and orderly shutdown |
| `prompt.c` | Prompt rendering and interactive character input; notification redraw |
| `tokenize.c` | Tokenization, quotes, escapes, and variable expansion |
| `parse.c` | Build command pipelines and attach redirection paths |
| `execute_command.c` | Built-in dispatch, process creation, pipelines, and foreground launch gate |
| `builtin.c` | Shell built-ins |
| `history.c` | In-memory and persistent history |
| `pipe_redirection.c` | Open redirection files and connect descriptors |
| `signal_handlers.c` | Signal setup, foreground-signal forwarding, and child-event self-pipe |
| `process_management.c` | Job table, child reaping, foreground/background control, and exit cleanup |
| `headers.h` | Shared structures, limits, and module interfaces |
| `Makefile` | Clang build and cleanup targets |

## Technologies and operating-system interfaces

- **Language and standard:** C with C11 compiler mode
- **Platform interfaces:** POSIX process, descriptor, signal, terminal, and directory APIs
- **Build tools:** Clang and Make
- **Important calls:** `fork()`, `execvp()`, `waitpid()`, `pipe()`, `poll()`, `open()`, `dup2()`, `close()`, `setpgid()`, `tcsetpgrp()`, `sigaction()`, `kill()`, `opendir()`, and `readdir()`

### Process and pipeline model

For an external command, the shell calls `fork()`. A child joins its pipeline's process group, configures its standard descriptors, and calls `execvp()`. `execvp()` replaces that process image and searches `PATH`; it does not create another process. The parent records child PIDs and uses `waitpid()` to collect state and avoid zombies.

Each pipeline stage has standard input, output, and error descriptors (0, 1, and 2). `pipe()` creates a read/write pair, and `dup2()` connects a stage's standard output to the next stage's standard input. Unused ends are closed so end-of-file propagates. `open()` plus `dup2()` implements `<`, `>`, and `>>`.

### Signals and job control

All processes in a pipeline share a process group. For a foreground job, a launch gate prevents children from proceeding until the parent transfers terminal ownership with `tcsetpgrp()`. Ctrl+C and Ctrl+Z are delivered to the terminal's foreground process group. The shell reclaims terminal ownership after a foreground job exits or stops.

The `SIGCHLD` handler only writes a byte to a nonblocking, close-on-exec self-pipe. The interactive loop waits on input and this pipe with `poll()`; normal control flow drains the pipe, calls `waitpid()`, prints notifications, and redraws the prompt with any partially typed input. This avoids doing job-table operations or formatted I/O in the signal handler.

On exit, tracked background jobs are sent `SIGTERM`. The shell polls/reaps during a one-second grace period, sends `SIGKILL` to remaining tracked processes, and waits for tracked child PIDs.

### macOS compatibility

The project does not use `/proc`, Linux-only headers, or Linux-specific system calls. Child state is collected with `waitpid()` rather than Linux process-filesystem facilities. macOS and Linux terminal and POSIX behavior can still differ; this project is developed for macOS and Linux execution has not been independently verified in this release-preparation pass.

History is saved to `~/.my_shell_history`; the implementation creates/protects the file with owner-only permissions (`0600`).

## Requirements

On macOS, install the Xcode Command Line Tools:

```sh
xcode-select --install
```

The build requires `clang` and `make`. The Makefile defaults to `clang`; another compatible compiler can be selected with `make CC=gcc`.

## Build and run

From the project directory:

```sh
make clean
make
./my-shell
```

To run noninteractively:

```sh
printf 'echo hello\nexit\n' | ./my-shell
```

Remove the executable and object files with:

```sh
make clean
```

## Usage examples

```text
my-shell:/path/to/project$ pwd
/path/to/project
my-shell:/path/to/project$ echo "hello $USER"
hello your-user
my-shell:/path/to/project$ printf 'pear\napple\n' | sort | head -n 1
apple
my-shell:/path/to/project$ echo first > fruit.txt; echo second >> fruit.txt; cat < fruit.txt
first
second
my-shell:/path/to/project$ setenv COLOR green; echo $COLOR
green
my-shell:/path/to/project$ sleep 30 &
[1] 12345
my-shell:/path/to/project$ jobs
[1] running  12345  sleep 30
my-shell:/path/to/project$ kill %1
```

Job references use `%1`, `%2`, and so on based on the current displayed job list. `fg` and `bg` without an argument select the most recent tracked job. `kill` defaults to `SIGTERM`; examples include `kill -KILL %1` and `kill -s INT 12345`.

## Testing and verification

Build with warnings enabled and run a basic smoke test:

```sh
make clean && make
printf 'echo one; echo two\nprintf "pear\\napple\\n" | sort\nfalse\necho status=$?\nexit\n' | ./my-shell
```

Interactive job control requires a terminal. Try `sleep 30`, press Ctrl+Z, run `jobs`, then `bg`, `fg`, and Ctrl+C. To test asynchronous notifications, run `sleep 2 &`, start typing another command without pressing Enter, and wait for the completion notification and prompt redraw. To test exit cleanup, run `sleep 30 &` and then `exit`. A process that ignores `SIGTERM` can be used to exercise the escalation path. Test redirections from a writable temporary directory.

### Verification in this release-preparation pass

- `make clean && make`: **passed** with Clang, `-Wall -Wextra -Wpedantic`, and C11 mode.
- Scripted checks: **passed** for `cd`/`pwd`, `echo`/`ls`, external execution, variable expansion and quote behavior, a three-stage pipeline, `<`/`>`/`>>`, `$?`, invalid-command diagnostics, background launch, history output, persistent history file, and clean shell exit.
- Interactive PTY signal/job-control and notification checks were exercised during the preceding engineering review; they were **not rerun in this release-preparation pass**.
- LeakSanitizer was previously unavailable in this macOS environment; no leak-sanitizer result is claimed here.

## Known limitations

- This is not a full Bash/Zsh implementation: no globbing, command substitution, `&&`/`||`, shell functions, scripting grammar, or here-documents.
- Expansion does not implement full POSIX field splitting or all shell quote rules.
- Interactive input supports basic character echo, backspace, Ctrl+U line clear, and Ctrl+D EOF; it does not include arrow-key editing or interactive history navigation.
- The `ls` built-in accepts one directory and optional `-a`, and shadows the external `ls`.
- Job identifiers are compact displayed-list positions rather than persistent POSIX shell job numbers.
- Limits are 64 tracked jobs and 32 processes per pipeline.
- Concurrent shells may append history lines at the same time; there is no history locking.
- Terminal modes changed by full-screen programs are not saved and restored like they are in a production shell.

## GitHub repository settings

- **Repository name:** `unix-shell-in-c`
- **Visibility:** Public
- **Description:** `Modular Unix shell implementation in C featuring process management, pipelines, I/O redirection, signal handling and persistent command history.`
- **Suggested topics:** `c`, `unix`, `shell`, `operating-systems`, `systems-programming`, `process-management`, `posix`, `command-line`

### Publish

This project is published at [github.com/tanaygulhanebatch2025-max/unix-shell-in-c](https://github.com/tanaygulhanebatch2025-max/unix-shell-in-c). From the project directory, connect the local repository and push the `main` branch:

```sh
git remote add origin https://github.com/tanaygulhanebatch2025-max/unix-shell-in-c.git
git branch -M main
git push -u origin main
```

If the `origin` remote already exists, update it instead of adding a duplicate:

```sh
git remote set-url origin https://github.com/tanaygulhanebatch2025-max/unix-shell-in-c.git
git branch -M main
git push -u origin main
```

GitHub will prompt for authentication if required. The description and topics above are the repository's intended settings. `.gitignore` excludes build outputs, local history, and common macOS metadata.
