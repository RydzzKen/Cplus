#!/usr/bin/env python3
import fcntl
import os
import pty
import select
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


def read_until(master, proc, marker, timeout=5):
    output = bytearray()
    deadline = time.monotonic() + timeout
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


def read_remaining(master, proc, output, timeout=5):
    deadline = time.monotonic() + timeout
    while proc.poll() is None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            proc.kill()
            raise AssertionError(f"C+ process did not finish: {output!r}")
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
    return output


def terminal_restored(slave):
    lflag = termios.tcgetattr(slave)[3]
    return bool(lflag & termios.ECHO) and bool(lflag & termios.ICANON)


def wait_raw(slave, proc, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise AssertionError(f"process exited before raw mode ({proc.returncode})")
        lflag = termios.tcgetattr(slave)[3]
        if not (lflag & termios.ECHO) and not (lflag & termios.ICANON):
            return
        time.sleep(0.01)
    raise AssertionError("timed out waiting for raw terminal mode")


def send_keys(master, slave, proc, keys, raw):
    for key in keys:
        if raw:
            wait_raw(slave, proc)
        else:
            time.sleep(0.05)
        os.write(master, key)
        time.sleep(0.02)


def run_case(cplus, code, prompt, keys, expected, raw=True):
    proc, master, slave = start(cplus, ["-e", code])
    output = read_until(master, proc, prompt)
    send_keys(master, slave, proc, keys, raw)
    output = read_remaining(master, proc, output)
    status = proc.wait(timeout=1)
    if status != 0:
        raise AssertionError(f"case failed ({status}): {output!r}")
    if expected not in output:
        raise AssertionError(f"expected {expected!r}, got {output!r}")
    if not terminal_restored(slave):
        raise AssertionError(f"terminal mode was not restored: {output!r}")
    os.close(master)
    os.close(slave)
    return output


def require_tty(cplus):
    code = 'import "inquirer"\ninquirer.select("Pilih:", {"choices": ["A"]})'
    proc = subprocess.run(
        [cplus, "-e", code],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        start_new_session=True,
        timeout=5,
    )
    if (proc.returncode == 0 or
            b"requires an interactive controlling terminal" not in proc.stderr):
        raise AssertionError(f"select should require a TTY: {proc.stderr!r}")


def main():
    cplus = sys.argv[1]
    require_tty(cplus)

    output = run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.select("Pilih:", {"choices": ["C+", "Python", "C"], "default": "Python"})\n'
        'print("PICK", v)',
        b"Pilih:",
        [b"\x1b[A", b"\x1b[B", b"\x1b[B", b"\r"],
        b"PICK C",
    )
    for marker in (b"\x1b[1;32m?", b"\x1b[1;36m", "\u276f".encode(),
                   b"\x1b[?25l", b"\x1b[?25h"):
        if marker not in output:
            raise AssertionError(f"colored select UI missing {marker!r}: {output!r}")
    if output.index(b"\x1b[?25l") > output.index(b"\x1b[?25h"):
        raise AssertionError(f"cursor hide/show order wrong: {output!r}")

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.select("Pilih:", {"choices": ["A", "B", "C"]})\n'
        'print("PICK", v)',
        b"Pilih:",
        [b"k", b"\x1b[F", b"\x1b[H", b"\x1b[B", b"\r"],
        b"PICK B",
    )

    output = run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.checkbox("Fitur:", {"choices": ["harbor", "sqlite", "logging"]})\n'
        'print("CHECK", len(v), v[0], v[1])',
        b"Fitur:",
        [b" ", b"\x1b[B", b"\x1b[B", b" ", b"\r"],
        b"CHECK 2 harbor logging",
    )
    for marker in ("\u25c9".encode(), "\u25ef".encode(), b"\x1b[1;32m", b"\x1b[2m",
                   b"\x1b[?25l", b"\x1b[?25h"):
        if marker not in output:
            raise AssertionError(f"radio checkbox UI missing {marker!r}: {output!r}")

    output = run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.select("Pilih:", {"choices": ["A", "B"], "color": false})\n'
        'print("PICK", v)',
        b"Pilih:",
        [b"\r"],
        b"PICK A",
    )
    for marker in (b"\x1b[1;", b"\x1b[2m", b"\x1b[3"):
        if marker in output:
            raise AssertionError(f"color:false still emitted {marker!r}: {output!r}")

    output = run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.select("Pilih:", {\n'
        '  "choices": ["A", "B"],\n'
        '  "style": {\n'
        '    "questionmark": "#ff8800",\n'
        '    "question": "underline",\n'
        '    "pointer": "yellow",\n'
        '    "highlighted": "bold magenta bg:#112233",\n'
        '    "answer": "bold green"\n'
        '  }\n'
        '})\n'
        'print("PICK", v)',
        b"Pilih:",
        [b"\r"],
        b"PICK A",
    )
    for marker in (b"\x1b[38;2;255;136;0m?", b"\x1b[4mPilih:",
                   b"\x1b[33m\xe2\x9d\xaf", b"\x1b[1;35;48;2;17;34;51mA",
                   b"\x1b[1;32mA"):
        if marker not in output:
            raise AssertionError(f"custom style missing {marker!r}: {output!r}")

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.checkbox("Fitur:", {"choices": ["a", "b"], "default": ["b"]})\n'
        'print("CHECK", len(v), v[0])',
        b"Fitur:",
        [b"\r"],
        b"CHECK 1 b",
    )

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.checkbox("Fitur:", {"choices": ["a", "b", "c"]})\n'
        'print("CHECK", len(v))',
        b"Fitur:",
        [b"a", b"a", b"\r"],
        b"CHECK 0",
    )

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.text("Nama?", {"default": "Anon"})\n'
        'print("TEXT", v)',
        b"Nama?",
        [b"\n"],
        b"TEXT Anon",
        raw=False,
    )

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.text("Angka?", {"validate": fn(x) {\n'
        '  if len(x) < 2 { return "pendek" }\n'
        '  return true\n'
        '}})\n'
        'print("VALID", v)',
        b"Angka?",
        [b"x\n", b"xy\n"],
        b"VALID xy",
        raw=False,
    )

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.confirm("Lanjut?", {"default": true})\n'
        'print("CONFIRM", v)',
        b"Lanjut?",
        [b"\n"],
        b"CONFIRM true",
        raw=False,
    )

    run_case(
        cplus,
        'import "inquirer"\n'
        'let v = inquirer.confirm("Lanjut?", {"default": true})\n'
        'print("CONFIRM", v)',
        b"Lanjut?",
        [b"n\n"],
        b"CONFIRM false",
        raw=False,
    )

    output = run_case(
        cplus,
        'import "inquirer"\n'
        'let pin = inquirer.secret("PIN?", {"mask": "#"})\n'
        'print("SECRET", len(pin))',
        b"PIN?",
        [b"1234\n"],
        b"SECRET 4",
        raw=False,
    )
    if b"1234" in output or output.count(b"#") != 4:
        raise AssertionError(f"secret mask failed: {output!r}")

    proc, master, slave = start(
        cplus,
        ["-e", 'import "inquirer"\n'
               'try {\n'
               '  inquirer.select("Pilih:", {"choices": ["A", "B"]})\n'
               '} catch e {\n'
               '  print("CAUGHT", e)\n'
               '}'],
    )
    read_until(master, proc, b"Pilih:")
    wait_raw(slave, proc)
    os.write(master, b"\x03")
    output = read_remaining(master, proc, bytearray())
    status = proc.wait(timeout=1)
    if status != 0 or b"CAUGHT KeyboardInterrupt" not in output:
        raise AssertionError(f"caught Ctrl+C failed ({status}): {output!r}")
    if b"\x1b[?25h" not in output:
        raise AssertionError(f"cursor was not restored after caught Ctrl+C: {output!r}")
    if not terminal_restored(slave):
        raise AssertionError("terminal mode was not restored after caught Ctrl+C")
    os.close(master)
    os.close(slave)

    proc, master, slave = start(
        cplus,
        ["-e", 'import "inquirer"\n'
               'inquirer.select("Pilih:", {"choices": ["A", "B"]})'],
    )
    read_until(master, proc, b"Pilih:")
    wait_raw(slave, proc)
    os.write(master, b"\x03")
    output = read_remaining(master, proc, bytearray())
    status = proc.wait(timeout=1)
    if status != 130:
        raise AssertionError(f"uncaught Ctrl+C status was {status}: {output!r}")
    if b"\x1b[?25h" not in output:
        raise AssertionError(f"cursor was not restored after uncaught Ctrl+C: {output!r}")
    if not terminal_restored(slave):
        raise AssertionError("terminal mode was not restored after uncaught Ctrl+C")
    os.close(master)
    os.close(slave)


if __name__ == "__main__":
    main()
