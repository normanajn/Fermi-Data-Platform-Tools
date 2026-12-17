"""Entry points of the fdp-* commands in the wheel: start the program of the
same name that is shipped inside the package.  Not used by CMake installs."""

import os
import sys


def _scripts_dir():
    return os.path.dirname(os.path.abspath(sys.argv[0]))


def main():
    name = os.path.basename(sys.argv[0])
    if name.lower().endswith(".exe"):
        name = name[:-4]
    if name.endswith("-script.py"):
        name = name[:-10]
    here = os.path.dirname(os.path.abspath(__file__))
    exe = os.path.join(here, "bin", name + (".exe" if os.name == "nt" else ""))
    if not os.path.isfile(exe):
        sys.exit("%s: %s is missing from this installation of fdptools" % (name, exe))
    # htgettoken is installed next to this script, which is not on PATH when
    # the virtual environment is not activated.  Last, so that another one on
    # PATH still wins, as for the library.
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join([p for p in (env.get("PATH", ""), _scripts_dir()) if p])
    argv = [exe] + sys.argv[1:]
    if os.name == "nt":
        import subprocess
        try:
            sys.exit(subprocess.call(argv, env=env))
        except KeyboardInterrupt:
            sys.exit(130)
    os.execve(exe, argv, env)
