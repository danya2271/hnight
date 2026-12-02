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
import subprocess
import sys
import termios
import time

binary = str(Path(sys.argv[1]).resolve())
catalog_rows = subprocess.check_output([str(Path(binary).with_name("hnight")), "list"], text=True).splitlines()[1:]
catalog_size = len(catalog_rows)
hyprland_size = sum(row.split(" | ")[1] == "Hyprland" for row in catalog_rows)
sysctl_paths = [Path("/proc/sys/net/ipv4") / key for key in ("tcp_fastopen", "tcp_mtu_probing")]
original_sysctls = {path: path.read_text() for path in sysctl_paths}
pending_output = bytearray()


def read_until(fd, marker, timeout=12, absent=None, columns=None, different_from=None):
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
            if expected not in frame or (absent and absent.encode() in frame) or frame == different_from:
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
    read_until(fd, "enable-irqbalance")
    # Categories are selectable in a compact dropdown, with desktop environments
    # separated. Returning to All restores grouped options.
    os.write(fd, b"\tc\r")
    read_until(fd, "Категории оптимизаций")
    os.write(fd, b"\x1b[F\r")
    desktop = read_until(fd, "hypr-no-animations")
    assert f"Hyprland ({hyprland_size})" in desktop.decode(), "Hyprland is a separate category with its count"
    assert "GNOME: отключение анимаций" not in desktop.decode(), "Category excludes unrelated desktop options"
    os.write(fd, b"c\r")
    read_until(fd, "Категории оптимизаций")
    os.write(fd, b"\x1b[H\r")
    read_until(fd, f"[Все ({catalog_size})]", absent="Категории оптимизаций")
    # Parameter editor and workload profiles open as informational modals; do
    # not save or stage anything in this smoke test.
    os.write(fd, b"/vm-writeback-bounded\r")
    read_until(fd, "vm-writeback-bounded")
    os.write(fd, b"e")
    read_until(fd, "Настройка параметров")
    os.write(fd, b"\x1b")
    read_until(fd, "vm-writeback-bounded", absent="Настройка параметров")
    os.write(fd, b"p")
    read_until(fd, "Профили задач")
    os.write(fd, b"\x1b")
    read_until(fd, "vm-writeback-bounded", absent="Профили задач")
    os.write(fd, b"/\x1b[F" + b"\x7f" * len("vm-writeback-bounded") + b"\r")
    read_until(fd, "название или id")
    # Filter by ID, then stage two network options without touching the host.
    os.write(fd, b"/tcp-\r")
    read_until(fd, "tcp-bbr")
    os.write(fd, b"\x1b[B")
    read_until(fd, "tcp-mtu-probing")
    os.write(fd, b" ")
    read_until(fd, "Применить (1)")
    os.write(fd, b"\x1b[B\r")
    read_until(fd, "Применить (2)")
    os.write(fd, b"\t\x1b[C\r")
    read_until(fd, "Результат / план")
    os.write(fd, b"\x1b[F")
    read_until(fd, "tcp_fastopen")
    os.write(fd, b"\x1b")
    read_until(fd, "Применить (2)", absent="Результат / план")
    # Refresh keeps pending choices; reset clears all unapplied changes.
    os.write(fd, b"\x1b[C\x1b[C\x1b[C\r")
    read_until(fd, "Список обновлён.")
    os.write(fd, b"\x1b[D\x1b[D\r")
    read_until(fd, "Выбор сброшен.")
    # An empty Apply is a no-op.
    os.write(fd, b"\x1b[D\x1b[D\r")
    read_until(fd, "Нет выбранных изменений.")
    # Switches stay right-aligned after filtering and support real mouse events.
    os.write(fd, b"\x1b[Z\x1b[F")
    filtered = read_until(fd, "tcp-slow-start-idle")
    lines = screen_lines(filtered)
    switch_y, switch_row = next((y, row) for y, row in enumerate(lines) if "TCP Fast Open" in row)
    switch_x = switch_row.index("[ ВЫКЛ ]")
    assert switch_x > 0.8 * len(switch_row), "Switch must be aligned at the right edge"
    click(switch_x + 3, switch_y)
    read_until(fd, "Не применено: 1.")
    reset_y, reset_row = next((y, row) for y, row in enumerate(lines) if "[Сбросить]" in row)
    click(reset_row.index("[Сбросить]") + 3, reset_y)
    read_until(fd, "Выбор сброшен.")
    # Simulate success, failure and then another success: an action after the
    # error must still run, with zero skips and no host changes.
    os.write(fd, b"\x1b[A\x1b[H\x1b[B \x1b[B \x1b[B \t\r")
    read_until(fd, "Проверка плана и подтверждение")
    os.write(fd, b"\t\r")
    read_until(fd, "Применение выбранных настроек")
    animated_frame = read_until(fd, "Текущий шаг:")
    next_frame = read_until(fd, "Текущий шаг:", different_from=animated_frame)
    def spinner_value(frame):
        text = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", frame.decode("utf-8", errors="replace"))
        row = next(line for line in text.splitlines() if "Текущий шаг:" in line)
        return row.split("Текущий шаг:", 1)[0].strip()
    assert spinner_value(animated_frame) != spinner_value(next_frame), "Progress spinner must advance while an action runs"
    completed = read_until(fd, "Выполнение завершено с ошибками")
    assert "Готово: 2" in completed.decode() and "Ошибки: 1" in completed.decode(), "Action after failure must still succeed"
    assert "Пропущено: 0" in completed.decode(), "Errors must not skip later actions"
    assert "TCP Fast Open" in completed.decode(), "Execution queue must match the filtered selection"
    assert "без slow start" in completed.decode(), "Step following the failed option remains in the queue"
    os.write(fd, b"\x1b")
    read_until(fd, "Применить (3)", absent="Выполнение завершено")
    # Empty search result is handled without accidentally selecting an action.
    os.write(fd, b"/xxxxxxxx\r ")
    read_until(fd, "Нет подходящих опций")
    os.write(fd, b"\x1b")
    read_until(fd, "Оптимизации")
    # Check a narrow terminal and close the result before quitting.
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 85, 0, 0))
    os.kill(pid, signal.SIGWINCH)
    read_until(fd, "Применить (", columns=85)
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
    print("PASS: FTXUI categories, grouped options, parameter/profile modals, filters, switches, progress continues after errors, empty search, resize; sysctls unchanged")
finally:
    os.close(fd)
    try:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    except ProcessLookupError:
        pass
    except ChildProcessError:
        pass
