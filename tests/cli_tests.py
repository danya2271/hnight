#!/usr/bin/env python3
"""CLI contract tests. No host service, sysctl or cache mutations."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
count = 0


def check(args, success, contains=None):
    global count
    result = subprocess.run([binary, *args], text=True, capture_output=True, timeout=15)
    assert (result.returncode == 0) == success, (args, result.returncode, result.stdout, result.stderr)
    if contains:
        assert contains in result.stdout + result.stderr, (args, result.stdout, result.stderr)
    count += 1
    return result


version = subprocess.check_output(["make", "--no-print-directory", "-s", "version"], text=True).strip()
check(["--version"], True, "hnight " + version)
check(["--help"], True, "--apply")
check(["profiles"], True, "gaming")
check(["profile", "server"], True, "Балансировка IRQ")
check(["show", "vm-writeback-bounded", "--set", "background_mib=32", "--set", "dirty_mib=128"], True, "32 MiB")
check(["plan", "io-ssd-readahead", "--set", "readahead=256", "--persistent"], True, "постоянно")
check(["show", "vm-writeback-bounded", "--set", "background_mib=256", "--set", "dirty_mib=128"], False, "ниже общего")
actions = check(["list"], True, "disable-cups")
assert "Производительность | ОЗУ | Диск | UX" in actions.stdout
assert "ID | Категория |" in actions.stdout
check(["show", "hypr-no-blur"], True, "Категория: Hyprland")
check(["show", "cpu-performance"], True, "Категория: CPU")
check(["plan", "enable-irqbalance"], True, "interval=10")
check(["apply", "enable-irqbalance"], True, "Это предварительный просмотр; изменений нет.")
check(["tui"], False, "TUI")
check(["--unknown"], False)
check(["apply"], False)
check(["plan", "unknown"], False)
check(["list", "--days", "10"], False)
check(["clean", "--days", "0"], False)
check(["clean", "--days", "7x"], False)
check(["clean", "--keep", "0"], False)
check(["clean", "--apply", "--dry-run"], False)
check(["clean", "--user", "--system"], False)
check(["undo", "disable-cups"], True, "План отката")
check(["service", "enable"], True, "Предварительный")
check(["service", "unknown"], False)
check(["list", "--apply"], False)
check(["plan", "manual-hardware"], False, "Неизвестное")
for action in ("cpu-performance", "gnome-no-animations", "kde-no-blur", "hypr-no-blur", "vm-writeback-bounded"):
    check(["plan", action], True)
for action, category in (("fs-inotify-ide", "Память"), ("io-hdd-bfq", "Диски"),
                         ("gnome-no-thumbnailers", "GNOME"), ("kde-baloo-basic", "KDE Plasma"),
                         ("hypr-vfr", "Hyprland"), ("disable-ollama", "Фоновые службы")):
    check(["show", action], True, "Категория: " + category)
with tempfile.TemporaryDirectory(prefix="hnight-cli-") as temporary:
    directory = Path(temporary)
    missing = directory / "missing"
    check(["clean", "--config", str(missing)], False, "Конфиг не найден")
    check(["service", "enable", "--config", str(missing)], False, "--config")
    config = directory / "config"
    config.write_text("days=8\npacman=false\njournal=false\ncoredumps=false\n", encoding="utf-8")
    check(["clean", "--system", "--config", str(config)], True, "ПЛАН (без изменений)")
    config.write_text("days=0\n", encoding="utf-8")
    check(["clean", "--config", str(config)], False)

    # Exercise installation and config preservation without writing to /usr or /etc.
    stage = directory / "stage"
    (stage / "etc/hnight").mkdir(parents=True)
    (stage / "etc/hnight/hnight.conf").write_text("# existing config\ndays=21\n", encoding="utf-8")
    environment = dict(os.environ, DESTDIR=str(stage))
    result = subprocess.run(["./install.sh"], env=environment, text=True, capture_output=True, timeout=300)
    assert result.returncode == 0, result.stdout + result.stderr
    installed = stage / "usr/bin/hnight"
    assert installed.is_file() and os.access(installed, os.X_OK)
    assert (stage / "etc/hnight/hnight.conf").read_text() == "# existing config\ndays=21\n"
    assert (stage / "usr/lib/systemd/system/hnight.service").is_file()
    assert (stage / "usr/lib/systemd/system/hnight-clean.timer").is_file()
    assert (stage / "usr/lib/systemd/system/hnight-tweaks.service").is_file()
    assert (stage / "usr/share/hnight/hnight.conf.example").is_file()
    assert (stage / "usr/share/licenses/hnight/THIRD_PARTY.md").is_file()
    subprocess.run([str(installed), "--version"], check=True, capture_output=True, timeout=10)
    count += 1

    if shutil.which("systemd-analyze"):
        # Validate against the built executable without installing it on the host.
        units = directory / "units"
        units.mkdir()
        for name in ("hnight.service", "hnight-tweaks.service"):
            unit = Path("packaging", name).read_text()
            (units / name).write_text(unit.replace("/usr/bin/hnight ", binary + " "))
        shutil.copy("packaging/hnight-clean.timer", units)
        result = subprocess.run(
            ["systemd-analyze", "verify", str(units / "hnight.service"), str(units / "hnight-clean.timer"), str(units / "hnight-tweaks.service")],
            text=True, capture_output=True, timeout=30,
        )
        assert result.returncode == 0, result.stdout + result.stderr
        count += 1

print(f"PASS: {count} CLI and staged installation checks")
