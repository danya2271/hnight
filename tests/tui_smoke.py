#!/usr/bin/env python3
"""Run the real FTXUI application inside a controlling pseudoterminal."""
import errno
import fcntl
import os
from pathlib import Path
import pty
import re
import select
import signal
import struct
import sys
import termios
import time

binary = str(Path(sys.argv[1]).resolve())
sysctl_paths = [Path("/proc/sys/net/ipv4") / key for key in ("tcp_fastopen", "tcp_mtu_probing")]
original_sysctls = {path: path.read_text() for path in sysctl_paths}
pending_output = bytearray()


def read_until(fd, marker, timeout=12, absent=None, columns=None):
    output = bytearray()
    deadline = time.monotonic() + timeout
    expected = marker.encode()
    while time.monotonic() < deadline:
        # FTXUI terminates each full-screen output frame with NUL. Consume whole
        # frames so keys cannot race a partial redraw or the modal's background.
        while b"\x00" in pending_output:
            end = pending_output.index(0) + 1
            frame = bytes(pending_output[:end])
            del pending_output[:end]
            output = frame
            if expected not in frame or (absent and absent.encode() in frame):
                continue
            if columns and len(screen_lines(frame)[0]) != columns:
                continue
            return frame
        if select.select([fd], [], [], 0.1)[0]:
            try:
                data = os.read(fd, 65536)
            except OSError as error:
                if error.errno == errno.EIO:
                    break
                raise
            if not data:
                break
            pending_output.extend(data)
    readable = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", output.decode("utf-8", errors="replace"))
    raise AssertionError(f"TUI did not render {marker!r}:\n{readable[-1000:]}")


def screen_lines(output):
    text = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", output.decode("utf-8", errors="replace")).replace("\r", "")
    return text[text.rfind("╭"):].splitlines()


def click(x, y):
    # SGR mouse reporting uses one-based terminal coordinates.
    os.write(fd, f"\x1b[<0;{x + 1};{y + 1}M\x1b[<0;{x + 1};{y + 1}m".encode())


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
    # Move into the list, then choose two sysctl options present even without
    # host services in CI. Merely changing switches must never execute them.
    os.write(fd, b"\t\x1b[F\x1b[A")
    read_until(fd, "tcp-fastopen")
    os.write(fd, b" ")
    read_until(fd, "Применить (1)")
    os.write(fd, b"\x1b[A\r")
    read_until(fd, "Применить (2)")
    os.write(fd, b"\t\x1b[C\r")
    read_until(fd, "Результат / план")
    os.write(fd, b"\x1b[F")
    read_until(fd, "tcp_fastopen")
    os.write(fd, b"\x1b")
    read_until(fd, "Применить (2)", absent="Результат / план")
    # Refresh keeps pending choices; reset clears all unapplied changes.
    os.write(fd, b"\x1b[C\x1b[C\x1b[C\r")
    read_until(fd, "Состояния обновлены.")
    os.write(fd, b"\x1b[D\x1b[D\r")
    read_until(fd, "Выбор сброшен.")
    # An empty Apply is a no-op.
    os.write(fd, b"\x1b[D\x1b[D\r")
    read_until(fd, "Нет выбранных изменений.")
    # Read-only hardware guidance has no working switch.
    os.write(fd, b"\x1b[Z\x1b[F ")
    unavailable = read_until(fd, "Справочная опция")
    lines = screen_lines(unavailable)
    switch_y, switch_row = next((y, row) for y, row in enumerate(lines) if "TCP Fast Open" in row)
    switch_x = switch_row.index("[ ВЫКЛ ]")
    assert switch_x > 0.8 * len(switch_row), "Switch must be aligned at the right edge"
    click(switch_x + 3, switch_y)
    read_until(fd, "Не применено: 1.")
    reset_y, reset_row = next((y, row) for y, row in enumerate(lines) if "[Сбросить]" in row)
    click(reset_row.index("[Сбросить]") + 3, reset_y)
    read_until(fd, "Выбор сброшен.")
    # Check a narrow terminal and close the result before quitting.
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 85, 0, 0))
    os.kill(pid, signal.SIGWINCH)
    read_until(fd, "Применить (0)", columns=85)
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
    assert all(path.read_text() == original for path, original in original_sysctls.items()), "Staging choices must not mutate sysctls"
    print("PASS: FTXUI right-aligned switches, keyboard/mouse, batch plan, refresh/reset, unavailable option, resize; sysctls unchanged")
finally:
    os.close(fd)
    try:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    except ProcessLookupError:
        pass
    except ChildProcessError:
        pass
