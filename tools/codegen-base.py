#!/usr/bin/env python3
"""Generate the base game C++ with the staged macOS ReXGlue SDK."""

import argparse
import fcntl
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "config/guest/base"
WORK = ROOT / "out/codegen/base"
OUTPUT = ROOT / "generated/base"
REXGLUE = ROOT / "tools/rexglue/mac-arm64/bin/rexglue"
CHECK = ["bash", ROOT / "tools/check-guest-code.sh", ROOT, "--base-dir"]
SDK = "0.10.0"
XEX = "6e1c2f9ed7d1102a311a5f5626563527eda5f85b2fbe8db8405b866ded3f31ee"
PREFIX = b"base013_"
# Keep the expressions and their stamp compatible with tools/guest-code.ps1.
RULES = (
    rb"(?<![A-Za-z0-9])sub_[0-9A-F]{8}\b",
    rb"(?<![A-Za-z0-9_])(?:xstart|PPCImageConfig|PPCFuncMappings|ssf2t_hd_remix_RegisterFunctions|__(?:save|rest)(?:gprlr|fpr|vmx)_[0-9]+)\b",
)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def stamp():
    fields = [f"sdk={SDK}", f"prefix={PREFIX.decode()}", f"xex={XEX}", "xexp=none"]
    for key, name in (("manifest", "manifest.template"), ("overrides", "overrides"), ("discovered", "discovered-functions")):
        data = (CONFIG / (name + ".toml")).read_bytes().replace(b"\r", b"")
        fields.append(f"{key}={digest(data)}")
    fields.append("prefix-rules=" + digest(b"\n".join(RULES)))
    return "\n".join(fields) + "\n"


def generate(force):
    version = subprocess.check_output([REXGLUE, "--version"], text=True).strip()
    if version != SDK:
        raise SystemExit(f"Expected ReXGlue {SDK}, found {version}")
    data = (ROOT / "game/extracted/default.xex").read_bytes()
    image_digest = digest(data)
    if image_digest != XEX:
        raise SystemExit(f"Unsupported default.xex SHA-256 {image_digest}")

    OUTPUT.parent.mkdir(exist_ok=True)
    backup = OUTPUT.with_name("base.previous")
    if backup.exists() and not OUTPUT.exists():
        backup.rename(OUTPUT)
    if not force and subprocess.run([*CHECK, OUTPUT], stderr=subprocess.DEVNULL).returncode == 0:
        print("generated/base is current")
        return

    inputs = WORK / "input"
    inputs.mkdir(exist_ok=True)
    (inputs / "default.xexp").unlink(missing_ok=True)
    (inputs / "default.xex").write_bytes(data)
    template = (CONFIG / "manifest.template.toml").read_text()
    manifest = WORK / "manifest.toml"
    manifest.write_text(template.replace("@ROOT@", json.dumps(str(ROOT), ensure_ascii=False)[1:-1]))
    log = WORK / "codegen.log"
    with log.open("w") as stream:
        status = subprocess.run([REXGLUE, "codegen", "--ignore-stamp", manifest], cwd=WORK,
                                stdout=stream, stderr=subprocess.STDOUT)
    if status.returncode:
        raise SystemExit(f"ReXGlue exited with {status.returncode}. See {log}")

    symbols = re.compile(b"|".join(RULES))
    with tempfile.TemporaryDirectory(dir=OUTPUT.parent) as scratch:
        staged = Path(scratch) / "base"
        staged.mkdir()
        for path in (WORK / "raw").iterdir():
            if path.suffix == ".cmake":
                shutil.copyfile(path, staged / path.name)
            elif path.suffix in (".cpp", ".h"):
                source = symbols.sub(PREFIX + rb"\g<0>", path.read_bytes())
                if re.search(rb"^DEFINE_REX_FUNC\((?!base013_)", source, re.MULTILINE):
                    raise SystemExit(f"{path.name} defines an unprefixed guest function")
                (staged / path.name).write_bytes(source)
        (staged / "ssf2t-guest.stamp").write_text(stamp())
        subprocess.run([*CHECK, staged], check=True)
        if backup.exists():
            shutil.rmtree(backup)
        if OUTPUT.exists():
            OUTPUT.rename(backup)
        try:
            staged.rename(OUTPUT)
        except OSError:
            if backup.exists():
                backup.rename(OUTPUT)
            raise
        if backup.exists():
            shutil.rmtree(backup)
    print(f"Generated {len(list(OUTPUT.glob('*.cpp')))} C++ sources in {OUTPUT}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--force", action="store_true", help="Regenerate a current image.")
    args = parser.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    with (WORK / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        generate(args.force)
