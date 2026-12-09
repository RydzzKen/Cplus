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


def main():
    cplus = sys.argv[1]

    no_tty = subprocess.run(
        [cplus, "-e", 'import "secret"\nsecret.read()'],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        start_new_session=True,
        timeout=5,
    )
    if no_tty.returncode == 0 or b"requires an interactive controlling terminal" not in no_tty.stderr:
        raise AssertionError(f"secret.read should require a TTY: {no_tty.stderr!r}")

    proc, master, slave = start(
        cplus,
        ["examples/secret.cp"],
    )
    output = read_until(master, proc, b"Password: ")
    os.write(master, b"s3cr3t\n")
    read_remaining(master, proc, output)
    status = proc.wait(timeout=1)
    if status != 0:
        raise AssertionError(f"secret.read failed ({status}): {output!r}")
    if b"s3cr3t" in output or b"Read 6 bytes; input was hidden." not in output:
        raise AssertionError(f"input was echoed or result missing: {output!r}")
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


if __name__ == "__main__":
    main()
