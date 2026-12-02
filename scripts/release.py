#!/usr/bin/env python3
"""Create deterministic source/binary archives and a checksummed Arch recipe."""
import gzip
import hashlib
from pathlib import Path
import platform
import subprocess
import tarfile

root = Path(__file__).resolve().parent.parent
version = subprocess.check_output(["make", "-s", "version"], cwd=root, text=True).strip()
epoch = int(subprocess.check_output(["git", "log", "-1", "--format=%ct"], cwd=root, text=True))
dist = root / "dist"
dist.mkdir(exist_ok=True)


def archive(name, prefix, files):
    with (dist / name).open("wb") as raw, gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w") as tar:
            for path, relative in sorted(files, key=lambda item: str(item[1])):
                info = tar.gettarinfo(str(path), arcname=str(Path(prefix) / relative))
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mtime = epoch
                if info.isfile():
                    with path.open("rb") as stream:
                        tar.addfile(info, stream)
                else:
                    tar.addfile(info)


tracked = subprocess.check_output(["git", "ls-files", "-z"], cwd=root).decode().split("\0")
files = [(root / name, Path(name)) for name in tracked if name]
files += [(path, Path(".cache/ftxui") / path.relative_to(root / ".cache/ftxui"))
          for path in (root / ".cache/ftxui").rglob("*") if path.is_file()]
source_name = f"hnight-{version}-source.tar.gz"
archive(source_name, f"hnight-{version}", files)
binary_name = f"hnight-{version}-linux-{platform.machine()}-static.tar.gz"
binary_files = [(root / "build/hnight", Path("hnight"))]
binary_files += [(root / name, Path(name)) for name in ("LICENSE", "THIRD_PARTY.md", "README.md", "config/hnight.conf")]
binary_files += [(path, Path("packaging") / path.name) for path in (root / "packaging").glob("*.service")]
binary_files += [(root / "packaging/hnight-clean.timer", Path("packaging/hnight-clean.timer"))]
archive(binary_name, f"hnight-{version}", binary_files)
digest = hashlib.sha256((dist / source_name).read_bytes()).hexdigest()
recipe = (root / "packaging/PKGBUILD.in").read_text().replace("@VERSION@", version).replace("@SHA256@", digest)
(dist / "PKGBUILD").write_text(recipe)
names = [source_name, binary_name, "PKGBUILD"]
(dist / "SHA256SUMS").write_text("".join(
    f"{hashlib.sha256((dist / name).read_bytes()).hexdigest()}  {name}\n" for name in names))
print("Release artifacts:", ", ".join(names + ["SHA256SUMS"]))
