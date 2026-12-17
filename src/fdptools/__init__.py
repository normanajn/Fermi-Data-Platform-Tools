"""fdptools - Python interface to the Fermi Data Platform (libfdp bindings).

    import fdptools
    fdp = fdptools.FDP()                         # config: ./config/fdp.yaml, ~/.config/fdp/fdp.yaml, $FDP_*
    for e in fdp.ls("/amsc/public/treasure/aoj/data"):
        print(e.name, e.size)
    fdp.get("/amsc/public/amsc.txt", "/tmp/")    # public: no token needed
    fdp.put(["results.h5"], "/amsc/dune/scratch/")   # dunewrite token via htgettoken
    meta = fdp.metacat.find_by_path("/amsc/public/treasure/aoj/data/RunG_batch0.h5")

Errors raise FDPError(message, code, code_name, http_status).
"""

import json as _json
import os as _os

if _os.name == "nt":
    # Python >= 3.8 does not search PATH for extension DLLs: register the
    # package directory (wheel: fdp.dll is installed next to _native) and
    # $FDP_DLL_DIR (build tree: <build>/<config>).
    for _d in (_os.path.dirname(__file__), _os.environ.get("FDP_DLL_DIR", "")):
        if _d and _os.path.isdir(_d):
            _os.add_dll_directory(_d)

from . import _native
from ._native import (  # noqa: F401
    Access,
    Client,
    Config,
    Entry,
    EntryType,
    FDPError,
    ItemStatus,
    Location,
    Progress,
    Protocol,
    TokenInfo,
    TransferItem,
    TransferResult,
    decode_token,
    file_checksum,
    human_duration,
    human_size,
)

__version__ = _native.__version__
__all__ = ["FDP", "MetaCatAPI", "FDPError", "Config", "Client", "error_code", "__version__"]

ERROR_NAMES = {
    0: "ok", 1: "error", 2: "usage", 3: "config", 4: "auth", 5: "not-found", 6: "exists", 7: "network",
    8: "server", 9: "checksum", 10: "cancelled", 11: "unsupported", 12: "partial",
}


def error_code(exc):
    """Numeric fdp error code of an FDPError (1 if unknown)."""
    return exc.args[1] if isinstance(exc, FDPError) and len(exc.args) > 1 else 1


class MetaCatAPI:
    """MetaCat client returning Python objects instead of JSON text."""

    def __init__(self, client):
        self._mc = _native.MetaCat(client)
        self._client = client

    def version(self):
        return self._mc.server_version()

    def session(self):
        return self._mc.session()

    def login(self, username="", role=""):
        return self._mc.login(username, role)

    def logout(self):
        return self._mc.logout()

    def namespaces(self):
        return _json.loads(self._mc.namespaces())

    def datasets(self, namespace_pattern=""):
        return _json.loads(self._mc.datasets(namespace_pattern))

    def dataset(self, did):
        return _json.loads(self._mc.dataset(did))

    def dataset_files(self, did, with_metadata=False):
        return _json.loads(self._mc.dataset_files(did, with_metadata))

    def file(self, did, with_metadata=True, with_provenance=False, with_datasets=True):
        return _json.loads(self._mc.file(did, with_metadata, with_provenance, with_datasets))

    def query(self, mql, with_metadata=False, namespace=""):
        return _json.loads(self._mc.query(mql, with_metadata, namespace))

    def find_by_path(self, path):
        return _json.loads(self._mc.find_by_path(self._client.location(path).path))

    def create_namespace(self, name, owner_role="", description=""):
        return _json.loads(self._mc.create_namespace(name, owner_role, description))

    def create_dataset(self, did, metadata=None, description=""):
        return _json.loads(self._mc.create_dataset(did, _json.dumps(metadata or {}), description))

    def update_dataset(self, did, metadata, mode="update", description=""):
        return _json.loads(self._mc.update_dataset(did, _json.dumps(metadata), mode, description))

    def declare_files(self, dataset_did, files, dry_run=False):
        return _json.loads(self._mc.declare_files(dataset_did, _json.dumps(files), dry_run))

    def update_file_meta(self, files, metadata, mode="update"):
        return _json.loads(self._mc.update_file_meta(_json.dumps(files), _json.dumps(metadata), mode))

    # AmSC helpers
    def generate(self, directory, namespace, dataset, remote=False, **kw):
        r = _native.amsc.generate(self._client, directory, remote, namespace, dataset, **kw)
        r["files"] = _json.loads(r.pop("files_json") or "[]")
        return r

    def generate_selection(self, paths, namespace, dataset, **kw):
        """Metadata for selected remote files and directories: siblings of a
        selected file are neither name-checked nor read."""
        r = _native.amsc.generate_selection(self._client, list(paths), namespace, dataset, **kw)
        r["files"] = _json.loads(r.pop("files_json") or "[]")
        return r

    @staticmethod
    def validate(namespace, files, dataset_metadata=None):
        return _native.amsc.validate(namespace, _json.dumps(files),
                                     _json.dumps(dataset_metadata) if dataset_metadata is not None else "")


class FDP:
    """Convenience facade over Client: ls/stat/get/put/rm/mkdir, tokens and MetaCat."""

    def __init__(self, config_path="", env_file="", interactive=True, headless=False, **overrides):
        cfg = Config.load(config_path, env_file)
        for key, value in overrides.items():
            cfg.set(key.replace("__", "."), str(value))
        if cfg.get("token.htgettoken") == "htgettoken":
            # Installed as a dependency, but not on PATH when the virtual
            # environment is not activated.  One on PATH still wins.
            import shutil
            import sysconfig
            if not shutil.which("htgettoken"):
                own = shutil.which("htgettoken", path=sysconfig.get_path("scripts"))
                if own:
                    cfg.set("token.htgettoken", own)
        self.client = Client(cfg)
        self._headless = headless
        self.client.tokens().set_login_mode(interactive, headless)
        self.metacat = MetaCatAPI(self.client)

    def reconfigure(self, config):
        """Switch to a new Config.  Login mode and output callback are kept;
        the MetaCat client is rebuilt so it uses the new endpoints and tokens."""
        self.client.reconfigure(config)
        self.metacat = MetaCatAPI(self.client)

    @property
    def config(self):
        return self.client.config

    def ls(self, path="/amsc", recursive=False):
        return self.client.list(path, recursive)

    def walk(self, path=".", max_depth=-1):
        """Recursive listing down to max_depth levels (-1: all), in pre-order.
        Returns (entries, errors); errors maps unreadable directories to the
        error message."""
        return self.client.walk(path, max_depth)

    def stat(self, path, with_checksum=False):
        return self.client.stat(path, with_checksum)

    def exists(self, path):
        return self.client.exists(path)

    def get(self, sources, dest, **kw):
        if isinstance(sources, str):
            sources = [sources]
        return self.client.get(list(map(str, sources)), str(dest), **kw)

    def put(self, sources, dest, **kw):
        if isinstance(sources, str):
            sources = [sources]
        return self.client.put(list(map(str, sources)), str(dest), **kw)

    def rm(self, path, recursive=False, dry_run=False):
        return self.client.remove(path, recursive, dry_run)

    def mkdir(self, path, parents=False):
        return self.client.mkdir(path, parents)

    def read_bytes(self, path):
        return self.client.read_bytes(path)

    def role_for(self, path, write=False):
        loc = self.client.location(path)
        return self.client.tokens().role_for(loc.path, Access.WRITE if write else Access.READ)

    def token_for(self, path, write=False):
        """TokenChoice for path: .role, .reason, .token (TokenInfo or None),
        .covers - the token an operation would use, without running htgettoken."""
        loc = self.client.location(path)
        return self.client.tokens().choose(loc.path, Access.WRITE if write else Access.READ,
                                           loc.protocol == Protocol.WEBDAV)

    def token(self, role, interactive=True, force=False):
        return self.client.tokens().get(role, interactive, force, self._headless)

    def cached_token(self, role):
        return self.client.tokens().cached(role)

    def tokens(self):
        """Every token found on disk (fdp_bt_* files, htgettoken's bt_u<uid>,
        $BEARER_TOKEN_FILE) as TokenInfo objects with .role set."""
        return self.client.tokens().discover()

    def diagnostics(self, path=""):
        return _json.loads(_native.diagnostics(self.client, path))

    def third_party_copy(self, source, destination, push=False, **kw):
        return _native.third_party_copy(self.client, source, destination, push, **kw)
