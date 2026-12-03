"""Builds the playable game folder from the original installer, without running it.

Usage: python tools/build.py [--setup "Rats! 3.0 Setup FULL PC-game.exe"] [--out game] [--innoextract path]

Unpacks the Inno Setup installer with innoextract (https://constexpr.org/innoextract/: found on PATH, in
scratch/tools/innoextract/ or given with --innoextract), copies the game files, our winmm.dll
(wrapper/build/Release, run build.bat first), the default RATS.INI, the readme, and converts RATS.HLP to HTML
pages in help/. An existing RATS.INI and rats.dat (settings, high scores) in the output folder are kept.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hlp2html  # noqa: E402

RATS_TIMESTAMP = 0x418A10D9   # the build our winmm.dll knows (main.c)
KEEP = {"rats.ini", "rats.dat"}


def find_innoextract(given):
    for c in [given, shutil.which("innoextract"),
              os.path.join(ROOT, "scratch", "tools", "innoextract", "innoextract.exe")]:
        if c and os.path.isfile(c):
            return c
    sys.exit("innoextract not found: put it on PATH or in scratch/tools/innoextract/, or pass --innoextract")


def pe_timestamp(path):
    with open(path, "rb") as f:
        d = f.read(4096)
    pe, = struct.unpack_from("<I", d, 0x3C)
    return struct.unpack_from("<I", d, pe + 8)[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--setup", default=os.path.join(ROOT, "Rats! 3.0 Setup FULL PC-game.exe"))
    ap.add_argument("--out", default=os.path.join(ROOT, "game"))
    ap.add_argument("--innoextract")
    a = ap.parse_args()

    dll = os.path.join(ROOT, "wrapper", "build", "Release", "winmm.dll")
    if not os.path.isfile(dll):
        sys.exit(f"{dll} is missing: run build.bat first")
    tmp = os.path.join(ROOT, "scratch", "build_extract")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    subprocess.run([find_innoextract(a.innoextract), "--silent", "--extract", "--output-dir", tmp, a.setup], check=True)
    app = os.path.join(tmp, "app")
    exe = os.path.join(app, "Rats.exe")
    if not os.path.isfile(exe):
        sys.exit(f"{a.setup} is not the Rats! 3.0 installer")
    if pe_timestamp(exe) != RATS_TIMESTAMP:
        print(f"warning: Rats.exe is not the known build (timestamp 0x{pe_timestamp(exe):08x}): the fixes stay off")

    os.makedirs(a.out, exist_ok=True)
    for name in os.listdir(app):
        dst = os.path.join(a.out, name)
        if name.lower() in KEEP and os.path.exists(dst):
            continue
        shutil.copy2(os.path.join(app, name), dst)
    shutil.copy2(dll, a.out)
    if not os.path.exists(os.path.join(a.out, "RATS.INI")):
        shutil.copy2(os.path.join(ROOT, "wrapper", "RATS.INI"), a.out)
    shutil.copy2(os.path.join(ROOT, "docs", "README-Revived.txt"), a.out)
    help_dir = os.path.join(a.out, "help")
    shutil.rmtree(help_dir, ignore_errors=True)
    hlp2html.convert(os.path.join(app, "RATS.HLP"), help_dir)
    shutil.rmtree(tmp, ignore_errors=True)
    print(f"game folder ready: {a.out}")


if __name__ == "__main__":
    main()
