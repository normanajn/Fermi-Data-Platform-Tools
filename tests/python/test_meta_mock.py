"""fdp-meta against the mock MetaCat: generate, validate, login, declare, query, update."""

import hashlib
import json
import os
import zlib

import pytest


@pytest.fixture
def dataset_dir(tmp_path):
    d = tmp_path / "amscdata" / "run1"
    (d / "a").mkdir(parents=True)
    (d / "b").mkdir()
    (d / "a" / "f1.h5").write_bytes(b"one")
    (d / "b" / "f2.h5").write_bytes(b"two")
    (d / "notes.txt").write_text("skip me")
    return d


def gen(run, dataset_dir, *extra):
    return run("fdp-meta", "generate", "--data-directory", dataset_dir, "--remote-path", "/amsc/dune/run1",
               "--namespace", "dune_fdp", "--dataset", "run1", "--extension", ".h5", *extra)


def test_generate_local(run, dataset_dir, tmp_path):
    r = gen(run, dataset_dir, "-o", tmp_path / "m.json")
    assert r.returncode == 0, r.stderr
    files = json.loads((tmp_path / "m.json").read_text())
    assert [f["name"] for f in files] == ["f1.h5", "f2.h5"]
    f1 = files[0]
    assert f1["size"] == 3
    assert f1["checksums"]["sha256"] == "7692c3ad3540bb803c020b3aee66cd8887123234ea0c6e7143c0add73ff431ed"
    md = f1["metadata"]
    assert md["AmSC.common.type"] == "artifact"
    assert md["fn.path"] == "/amsc/dune/run1/a/f1.h5"
    assert md["AmSC.common.location"].endswith("/amsc/dune/run1/a/f1.h5")
    assert md["fn.locations"][1] == "root://mock.invalid/amsc/dune/run1/a/f1.h5"
    assert md["AmSC.common.description"] == "This is a file from the run1 dataset"


def test_generate_nsubdirs_and_duplicates(run, dataset_dir, tmp_path):
    (dataset_dir / "b" / "f1.h5").write_bytes(b"dup")
    r = gen(run, dataset_dir)
    assert r.returncode == 2 and "duplicate MetaCat name 'f1.h5'" in r.stderr
    r = gen(run, dataset_dir, "--nsubdirs", "1")
    names = [f["name"] for f in json.loads(r.stdout)]
    assert names == ["a/f1.h5", "b/f1.h5", "b/f2.h5"]


def test_generate_bad_names(run, dataset_dir):
    (dataset_dir / "a" / "bad name#1.h5").write_bytes(b"x")
    r = gen(run, dataset_dir)
    assert r.returncode == 2 and "bad name#1.h5" in r.stderr and r.stdout == ""
    r = gen(run, dataset_dir, "--ignore-bad-files")
    assert r.returncode == 0 and len(json.loads(r.stdout)) == 2
    r = gen(run, dataset_dir, "--fix-bad-files")
    assert "bad_name_1.h5" in [f["name"] for f in json.loads(r.stdout)]


def test_generate_remote(run, mock):
    r = run("fdp-meta", "generate", "--data-directory", "/amsc/public/dune", "--namespace", "dune_fdp",
            "--dataset", "pub")
    assert r.returncode == 0, r.stderr
    files = json.loads(r.stdout)
    assert files[0]["name"] == "hello.txt"
    data = b"hello world\n"
    assert files[0]["checksums"]["adler32"] == "%08x" % zlib.adler32(data)
    assert files[0]["checksums"]["sha256"] == hashlib.sha256(data).hexdigest()


def test_validate(run, tmp_path):
    bad = [{"name": "x y", "size": -1, "metadata": {"nodot": 1, "AmSC.common.type": "scientificWork"}}]
    (tmp_path / "bad.json").write_text(json.dumps(bad))
    r = run("fdp-meta", "validate", "--namespace", "mytest", "--metadatafile", tmp_path / "bad.json")
    assert r.returncode == 2
    for msg in ("contains \"test\"", "characters outside", "size missing", "category.name",
                "AmSC.common.description", "expected 'artifact'"):
        assert msg in r.stderr, msg


def test_declare_flow(run, dataset_dir, tmp_path, mock):
    gen(run, dataset_dir, "-o", tmp_path / "m.json")
    # writes need a session
    r = run("fdp-meta", "declare", "--namespace", "dune_fdp", "--dataset", "run1", "--metadatafile", tmp_path / "m.json")
    assert r.returncode == 4, r.stderr
    r = run("fdp-meta", "login", "-u", "anorman")
    assert r.returncode == 0, r.stderr
    assert "logged in to MetaCat as anorman" in r.stdout
    assert (tmp_path / "metacat_token").is_file()
    if os.name != "nt":
        # Windows reports 0666 for every file whatever the ACL says; there the
        # token is protected by the ACL it inherits, not by the mode
        assert oct(os.stat(tmp_path / "metacat_token").st_mode & 0o777) == "0o600"
    r = run("fdp-meta", "whoami")
    assert r.returncode == 0 and "anorman" in r.stdout
    r = run("fdp-meta", "declare", "--namespace", "dune_fdp", "--dataset", "run1", "--metadatafile",
            tmp_path / "m.json", "--owner-role", "dune_write")
    assert r.returncode == 0, r.stderr
    assert "created namespace dune_fdp" in r.stdout and "created dataset dune_fdp:run1" in r.stdout
    assert "declared 2 file(s)" in r.stdout
    ds = mock.state.metacat.datasets["dune_fdp:run1"]
    assert ds["metadata"]["AmSC.common.type"] == "scientificWork"
    # common directory of run1/a/f1.h5 and run1/b/f2.h5 (was: the first file's directory)
    assert ds["metadata"]["AmSC.common.location"].endswith("/amsc/dune/run1")
    # listing and lookup
    r = run("fdp-meta", "files", "dune_fdp:run1")
    assert "dune_fdp:f1.h5" in r.stdout and "dune_fdp:f2.h5" in r.stdout
    r = run("fdp-meta", "find", "/amsc/dune/run1/b/f2.h5")
    assert r.returncode == 0 and '"name": "f2.h5"' in r.stdout
    r = run("fdp-meta", "find", "/amsc/dune/run1/zzz.h5")
    assert r.returncode == 5
    r = run("fdp-meta", "query", "files from dune_fdp:run1")
    assert r.stdout.split() == ["dune_fdp:f1.h5", "dune_fdp:f2.h5"]
    # re-declaring the same files is refused (409)
    r = run("fdp-meta", "declare", "--namespace", "dune_fdp", "--dataset", "run1", "--metadatafile", tmp_path / "m.json")
    assert r.returncode == 6
    # update
    (tmp_path / "u.json").write_text(json.dumps([{"namespace": "dune_fdp", "name": "f1.h5",
                                                   "metadata": {"dune.run": 42}}]))
    r = run("fdp-meta", "update", "--inputfile", tmp_path / "u.json")
    assert r.returncode == 0, r.stderr
    assert mock.state.metacat.files["dune_fdp:f1.h5"]["metadata"]["dune.run"] == 42
    assert mock.state.metacat.files["dune_fdp:f1.h5"]["metadata"]["AmSC.common.type"] == "artifact"
    r = run("fdp-meta", "logout")
    assert "logged out" in r.stdout


def test_declare_dry_run_creates_nothing(run, dataset_dir, tmp_path, mock):
    gen(run, dataset_dir, "-o", tmp_path / "m.json")
    run("fdp-meta", "login")
    r = run("fdp-meta", "declare", "-n", "--namespace", "newns", "--dataset", "d", "--metadatafile", tmp_path / "m.json")
    assert r.returncode == 0, r.stderr
    assert "would create namespace newns" in r.stdout
    assert not mock.state.metacat.namespaces


@pytest.mark.skipif(os.name == "nt", reason="symlinks")
def test_generate_local_symlink_stays_in_remote_path(run, dataset_dir, tmp_path):
    # Issue #2 (related): a link to a file outside the directory is described
    # under its own name, never as /amsc/dune/run1/../x.
    (tmp_path / "outside.h5").write_bytes(b"out")
    os.symlink(str(tmp_path / "outside.h5"), dataset_dir / "a" / "link.h5")
    r = gen(run, dataset_dir)
    assert r.returncode == 0, r.stderr
    paths = sorted(f["metadata"]["fn.path"] for f in json.loads(r.stdout))
    assert paths == ["/amsc/dune/run1/a/f1.h5", "/amsc/dune/run1/a/link.h5", "/amsc/dune/run1/b/f2.h5"]
