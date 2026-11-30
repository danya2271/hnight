#!/usr/bin/env python3
"""Run the real FTXUI application inside a controlling pseudoterminal."""
import errno
import fcntl
import os
from pathlib import Path
import pty
import select
import signal
import struct
import sys
import termios
import time

binary = str(Path(sys.argv[1]).resolve())


def read_until(fd, marker, timeout=12):
    output = bytearray()
    deadline = time.monotonic() + timeout
    expected = marker.encode()
    while time.monotonic() < deadline:
        if select.select([fd], [], [], 0.1)[0]:
            try:
                data = os.read(fd, 65536)
            except OSError as error:
                if error.errno == errno.EIO:
                    break
                raise
            if not data:
                break
            output.extend(data)
            if expected in output:
                return output
    raise AssertionError(f"TUI did not render {marker!r}: {output[-3000:]!r}")


pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm-256color"
    os.environ["LC_ALL"] = "C.UTF-8"
    os.execv(binary, [binary, "tui"])
try:
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 42, 140, 0, 0))
    read_until(fd, "Логических CPU")
    os.write(fd, b"\x1b[C")
    read_until(fd, "disable-cups")
    os.write(fd, b"\t\t\r")
    read_until(fd, "Результат / план")
    # Check a narrow terminal and close the result before quitting.
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 85, 0, 0))
    os.kill(pid, signal.SIGWINCH)
    os.write(fd, b"\x1b")
    # Escape is an ambiguous key prefix; allow the parser to resolve it.
    deadline = time.monotonic() + 0.3
    while time.monotonic() < deadline:
        if select.select([fd], [], [], 0.05)[0]:
            os.read(fd, 65536)
    os.write(fd, b"q")
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            assert os.waitstatus_to_exitcode(status) == 0
            break
        if select.select([fd], [], [], 0.1)[0]:
            try:
                os.read(fd, 65536)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    else:
        raise AssertionError("TUI did not exit after q")
    print("PASS: FTXUI startup, action page, plan modal, terminal resize and clean exit")
finally:
    os.close(fd)
    try:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    except ProcessLookupError:
        pass
    except ChildProcessError:
        pass
