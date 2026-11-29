#!/usr/bin/env python3
"""Import a base XBLA package or a ZIP containing one into game/extracted."""

import argparse
import fcntl
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def install(source, work):
    package = source
    if zipfile.is_zipfile(source):
        with zipfile.ZipFile(source) as archive:
            packages = []
            for entry in archive.infolist():
                if not entry.is_dir():
                    with archive.open(entry) as member:
                        if member.read(4) in (b"LIVE", b"PIRS", b"CON "):
                            packages.append(entry)
            if len(packages) != 1:
                raise SystemExit(f"Expected one STFS package in the ZIP. Found {len(packages)}.")
            package = work / "package"
            with archive.open(packages[0]) as member, package.open("wb") as staged:
                shutil.copyfileobj(member, staged)

    binary = work / "import-base"
    subprocess.run([
        "c++", "-std=c++20", "-Isrc", "tools/import-base.cpp", "src/game_files.cpp", "src/stfs.cpp",
        "src/updater/sha256.cpp", "src/updater/update_paths.cpp", "src/localization/ui_text.cpp", "src/localization/game_text.cpp",
        "src/localization/pt_br_ui_text.cpp", "src/localization/pt_br_game_text.cpp", "-o", binary,
    ], cwd=ROOT, check=True)
    subprocess.run([binary, package, ROOT / "game/extracted"], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    source = parser.parse_args().package.resolve(strict=True)
    game = ROOT / "game"
    if any(game / name in source.parents for name in ("extracted", "game-install-temp", "game-install-backup")):
        parser.error("Move the source package outside the installation folders first.")
    work = ROOT / "out/import-base"
    work.mkdir(parents=True, exist_ok=True)
    with (work / "lock").open("a") as lock, tempfile.TemporaryDirectory(dir=work) as scratch:
        fcntl.flock(lock, fcntl.LOCK_EX)
        install(source, Path(scratch))
