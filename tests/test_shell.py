#!/usr/bin/env python3
import errno
import os
import pty
import re
import resource
import select
import signal
import subprocess
import sys
import tempfile
import time


SHELL = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./my-shell")
TESTS = []
PTY_BUFFERS = {}
PTY_COMMAND_SEQUENCE = 0


def test(name):
    def decorate(function):
        TESTS.append((name, function))
        return function
    return decorate


def run_shell(commands, home, cwd=None, extra_env=None):
    environment = os.environ.copy()
    environment["HOME"] = home
    if extra_env:
        environment.update(extra_env)
    return subprocess.run(
        [SHELL],
        input=commands,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=cwd or home,
        env=environment,
        timeout=15,
    )


def run_asserted(commands, home, expected_status=0, cwd=None, extra_env=None):
    result = run_shell(commands, home, cwd, extra_env)
    if result.returncode != expected_status:
        raise AssertionError(
            "unexpected exit status {}\nstdout:\n{}\nstderr:\n{}".format(
                result.returncode, result.stdout, result.stderr
            )
        )
    return result


def read_until(fd, marker, timeout=8):
    data = PTY_BUFFERS.setdefault(fd, bytearray())
    deadline = time.monotonic() + timeout
    while marker not in data:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise AssertionError(
                "timed out waiting for {!r}; received {!r}".format(marker, bytes(data))
            )
        readable, _, _ = select.select([fd], [], [], remaining)
        if not readable:
            continue
        try:
            chunk = os.read(fd, 4096)
        except OSError as error:
            if error.errno == errno.EIO:
                break
            raise
        if not chunk:
            break
        data.extend(chunk)
    if marker not in data:
        raise AssertionError(
            "shell closed before {!r}; received {!r}".format(marker, bytes(data))
        )
    end = data.index(marker) + len(marker)
    result = bytes(data[:end])
    del data[:end]
    return result


def start_pty_shell(home):
    pid, master = pty.fork()
    if pid == 0:
        environment = os.environ.copy()
        environment["HOME"] = home
        os.execve(SHELL, [SHELL], environment)
    read_until(master, b"$ ")
    return pid, master


def send_line(master, command):
    global PTY_COMMAND_SEQUENCE
    PTY_COMMAND_SEQUENCE += 1
    marker = "__PTY_SYNC_{}__".format(PTY_COMMAND_SEQUENCE).encode("ascii")
    os.write(master, command.encode("utf-8") + b"\n" + b"echo " + marker + b"\n")
    output = read_until(master, marker)
    return output + read_until(master, b"$ ")


def send_kill_and_wait_for_job(master, job_id):
    done_marker = "[{}] done".format(job_id).encode("ascii")
    os.write(master, "kill %{}\n".format(job_id).encode("ascii"))
    output = read_until(master, b"$ ")
    if done_marker not in output:
        output += read_until(master, done_marker)
        output += read_until(master, b"$ ")
    return output


def finish_pty_shell(pid, master, command="exit 0"):
    os.write(master, b"\x15" + command.encode("ascii") + b"\n")
    deadline = time.monotonic() + 8
    status = None
    while time.monotonic() < deadline:
        waited, result = os.waitpid(pid, os.WNOHANG)
        if waited == pid:
            status = result
            break
        readable, _, _ = select.select([master], [], [], 0.1)
        if readable:
            try:
                os.read(master, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    if status is None:
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
        _, status = os.waitpid(pid, 0)
        os.close(master)
        PTY_BUFFERS.pop(master, None)
        raise AssertionError("interactive shell timed out during exit")
    os.close(master)
    PTY_BUFFERS.pop(master, None)
    if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0:
        raise AssertionError("interactive shell did not exit successfully: {!r}".format(status))


def force_stop_pty_shell(pid, master):
    try:
        waited, _ = os.waitpid(pid, os.WNOHANG)
    except ChildProcessError:
        waited = pid
    if waited == 0:
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
        os.waitpid(pid, 0)
    try:
        os.close(master)
    except OSError:
        pass
    PTY_BUFFERS.pop(master, None)


@test("external command execution")
def external_command():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted("/bin/echo external-ok\nexit 0\n", home)
        assert "external-ok" in result.stdout


@test("built-in commands")
def builtins():
    with tempfile.TemporaryDirectory() as home:
        os.mkdir(os.path.join(home, "subdir"))
        result = run_asserted(
            "pwd\ncd subdir\npwd\ncd\npwd\necho builtin-ok\nls\n"
            "setenv SHELL_TEST yes\necho $SHELL_TEST\nunsetenv SHELL_TEST\n"
            "echo $SHELL_TEST\nexit 0\n",
            home,
        )
        assert home in result.stdout
        assert os.path.join(home, "subdir") in result.stdout
        assert "builtin-ok" in result.stdout and "subdir" in result.stdout
        assert "yes" in result.stdout


@test("three-stage pipeline")
def three_stage_pipeline():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted("printf 'pear\\napple\\n' | sort | head -n 1\nexit 0\n", home)
        assert "apple" in result.stdout
        assert "pear" not in result.stdout


@test("input redirection")
def input_redirection():
    with tempfile.TemporaryDirectory() as home:
        with open(os.path.join(home, "input.txt"), "w", encoding="utf-8") as stream:
            stream.write("input-data\n")
        result = run_asserted("cat < input.txt\nexit 0\n", home)
        assert "input-data" in result.stdout


@test("output redirection")
def output_redirection():
    with tempfile.TemporaryDirectory() as home:
        run_asserted("echo output-data > output.txt\nexit 0\n", home)
        with open(os.path.join(home, "output.txt"), encoding="utf-8") as stream:
            assert stream.read() == "output-data\n"


@test("append redirection")
def append_redirection():
    with tempfile.TemporaryDirectory() as home:
        run_asserted(
            "echo first > output.txt\necho second >> output.txt\nexit 0\n", home
        )
        with open(os.path.join(home, "output.txt"), encoding="utf-8") as stream:
            assert stream.read() == "first\nsecond\n"


@test("environment-variable expansion")
def environment_expansion():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted(
            "setenv TEST_EXPANSION local; echo $TEST_EXPANSION; "
            "echo ${EXTERNAL_EXPANSION}; exit 0\n",
            home,
            extra_env={"EXTERNAL_EXPANSION": "inherited"},
        )
        assert "local" in result.stdout and "inherited" in result.stdout


@test("quoted arguments and escaped characters")
def quoting_and_escapes():
    with tempfile.TemporaryDirectory() as home:
        command = r"""echo 'two words' "double words" escaped\ value \$HOME '>' '|'"""
        result = run_asserted(command + "\nexit 0\n", home)
        assert "two words double words escaped value $HOME > |" in result.stdout


@test("$? exit-status expansion")
def exit_status_expansion():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted("false\necho status=$?\nexit 0\n", home)
        assert "status=1" in result.stdout


@test("invalid command handling")
def invalid_command():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted("not-a-real-shell-command\necho recovered\nexit 0\n", home)
        assert "not-a-real-shell-command" in result.stderr
        assert "recovered" in result.stdout


@test("malformed quotes and redirections")
def malformed_syntax():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted(
            "echo blocked;; echo should-not-run\n"
            "echo blocked && echo should-not-run\n"
            "echo 'unclosed\n"
            "echo >\n"
            "echo recovered\n"
            "exit 0\n",
            home,
        )
        assert "unexpected command separator" in result.stderr
        assert "&& is not supported" in result.stderr
        assert "unclosed quote" in result.stderr
        assert "redirection requires a filename" in result.stderr
        assert "should-not-run" not in result.stdout
        assert "recovered" in result.stdout


@test("sequential semicolon commands")
def sequential_commands():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted(
            "setenv SEQUENCE first; echo $SEQUENCE; setenv SEQUENCE second; "
            "echo $SEQUENCE\nexit 0\n",
            home,
        )
        assert re.search(r"(?m)^first$", result.stdout)
        assert re.search(r"(?m)^second$", result.stdout)


@test("background execution and stable job tracking")
def background_jobs():
    with tempfile.TemporaryDirectory() as home:
        pid, master = start_pty_shell(home)
        try:
            first = send_line(master, "sleep 30 &")
            second = send_line(master, "sleep 30 &")
            assert re.search(rb"\[1\]\s+\d+", first)
            assert re.search(rb"\[2\]\s+\d+", second)
            completed = send_line(master, "kill -KILL %1")
            if b"[1] done" not in completed:
                read_until(master, b"[1] done")
                read_until(master, b"$ ")
            listed = send_line(master, "jobs")
            assert re.search(rb"\[2\]\s+running", listed), repr(listed)
            assert not re.search(rb"\[1\]\s+", listed), repr(listed)
        finally:
            try:
                finish_pty_shell(pid, master, "exit 0")
            except Exception:
                try:
                    os.kill(pid, signal.SIGKILL)
                except OSError:
                    pass
                raise


@test("kill resumes and terminates a stopped job")
def kill_stopped_job():
    with tempfile.TemporaryDirectory() as home:
        pid, master = start_pty_shell(home)
        job_id = None
        process_group = None
        try:
            launched = send_line(master, "/bin/sh -c 'kill -STOP $$; exec sleep 30' &")
            match = re.search(rb"\[(\d+)\]\s+(\d+)", launched)
            assert match, repr(launched)
            job_id = match.group(1).decode("ascii")
            process_group = int(match.group(2))

            deadline = time.monotonic() + 5
            stopped = False
            while time.monotonic() < deadline:
                listing = send_line(master, "jobs")
                if re.search(rb"\[" + job_id.encode("ascii") + rb"\]\s+stopped\b", listing):
                    stopped = True
                    break
                time.sleep(0.02)
            assert stopped, "job did not reach stopped state before timeout"

            kill_output = send_kill_and_wait_for_job(master, job_id)
            assert b"kill:" not in kill_output, repr(kill_output)
            status = send_line(master, "echo kill-status=$?")
            assert b"kill-status=0" in status, repr(status)

            deadline = time.monotonic() + 5
            removed = False
            while time.monotonic() < deadline:
                listing = send_line(master, "jobs")
                if not re.search(rb"\[" + job_id.encode("ascii") + rb"\]\s+", listing):
                    removed = True
                    break
                time.sleep(0.02)
            assert removed, "killed stopped job remained in the job table"
            assert b"shell-responsive" in send_line(master, "echo shell-responsive")
        finally:
            try:
                finish_pty_shell(pid, master)
            except Exception:
                if process_group is not None:
                    try:
                        os.killpg(process_group, signal.SIGKILL)
                    except OSError:
                        pass
                force_stop_pty_shell(pid, master)
                raise


@test("kill resumes a mixed running/stopped pipeline")
def kill_mixed_pipeline():
    with tempfile.TemporaryDirectory() as home:
        pid, master = start_pty_shell(home)
        process_group = None
        try:
            launched = send_line(
                master,
                "/bin/sh -c 'kill -STOP $$; exec sleep 30' | "
                "/bin/sh -c 'exec sleep 30' &",
            )
            match = re.search(rb"\[(\d+)\]\s+(\d+)", launched)
            assert match, repr(launched)
            job_id = match.group(1).decode("ascii")
            process_group = int(match.group(2))

            deadline = time.monotonic() + 5
            stopped_member = False
            while time.monotonic() < deadline:
                status = subprocess.run(
                    ["ps", "-o", "stat=", "-p", str(process_group)],
                    check=False,
                    capture_output=True,
                    text=True,
                    timeout=2,
                )
                if status.returncode == 0 and status.stdout.lstrip().startswith("T"):
                    stopped_member = True
                    break
                time.sleep(0.02)
            assert stopped_member, "first pipeline process did not stop"

            listing = send_line(master, "jobs")
            assert re.search(rb"\[" + job_id.encode("ascii") + rb"\]\s+running\b", listing)

            kill_output = send_kill_and_wait_for_job(master, job_id)
            assert b"kill:" not in kill_output, repr(kill_output)
            deadline = time.monotonic() + 5
            removed = False
            while time.monotonic() < deadline:
                listing = send_line(master, "jobs")
                if not re.search(rb"\[" + job_id.encode("ascii") + rb"\]\s+", listing):
                    removed = True
                    break
                time.sleep(0.02)
            assert removed, "mixed pipeline remained after kill"
            assert b"mixed-pipeline-responsive" in send_line(
                master, "echo mixed-pipeline-responsive"
            )
        finally:
            try:
                finish_pty_shell(pid, master)
            except Exception:
                if process_group is not None:
                    try:
                        os.killpg(process_group, signal.SIGKILL)
                    except OSError:
                        pass
                force_stop_pty_shell(pid, master)
                raise


@test("PTY Ctrl+C and Ctrl+Z delivery")
def terminal_signals():
    with tempfile.TemporaryDirectory() as home:
        pid, master = start_pty_shell(home)
        command = b"/bin/sh -c 'printf \"__READY__\\n\"; exec sleep 30'\n"
        try:
            os.write(master, command)
            read_until(master, b"__READY__\r\n")
            os.write(master, b"\x03")
            interrupted = read_until(master, b"$ ")
            assert b"\x03" not in interrupted
            assert not re.search(rb"\[\d+\]\s+(?:running|stopped)", send_line(master, "jobs"))
            assert b"ctrl-c-recovered" in send_line(master, "echo ctrl-c-recovered")

            os.write(master, command)
            read_until(master, b"__READY__\r\n")
            os.write(master, b"\x1a")
            stopped = read_until(master, b"$ ")
            assert b"^Z" in stopped
            listed = send_line(master, "jobs")
            match = re.search(rb"\[(\d+)\]\s+stopped", listed)
            assert match, repr(listed)
            job_id = match.group(1).decode("ascii")
            send_line(master, "bg %{}".format(job_id))
            send_line(master, "kill -KILL %{}".format(job_id))
        finally:
            try:
                finish_pty_shell(pid, master)
            except Exception:
                force_stop_pty_shell(pid, master)
                raise


@test("background completion redraws partially typed input")
def notification_redraw():
    with tempfile.TemporaryDirectory() as home:
        pid, master = start_pty_shell(home)
        try:
            launched = send_line(master, "sleep 30 &")
            match = re.search(rb"\[\d+\]\s+(\d+)", launched)
            assert match, repr(launched)
            child_pid = int(match.group(1))

            os.write(master, b"echo preserved-partial")
            read_until(master, b"echo preserved-partial")
            os.kill(child_pid, signal.SIGTERM)
            notification = read_until(master, b"done")
            redraw = read_until(master, b"$ ")
            partial = read_until(master, b"echo preserved-partial")
            assert b"sleep 30" in notification + redraw

            os.write(master, b"\n")
            executed = read_until(master, b"$ ")
            assert b"preserved-partial" in executed
        finally:
            try:
                finish_pty_shell(pid, master)
            except Exception:
                force_stop_pty_shell(pid, master)
                raise


@test("multi-process stopped pipeline and fg/bg transitions")
def stopped_pipeline_job_control():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted(
            "/bin/sh -c 'kill -STOP $$' | /bin/sh -c 'kill -STOP $$'\n"
            "jobs\nbg %1; fg %1\nexit 0\n",
            home,
        )
        assert re.search(r"(?m)^\[1\]\s+stopped\b", result.stdout), result.stdout


@test("pipeline descriptor-exhaustion cleanup")
def pipe_exhaustion_cleanup():
    with tempfile.TemporaryDirectory() as home:
        def restrict_descriptors():
            resource.setrlimit(resource.RLIMIT_NOFILE, (7, 7))

        result = subprocess.run(
            [SHELL],
            input="sleep 30 | sleep 30 | sleep 30\n"
                  "echo recovered\nexit 0\n",
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=home,
            env=dict(os.environ, HOME=home),
            preexec_fn=restrict_descriptors,
            timeout=10,
        )
        assert result.returncode == 0, result.stderr
        assert "pipe:" in result.stderr, result.stderr
        assert "recovered" in result.stdout, result.stdout


@test("persistent history across shell sessions")
def persistent_history():
    with tempfile.TemporaryDirectory() as home:
        run_asserted("echo remembered\nexit 0\n", home)
        result = run_asserted("history\nexit 0\n", home)
        assert "echo remembered" in result.stdout
        history_path = os.path.join(home, ".my_shell_history")
        assert os.stat(history_path).st_mode & 0o777 == 0o600


@test("concurrent history writes")
def concurrent_history():
    with tempfile.TemporaryDirectory() as home:
        environment = os.environ.copy()
        environment["HOME"] = home
        workloads = [
            ["echo {}{:03d}".format(tag, number) for number in range(20)] + ["exit 0"]
            for tag in ("A", "B")
        ]
        processes = [
            subprocess.Popen(
                [SHELL],
                stdin=subprocess.PIPE,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                text=True,
                cwd=home,
                env=environment,
            )
            for _ in workloads
        ]
        for process, workload in zip(processes, workloads):
            process.stdin.write("\n".join(workload) + "\n")
            process.stdin.close()
        for process in processes:
            if process.wait(timeout=15) != 0:
                raise AssertionError(process.stderr.read())
        with open(os.path.join(home, ".my_shell_history"), encoding="utf-8") as stream:
            entries = stream.read().splitlines()
        expected = {command for workload in workloads for command in workload}
        assert len(entries) == 42
        assert set(entries) == expected


@test("graceful shutdown and background-process cleanup")
def shutdown_cleanup():
    with tempfile.TemporaryDirectory() as home:
        result = run_asserted("sleep 30 &\nexit 0\n", home, expected_status=0)
        match = re.search(r"\[\d+\]\s+(\d+)", result.stdout)
        assert match, result.stdout
        process_group = int(match.group(1))
        try:
            os.killpg(process_group, 0)
        except OSError as error:
            assert error.errno == errno.ESRCH
        else:
            raise AssertionError("tracked background process group survived shell exit")


def main():
    failures = 0
    for name, function in TESTS:
        try:
            function()
        except Exception as error:
            failures += 1
            print("FAIL: {}: {}".format(name, error), file=sys.stderr, flush=True)
        else:
            print("PASS: {}".format(name), flush=True)
    print("{} tests, {} failures".format(len(TESTS), failures), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
