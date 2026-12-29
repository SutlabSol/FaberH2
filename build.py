#!/usr/bin/env python3
"""Build and optionally package FaberH2 (Windows x86 launcher + engine + release zip)."""

from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

VERSION = "0.15.1"
ROOT = Path(__file__).resolve().parent
OUT = ROOT / "build" / "windows"
DIST = ROOT / "dist"
SRC = ROOT / "src" / "launcher_main.c"

REQUIRED_FILES = [
    "FaberH2.exe",
    "faberh2_engine.exe",
    "FaberOnlineLite.dll",
    "banner.jpg",
    "version.txt",
]
ROOT_DOCS = [
    ("README.md", "README.md"),
    ("LICENSE", "LICENSE"),
    ("engine/UPSTREAM_HALO2_LICENSE", "UPSTREAM_HALO2_LICENSE"),
    ("engine/UPSTREAM_HALO2_README.md", "UPSTREAM_HALO2_README.md"),
]
FORBIDDEN_TOKENS = ("saves", "logs", "cache", ".map", ".iso", ".xbe", "game_data", "user_data")


def build_launcher() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    exe = OUT / "FaberH2.exe"
    cmd = [
        "clang",
        "-target", "i686-pc-windows-msvc",
        "-O2",
        "-fstack-protector-strong",
        "-Wall", "-Wextra",
        "-Wno-unused-parameter",
        "-D_CRT_SECURE_NO_WARNINGS",
        "-fuse-ld=lld",
        str(SRC),
        "-o", str(exe),
        "-Wl,/SUBSYSTEM:WINDOWS",
        "-Wl,/ENTRY:mainCRTStartup",
        "-Wl,/DYNAMICBASE",
        "-Wl,/NXCOMPAT",
        "-Wl,/SAFESEH",
        "-Wl,/GUARD:CF",
        "-luser32", "-lgdi32", "-lshell32", "-lole32", "-lwindowscodecs", "-luuid", "-lws2_32", "-lbcrypt",
    ]
    print("Building:", " ".join(cmd))
    res = subprocess.run(cmd)
    if res.returncode != 0:
        sys.exit(res.returncode)

    (OUT / "version.txt").write_text(VERSION + "\n", encoding="utf-8")

    banner_src = ROOT / "assets" / "banner.jpg"
    if banner_src.is_file():
        shutil.copy2(banner_src, OUT / "banner.jpg")

    engine_src = ROOT / "engine" / "port" / "build" / "win32-release" / "faberh2_engine.exe"
    if engine_src.is_file():
        shutil.copy2(engine_src, OUT / "faberh2_engine.exe")
        print("Staged engine:", OUT / "faberh2_engine.exe")

    ui_src = ROOT / "assets" / "ui"
    if ui_src.is_dir():
        ui_dst = OUT / "assets" / "ui"
        ui_dst.mkdir(parents=True, exist_ok=True)
        for png in ui_src.glob("*.png"):
            shutil.copy2(png, ui_dst / png.name)
        print("Staged UI assets:", ui_dst)

    print("OK:", exe, f"v{VERSION}")


def package_zip() -> Path:
    DIST.mkdir(parents=True, exist_ok=True)
    zip_name = f"FaberH2-v{VERSION}-windows-x86.zip"
    zip_path = DIST / zip_name
    if zip_path.exists():
        zip_path.unlink()
    added: list[str] = []
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for fn in REQUIRED_FILES:
            src = OUT / fn
            if not src.is_file():
                raise FileNotFoundError(f"Missing required runtime file: {src}")
            zf.write(src, fn)
            added.append(fn)
        for rel_src, arc_name in ROOT_DOCS:
            src = ROOT / rel_src
            if not src.is_file():
                raise FileNotFoundError(f"Missing required document: {src}")
            zf.write(src, arc_name)
            added.append(arc_name)

    for entry in added:
        low = entry.lower()
        for tok in FORBIDDEN_TOKENS:
            if tok in low:
                zip_path.unlink(missing_ok=True)
                raise RuntimeError(f"Forbidden entry in release zip: {entry}")

    digest = hashlib.sha256(zip_path.read_bytes()).hexdigest().lower()
    sums_path = DIST / "SHA256SUMS.txt"
    sums_path.write_text(f"{digest}  {zip_name}\n", encoding="ascii")
    print(f"PACKED {zip_path} ({len(added)} entries, {zip_path.stat().st_size} bytes)")
    print(f"SHA256 {digest}  {zip_name}")
    return zip_path


def main() -> int:
    ap = argparse.ArgumentParser(description="Build/package FaberH2 Windows x86 launcher + engine.")
    ap.add_argument("--zip", action="store_true", help="Package dist/FaberH2-v<ver>-windows-x86.zip + SHA256SUMS.txt")
    ap.add_argument("--no-build", action="store_true", help="Skip compiling launcher (useful with --zip)")
    args = ap.parse_args()
    if not args.no_build:
        build_launcher()
    if args.zip:
        package_zip()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
