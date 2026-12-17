"""Checks of an installed wheel: run by cibuildwheel and after a (Test)PyPI
upload.  Needs the test tree next to it for the mock server tests; without
pytest only the basic checks run."""
import importlib.metadata as md
import os
import subprocess
import sys
import sysconfig

DIST = "Fermi-Data-Platform-Tools"
scripts = sysconfig.get_path("scripts")
ext = ".exe" if os.name == "nt" else ""
# As a user without an activated environment: the scripts are not on PATH.
env = {k: v for k, v in os.environ.items() if not k.startswith(("FDP_", "BEARER_TOKEN")) and k != "VIRTUAL_ENV"}
env["PATH"] = os.pathsep.join(p for p in env["PATH"].split(os.pathsep)
                              if os.path.normcase(os.path.abspath(p)) != os.path.normcase(os.path.abspath(scripts)))
env["FDP_CONFIG"] = env["FDP_ENV_FILE"] = os.devnull


def run(*cmd):
    return subprocess.run([os.path.join(scripts, cmd[0] + ext), *cmd[1:]], env=env, capture_output=True, text=True, timeout=120)


version = md.version(DIST)
print(DIST, version, "on Python", sys.version.split()[0], sysconfig.get_platform())

# dependencies: our htgettoken, not the distribution called "htgettoken"
assert [r for r in md.requires(DIST) if "extra" not in r] == ["Fermi-Data-Platform-htgettoken>=2.7.2"], md.requires(DIST)
print("  htgettoken:", md.version("Fermi-Data-Platform-htgettoken"))
try:
    other = md.version("htgettoken")
except md.PackageNotFoundError:
    other = None
assert other is None, "the upstream htgettoken distribution got installed as well"
subprocess.run([sys.executable, "-m", "pip", "check"], check=False)

import fdptools  # noqa: E402

assert fdptools.__version__ == version, (fdptools.__version__, version)
fdp = fdptools.FDP(env_file=os.devnull, interactive=False)
path = fdp.client.tokens().htgettoken_path()
assert path, "fdptools does not find htgettoken"
print("  fdptools ok, htgettoken at", path)

tools = [e.name for e in md.distribution(DIST).entry_points if e.group == "console_scripts"]
assert len(tools) == 15, tools
for t in tools:
    r = run(t, "--version")
    assert r.returncode == 0 and r.stdout.split() == [t, version], (t, r.returncode, r.stdout, r.stderr)
print("  %d commands ok" % len(tools))

r = run("fdp-diag", "--json")
assert '"htgettoken"' in r.stdout, (r.stdout, r.stderr)
line = [x for x in __import__("json").loads(r.stdout) if x["name"] == "htgettoken"][0]
assert line["status"].lower() == "ok", line
print("  fdp-diag finds", line["detail"][:100])

# TLS with the CA certificates of this system: an HTTP status, not a TLS error
r = run("fdp-meta", "version", "--set", "endpoints.metacat=https://pypi.org/simple/no-such-project-fdp")
assert "HTTP 404" in r.stderr, (r.returncode, r.stdout, r.stderr)
print("  https ok")

tests = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "python")
if os.path.isdir(tests):
    env.update(os.environ)
    env["PYTHONUTF8"] = "1"   # Windows before Python 3.15: the programs write UTF-8
    env["FDP_PYTHONPATH"] = os.path.dirname(os.path.dirname(fdptools.__file__))
    sys.exit(subprocess.call([sys.executable, "-m", "pytest", "-q", "-x", "-p", "no:cacheprovider", tests,
                              # not in the wheel, and it types with fixed delays
                              "--ignore", os.path.join(tests, "test_completion.py"),
                              "--bindir", os.path.join(os.path.dirname(fdptools.__file__), "bin")], env=env))
