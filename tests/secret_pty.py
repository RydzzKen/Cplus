#!/usr/bin/env python3
import fcntl
import os
import pty
import select
import signal
import subprocess
import sys
import termios
import time


def start(cplus, args):
    master, slave = pty.openpty()

    def make_controlling_tty():
        os.setsid()
        fcntl.ioctl(slave, termios.TIOCSCTTY, 0)

    proc = subprocess.Popen(
        [cplus, *args],
        stdin=slave,
        stdout=slave,
        stderr=slave,
        close_fds=True,
        preexec_fn=make_controlling_tty,
    )
    return proc, master, slave


def read_until(master, proc, marker):
    output = bytearray()
    deadline = time.monotonic() + 5
    while marker not in output:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise AssertionError(f"timed out waiting for {marker!r}: {output!r}")
        ready, _, _ = select.select([master], [], [], remaining)
        if not ready:
            continue
        try:
            output.extend(os.read(master, 4096))
        except OSError:
            break
        if proc.poll() is not None and marker not in output:
            raise AssertionError(f"process exited before prompt: {output!r}")
    return output


def read_remaining(master, proc, output):
    deadline = time.monotonic() + 5
    while proc.poll() is None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            proc.kill()
            raise AssertionError("C+ process did not finish")
        ready, _, _ = select.select([master], [], [], remaining)
        if ready:
            try:
                output.extend(os.read(master, 4096))
            except OSError:
                break
    ready, _, _ = select.select([master], [], [], 0.1)
    if ready:
        try:
            output.extend(os.read(master, 4096))
        except OSError:
            pass


def echo_is_enabled(slave):
    return bool(termios.tcgetattr(slave)[3] & termios.ECHO)


def require_tty(cplus, code, label):
    no_tty = subprocess.run(
        [cplus, "-e", code],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        start_new_session=True,
        timeout=5,
    )
    if no_tty.returncode == 0 or b"requires an interactive controlling terminal" not in no_tty.stderr:
        raise AssertionError(f"{label} should require a TTY: {no_tty.stderr!r}")


def run_masked(cplus, code, prompt, typed, expected):
    proc, master, slave = start(cplus, ["-e", code])
    output = read_until(master, proc, prompt)
    os.write(master, typed)
    read_remaining(master, proc, output)
    status = proc.wait(timeout=1)
    if status != 0:
        raise AssertionError(f"secret.mask failed ({status}): {output!r}")
    if expected not in output:
        raise AssertionError(f"masked result missing: {output!r}")
    if not echo_is_enabled(slave):
        raise AssertionError("terminal echo was not restored after masked input")
    os.close(master)
    os.close(slave)
    return output


def main():
    cplus = sys.argv[1]

    require_tty(cplus, 'import "secret"\nsecret.read()', "secret.read")
    require_tty(cplus, 'import "secret"\nsecret.mask()', "secret.mask")

    proc, master, slave = start(
        cplus,
        ["examples/secret.cp"],
    )
    output = read_until(master, proc, b"Password (hidden): ")
    os.write(master, b"s3cr3t\n")
    output += read_until(master, proc, b"Password (masked): ")
    os.write(master, b"s3cr3t\n")
    read_remaining(master, proc, output)
    status = proc.wait(timeout=1)
    if status != 0:
        raise AssertionError(f"examples/secret.cp failed ({status}): {output!r}")
    if b"s3cr3t" in output:
        raise AssertionError(f"input was echoed: {output!r}")
    if (b"Read 6 bytes; input was hidden." not in output or
            b"Read 6 bytes; input was masked." not in output):
        raise AssertionError(f"result missing: {output!r}")
    if output.count(b"*") != 6:
        raise AssertionError(f"unexpected mask output: {output!r}")
    if not echo_is_enabled(slave):
        raise AssertionError("terminal echo was not restored after reading")
    os.close(master)
    os.close(slave)

    proc, master, slave = start(
        cplus,
        ["-e", 'import "secret"\nsecret.read("Password: ")'],
    )
    read_until(master, proc, b"Password: ")
    os.write(master, b"\x03")
    status = proc.wait(timeout=5)
    if status != -signal.SIGINT:
        raise AssertionError(f"Ctrl+C was not propagated (status {status})")
    if not echo_is_enabled(slave):
        raise AssertionError("terminal echo was not restored after Ctrl+C")
    os.close(master)
    os.close(slave)

    proc, master, slave = start(
        cplus,
        ["-e", 'import "secret"\nsecret.mask("Password: ")'],
    )
    read_until(master, proc, b"Password: ")
    os.write(master, b"\x03")
    status = proc.wait(timeout=5)
    if status != -signal.SIGINT:
        raise AssertionError(f"Ctrl+C mask was not propagated (status {status})")
    if not echo_is_enabled(slave):
        raise AssertionError("terminal echo was not restored after masked Ctrl+C")
    os.close(master)
    os.close(slave)

    output = run_masked(
        cplus,
        'import "secret"\nlet s = secret.mask("Mask: ")\nprint("masked", len(s))',
        b"Mask: ",
        b"abc\x7f\x7fd\n",
        b"masked 2",
    )
    if b"abc" in output or output.count(b"*") != 4:
        raise AssertionError(f"backspace mask failed: {output!r}")

    output = run_masked(
        cplus,
        'import "secret"\nlet s = secret.mask("Mask: ")\nprint("masked", len(s))',
        b"Mask: ",
        b"abc\x15d\n",
        b"masked 1",
    )
    if b"abc" in output or output.count(b"*") != 4:
        raise AssertionError(f"ctrl+u mask failed: {output!r}")

    output = run_masked(
        cplus,
        'import "secret"\nlet s = secret.mask("Kode: ", "#")\nprint("masked", len(s))',
        b"Kode: ",
        b"ab\n",
        b"masked 2",
    )
    if output.count(b"#") != 2 or b"*" in output:
        raise AssertionError(f"custom mask failed: {output!r}")

    output = run_masked(
        cplus,
        'import "secret"\nlet s = secret.mask("Kode: ")\nprint("len", len(s))',
        b"Kode: ",
        "\u00e9\n".encode("utf-8"),
        b"len 2",
    )
    if "\u00e9".encode("utf-8") in output or output.count(b"*") != 1:
        raise AssertionError(f"utf-8 mask failed: {output!r}")


if __name__ == "__main__":
    main()
