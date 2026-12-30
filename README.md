# Unix Shell in C

`unix-shell-in-c` is a modular, educational POSIX command shell written in C. It demonstrates process creation, pipelines, file-descriptor redirection, signals, process groups, and job control. The source targets POSIX interfaces; this project is built and exercised on macOS with Clang. An Ubuntu GitHub Actions workflow is included, but Linux compatibility should be considered pending a successful workflow run.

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
- `kill %JOB` resumes a job containing stopped processes after a successful termination signal, allowing the signal to take effect
- Stable job identifiers for the lifetime of the shell
- Correctly wait for every live process in a stopped pipeline before reporting that job stopped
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
| `Makefile` | Build, debug-build, test, and cleanup targets |
| `tests/test_shell.py` | Temporary-directory functional, history, job-control, and cleanup regression tests |
| `.github/workflows/ci.yml` | Ubuntu build and automated-test workflow |

## Technologies and operating-system interfaces

- **Language and standard:** C with C11 compiler mode
- **Platform interfaces:** POSIX process, descriptor, signal, terminal, file-locking, and directory APIs
- **Build tools:** Clang and Make
- **Important calls:** `fork()`, `execvp()`, `waitpid()`, `pipe()`, `poll()`, `open()`, `dup2()`, `close()`, `setpgid()`, `tcsetpgrp()`, `sigaction()`, `kill()`, `opendir()`, and `readdir()`

### Process and pipeline model

For an external command, the shell calls `fork()`. A child joins its pipeline's process group, configures its standard descriptors, and calls `execvp()`. `execvp()` replaces that process image and searches `PATH`; it does not create another process. The parent records child PIDs and uses `waitpid()` to collect state and avoid zombies.

Each pipeline stage has standard input, output, and error descriptors (0, 1, and 2). `pipe()` creates a read/write pair, and `dup2()` connects a stage's standard output to the next stage's standard input. Unused ends are closed so end-of-file propagates. `open()` plus `dup2()` implements `<`, `>`, and `>>`. If pipeline creation fails partway through, already-started children are terminated and waited for.

### Signals and job control

All processes in a pipeline share a process group. For a foreground job, a launch gate prevents children from proceeding until the parent has assigned the process group and transferred terminal ownership with `tcsetpgrp()`. This prevents a child from reading the terminal or receiving terminal-generated signals before it is the foreground job. Ctrl+C and Ctrl+Z are delivered to the terminal's foreground process group. The shell reclaims terminal ownership after a foreground job exits or stops. A pipeline is marked stopped only once all its non-completed processes have stopped.

The `SIGCHLD` handler only writes a byte to a nonblocking, close-on-exec self-pipe. The interactive input loop waits on terminal input and this pipe with `poll()`; normal control flow drains the pipe, calls `waitpid()`, prints notifications, and redraws the prompt with any partially typed input. This avoids doing job-table operations or formatted I/O in the signal handler.

On exit, tracked background jobs are sent `SIGTERM`. The shell polls/reaps during a one-second grace period, sends `SIGKILL` to remaining tracked processes, and waits for tracked child PIDs.

### macOS compatibility

The project does not use `/proc`, Linux-only headers, or Linux-specific system calls. Child state is collected with `waitpid()` rather than Linux process-filesystem facilities. macOS and Linux terminal behavior can differ. The source has been built and tested on macOS; Linux execution is not claimed until the Ubuntu workflow completes successfully.

History is saved to `~/.my_shell_history`; the implementation creates/protects the file with owner-only permissions (`0600`).

## Requirements

On macOS, install the Xcode Command Line Tools:

```sh
xcode-select --install
```

The build requires Clang or GCC and Make. The Makefile defaults to `clang`; select GCC with `make CC=gcc` when available. Running tests also requires Python 3.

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

Build a debug configuration with symbols and no optimization:

```sh
make debug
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

Job references use `%1`, `%2`, and so on. Job identifiers are assigned monotonically and do not change when another job completes or is removed. `fg` and `bg` without an argument select the newest tracked job. `kill` defaults to `SIGTERM`; examples include `kill -KILL %1` and `kill -s INT 12345`.

## Testing and verification

Run the automated suite from the repository root:

```sh
make clean
make test
```

The test runner uses temporary home directories, so it does not read or modify the invoking user's `~/.my_shell_history`. It exercises commands, quoting, expansion, pipelines, redirections, parser errors, job tracking, persistent/concurrent history, and tracked-child cleanup. PTY regressions stop a background child, verify `jobs` reports it stopped, run `kill %JOB`, and check the job is reaped while the shell remains responsive. A mixed-state pipeline regression checks a job with one stopped member and one running member. PTY-based tests require a Unix-like environment with pseudo-terminal support.

The GitHub Actions workflow builds with Clang and runs `make test` on Ubuntu 24.04 for pushes and pull requests. The workflow file is configured in this repository; a local macOS run does not verify its Linux result.

### Current local verification

- `make clean && make test`: **passed on macOS with Apple Clang 17**; all 22 automated tests passed.
- The two stopped-job PTY regressions passed 10 consecutive repetitions.
- A UBSan build using `-fsanitize=undefined -fno-sanitize-recover=all` passed all 22 tests.
- The default build uses `-Wall -Wextra -Wpedantic -std=c11`.
- LeakSanitizer was unavailable in this macOS environment; no leak-sanitizer result is claimed.

## Known limitations

- This is not a full Bash/Zsh implementation: no globbing, command substitution, `&&`/`||`, shell functions, scripting grammar, or here-documents.
- Expansion does not implement full POSIX field splitting or all shell quote rules.
- Interactive input supports basic character echo, backspace, Ctrl+U line clear, and Ctrl+D EOF; it does not include arrow-key editing or interactive history navigation.
- The `ls` built-in accepts one directory and optional `-a`, and shadows the external `ls`.
- Job identifiers are stable only for one shell session; this is not a full POSIX shell job-control implementation.
- Limits are 64 tracked jobs and 32 processes per pipeline.
- Concurrent history appends use advisory file locking. Processes that ignore advisory locks or write the history file directly can still interfere with its contents.
- Terminal modes changed by full-screen programs are not saved and restored like they are in a production shell.
