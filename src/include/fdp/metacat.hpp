// metacat.hpp - MetaCat REST client and AmSC catalog metadata helpers.
//
// Records are exchanged as JSON text so the same calls serve C++, the C ABI,
// Python, Qt (QJsonDocument) and Swift (JSONSerialization) without a shared
// JSON type.  Reads are anonymous on the FDP instance; writes need a MetaCat
// session token obtained with login(), which exchanges a WLCG bearer token
// from htgettoken at the MetaCat auth server.
#pragma once

#include <fdp/client.hpp>
#include <fdp/config.hpp>
#include <fdp/export.hpp>
#include <fdp/token.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fdp {

struct FDP_API MetaCatSession {
    std::string user;
    std::int64_t expires = 0;
    std::string token_file;
    std::string service;              // endpoints.metacat the session was issued for ("": a raw token file)
    std::int64_t seconds_left() const;
};

class FDP_API MetaCat {
public:
    MetaCat(const Config &config, TokenManager &tokens);

    // ---- session
    std::string server_version();
    std::optional<MetaCatSession> session() const;     // stored, possibly expired
    // Exchange a bearer token (issuer from config, role: argument or the
    // issuer's default role) for a MetaCat session and store it (mode 600).
    MetaCatSession login(const std::string &username = "", const std::string &role = "");
    bool logout();

    // ---- reads (JSON text)
    std::string namespaces();                                   // array
    std::string get_namespace(const std::string &name);         // object, throws NotFound
    std::string datasets(const std::string &namespace_pattern = "");   // array (fnmatch-style * ?)
    std::string dataset(const std::string &did);                // object
    std::string dataset_files(const std::string &did, bool with_metadata = false);   // array
    std::string file(const std::string &did, bool with_metadata = true, bool with_provenance = false,
                     bool with_datasets = true);                // object; did = "ns:name" or "fid:<id>"
    std::string query(const std::string &mql, bool with_metadata = false,
                      const std::string &default_namespace = "");          // array
    // Files whose fn.path (or AmSC.common.location path) equals storage_path.
    std::string find_by_path(const std::string &storage_path);  // array

    // ---- writes (need a session)
    std::string create_namespace(const std::string &name, const std::string &owner_role = "",
                                 const std::string &description = "");
    std::string create_dataset(const std::string &did, const std::string &metadata_json = "{}",
                               const std::string &description = "");
    std::string update_dataset(const std::string &did, const std::string &metadata_json,
                               const std::string &mode = "update", const std::string &description = "");
    // files_json: array of {namespace?, name, size, checksums, metadata}.
    std::string declare_files(const std::string &dataset_did, const std::string &files_json,
                              bool dry_run = false);
    // files_json: array of {namespace, name} or {fid}.  mode: update | replace.
    std::string update_file_meta(const std::string &files_json, const std::string &metadata_json,
                                 const std::string &mode = "update");

    const Config &config() const { return config_; }

private:
    std::string get(const std::string &uri, bool auth);
    std::string post(const std::string &uri, const std::string &body, bool auth);
    std::string session_token() const;   // throws Auth when no valid session
    // Stored token if it belongs to endpoints.metacat, else "" and the reason.
    std::string usable_token(std::string *why) const;

    Config config_;
    bool default_token_file_ = false;    // metacat.token_file not set
    TokenManager &tokens_;
};

// ------------------------------------------------------------ AmSC metadata

namespace amsc {

// Characters MetaCat accepts in file names (a-z A-Z 0-9 - . _ /).
FDP_API bool name_ok(const std::string &name);
FDP_API std::string fix_name(const std::string &name);   // invalid characters -> '_'

enum class BadNames { Abort, Ignore, Fix };

struct GenerateOptions {
    std::string namespace_name;
    std::string dataset;
    std::string extension;          // only files ending with this (e.g. ".h5"); empty = all
    std::string description;        // AmSC.common.description; default "This is a file from the <ds> dataset"
    int nsubdirs = 0;               // include the last N directories in the MetaCat name
    BadNames bad_names = BadNames::Abort;
    bool recursive = true;
    bool sha256 = true;             // remote: stream files to compute sha256 (else adler32 only)
    std::string remote_path;        // local: storage path the local directory corresponds to
    std::function<bool(const std::string &file, int index, int total)> progress;
};

struct GenerateResult {
    std::string files_json;                // array ready for MetaCat::declare_files
    int count = 0;
    std::vector<std::string> skipped;      // ignored because of bad names
    std::vector<std::string> renamed;      // "old -> new" with BadNames::Fix
    std::vector<std::string> bad;          // offending names (BadNames::Abort: nothing generated)
};

// Metadata for files in a local directory (sha256 computed locally).
// Locations are derived from opts.remote_path, or from the directory path if
// it lies under the configured base path (/amsc/...).
FDP_API GenerateResult generate_local(const Config &config, const std::string &dir, const GenerateOptions &opts);

// Metadata for files already on FDP (listed over WebDAV).
FDP_API GenerateResult generate_remote(Client &client, const std::string &remote_dir, const GenerateOptions &opts);

// Metadata for a selection of remote files and directories (the GUIs'
// "Declare to MetaCat"): directories are listed (recursively unless
// opts.recursive is false); selected files are described on their own, so
// unselected siblings are neither name-checked nor read for sha256.
// Repeated paths, and files or subdirectories inside a selected directory,
// are described once.  Names are relative to the listed directory; for a
// selected file they are its file name plus opts.nsubdirs directories above
// it (r1/x.root), as for files found in a listed directory.
FDP_API GenerateResult generate_remote_selection(Client &client, const std::vector<std::string> &paths,
                                                 const GenerateOptions &opts);

// Dataset-level metadata with the AmSC required fields.
FDP_API std::string dataset_metadata(const Config &config, const std::string &dataset,
                                     const std::string &description, const std::string &remote_dir);

struct Problem {
    std::string item;       // file name or "dataset"
    std::string message;
    bool fatal = true;      // false: warning (e.g. namespace contains "test")
};

// Check files (array JSON) and optional dataset metadata (object JSON) for
// MetaCat and AmSC catalog requirements.
FDP_API std::vector<Problem> validate(const std::string &namespace_name, const std::string &files_json,
                                      const std::string &dataset_metadata_json = "");

}  // namespace amsc

}  // namespace fdp
