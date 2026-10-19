#!/usr/bin/env python3
"""bundle-dylibs.py - make a macOS .app self-contained: copy every non-system
dylib its executables need into Contents/Frameworks and rewrite the load
commands to @rpath.  See bundle-dylibs(1).

    scripts/bundle-dylibs.py "build/stage/FDP Browser.app" \
        --extra /opt/homebrew/opt/xrootd/lib/libXrdSecztn-6.so

Scanned: every Mach-O file in Contents/MacOS and Contents/Helpers (top level)
and in Contents/Frameworks, plus the --extra libraries (dlopen()ed plugins,
which no load command names).  A dependency is "system" when it lives in
/usr/lib or /System; everything else (Homebrew, the CMake build tree, @rpath
names resolved through the file's LC_RPATHs) is copied under its leaf name.

Rewrites (install_name_tool):
  - dylib ids          -> @rpath/<leaf>
  - dependency names   -> @rpath/<leaf>
  - LC_RPATH           -> absolute entries removed; @loader_path (Frameworks)
                          or @executable_path/../Frameworks (executables with
                          bundled dependencies) added; executables that need
                          only system libraries are not modified
Signatures are invalidated by the edits; sign the bundle afterwards (inside
out).  Exit status: 0 ok, 1 unresolved dependency, 2 usage.  Python 3.9+,
stdlib only; needs otool and install_name_tool (Xcode command line tools).
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import stat
import subprocess
import sys

SYSTEM_PREFIXES = ("/usr/lib/", "/System/")
MACHO_MAGICS = {b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}


def is_macho(path: str) -> bool:
    if not os.path.isfile(path) or os.path.islink(path):
        return False
    with open(path, "rb") as f:
        return f.read(4) in MACHO_MAGICS


def run(cmd: list[str]) -> str:
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


def deps(path: str) -> tuple[str | None, list[str]]:
    """(install id or None, dependency names) from otool -L."""
    lines = run(["otool", "-L", path]).splitlines()[1:]
    names = [ln.strip().split(" (compatibility")[0] for ln in lines if ln.strip()]
    did = run(["otool", "-D", path]).splitlines()[1:]
    ident = did[0].strip() if did else None
    if ident and names and names[0] == ident:
        names = names[1:]
    return ident, names


def rpaths(path: str) -> list[str]:
    out = run(["otool", "-l", path])
    return re.findall(r"cmd LC_RPATH\n\s+cmdsize \d+\n\s+path (.+?) \(offset", out)


def minos(path: str) -> str:
    """Minimum macOS version of a Mach-O (LC_BUILD_VERSION / LC_VERSION_MIN_MACOSX)."""
    out = run(["otool", "-l", path])
    found = re.findall(r"^\s+minos (\S+)$", out, re.M)
    found += re.findall(r"cmd LC_VERSION_MIN_MACOSX\n\s+cmdsize \d+\n\s+version (\S+)", out)
    return max(found, key=vkey, default="0")


def vkey(v: str) -> tuple[int, ...]:
    return tuple(int(x) for x in v.split("."))


def resolve(name: str, referrer: str, origin: str, exe_dir: str) -> str | None:
    """Real file for a dependency name as seen from referrer, whose original
    location (before it was copied into the bundle) is origin."""
    loader_dir = os.path.dirname(origin)
    if name.startswith("@rpath/"):
        leaf = name[len("@rpath/"):]
        for rp in rpaths(referrer):
            rp = rp.replace("@loader_path", loader_dir).replace("@executable_path", exe_dir)
            cand = os.path.join(rp, leaf)
            if os.path.exists(cand):
                return os.path.realpath(cand)
        return None
    if name.startswith("@loader_path/"):
        cand = os.path.join(loader_dir, name[len("@loader_path/"):])
    elif name.startswith("@executable_path/"):
        cand = os.path.join(exe_dir, name[len("@executable_path/"):])
    else:
        cand = name
    return os.path.realpath(cand) if os.path.exists(cand) else None


def main() -> int:
    ap = argparse.ArgumentParser(description="Copy non-system dylibs into an app bundle and rewrite them to @rpath.")
    ap.add_argument("app", help="path to the .app bundle (modified in place)")
    ap.add_argument("--extra", action="append", default=[], metavar="LIB",
                    help="additional library to copy (dlopen()ed plugins); repeatable")
    ap.add_argument("-v", "--verbose", action="store_true", help="print every copy and rewrite")
    args = ap.parse_args()

    contents = os.path.join(os.path.abspath(args.app), "Contents")
    if not os.path.isdir(contents):
        ap.error(f"{args.app}: not an application bundle (no Contents/)")
    fw = os.path.join(contents, "Frameworks")
    macos = os.path.join(contents, "MacOS")
    os.makedirs(fw, exist_ok=True)

    def say(msg: str) -> None:
        if args.verbose:
            print(msg)

    executables = []
    for d in (macos, os.path.join(contents, "Helpers")):
        if os.path.isdir(d):
            executables += [os.path.join(d, f) for f in sorted(os.listdir(d)) if is_macho(os.path.join(d, f))]

    origin: dict[str, str] = {}   # bundled copy -> file it was copied from

    def copy_in(src: str, leaf: str) -> str:
        dst = os.path.join(fw, leaf)
        if not os.path.exists(dst):
            origin[dst] = os.path.realpath(src)
            shutil.copy2(origin[dst], dst)
            os.chmod(dst, os.stat(dst).st_mode | stat.S_IWUSR)
            say(f"copy {src} -> Frameworks/{leaf}")
        return dst

    for lib in args.extra:
        if not os.path.isfile(lib):
            print(f"bundle-dylibs: --extra {lib}: no such file", file=sys.stderr)
            return 1
        copy_in(lib, os.path.basename(lib))

    # Worklist over executables and bundled libraries until nothing new is copied.
    done: set[str] = set()
    unresolved = []
    exe_dir = macos
    while True:
        work = executables + [os.path.join(fw, f) for f in sorted(os.listdir(fw)) if is_macho(os.path.join(fw, f))]
        todo = [p for p in work if p not in done]
        if not todo:
            break
        for path in todo:
            done.add(path)
            ident, names = deps(path)
            in_fw = os.path.dirname(path) == fw
            changes: list[str] = []
            if in_fw:
                want = "@rpath/" + os.path.basename(path)
                if ident != want:
                    changes += ["-id", want]
            for name in names:
                if name.startswith(SYSTEM_PREFIXES):
                    continue
                leaf = os.path.basename(name)
                if name == "@rpath/" + leaf and os.path.exists(os.path.join(fw, leaf)):
                    continue
                src = resolve(name, path, origin.get(path, path), exe_dir)
                if src is None:
                    if os.path.exists(os.path.join(fw, leaf)):
                        src = os.path.join(fw, leaf)
                    else:
                        unresolved.append(f"{os.path.relpath(path, contents)}: {name}")
                        continue
                if os.path.dirname(src) != fw:
                    copy_in(src, leaf)
                changes += ["-change", name, "@rpath/" + leaf]
            # Executables without bundled dependencies (e.g. a PyInstaller
            # helper) are left untouched.
            if in_fw or changes:
                want_rp = "@loader_path" if in_fw else "@executable_path/../Frameworks"
                have = rpaths(path)
                for rp in have:
                    if rp.startswith("/"):
                        changes += ["-delete_rpath", rp]
                if want_rp not in have:
                    changes += ["-add_rpath", want_rp]
            if changes:
                say(f"rewrite {os.path.relpath(path, contents)}: {' '.join(changes)}")
                subprocess.run(["install_name_tool", *changes, path], check=True,
                               stderr=subprocess.DEVNULL if not args.verbose else None)

    if unresolved:
        for u in unresolved:
            print(f"bundle-dylibs: unresolved dependency {u}", file=sys.stderr)
        return 1

    libs = sorted(f for f in os.listdir(fw) if is_macho(os.path.join(fw, f)))
    need = max((minos(os.path.join(fw, f)) for f in libs), key=vkey, default="0")
    for e in executables:
        if vkey(minos(e)) > vkey(need):
            need = minos(e)
    print(f"bundle-dylibs: {len(libs)} libraries in Contents/Frameworks, {len(executables)} executables; "
          f"minimum macOS {need}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
