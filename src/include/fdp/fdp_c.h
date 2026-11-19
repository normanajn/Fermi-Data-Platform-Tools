/* fdp_c.h - stable C ABI for libfdp (used by the Swift app and other FFI users).
 *
 * Conventions
 *   - Functions return 0 on success or an fdp error code (see FDP_E_*).
 *   - Out-parameters of type char** receive malloc'd UTF-8 strings that the
 *     caller releases with fdp_free(); on failure *error (if non-NULL) gets
 *     a message.  Pass NULL for outputs you do not need.
 *   - Structured results and options are JSON text (see fdp_c(3)).
 *   - A client may be used from several threads at once.
 */
#ifndef FDP_C_H
#define FDP_C_H

#include <stddef.h>
#include <stdint.h>

#include <fdp/export.hpp>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FDP_OK = 0,
    FDP_E_GENERIC = 1,
    FDP_E_USAGE = 2,
    FDP_E_CONFIG = 3,
    FDP_E_AUTH = 4,
    FDP_E_NOT_FOUND = 5,
    FDP_E_EXISTS = 6,
    FDP_E_NETWORK = 7,
    FDP_E_SERVER = 8,
    FDP_E_CHECKSUM = 9,
    FDP_E_CANCELLED = 10,
    FDP_E_UNSUPPORTED = 11,
    FDP_E_PARTIAL = 12
};

typedef struct fdp_client fdp_client;

/* Progress of a transfer; return 0 to cancel, non-zero to continue.
 * Called from worker threads. */
typedef int (*fdp_progress_fn)(void *user, const char *source, const char *destination, int64_t bytes_done,
                               int64_t bytes_total, int file_index, int file_count);

/* One line of htgettoken output (login URLs, prompts).  Called from the
 * thread running the token request. */
typedef void (*fdp_line_fn)(void *user, const char *line);

FDP_API const char *fdp_version(void);
FDP_API const char *fdp_error_name(int code);
FDP_API void fdp_free(void *p);

/* Configuration file: NULL/"" for the standard search.  env_file likewise. */
FDP_API fdp_client *fdp_client_new(const char *config_path, const char *env_file, char **error);
FDP_API void fdp_client_free(fdp_client *client);

FDP_API int fdp_config_set(fdp_client *client, const char *key, const char *value, char **error);
FDP_API int fdp_config_get(fdp_client *client, const char *key, char **value, char **error);
FDP_API int fdp_config_yaml(fdp_client *client, char **yaml, char **error);
/* Write the current configuration to path (YAML). */
FDP_API int fdp_config_save(fdp_client *client, const char *path, char **error);

/* interactive: allow browser logins; headless: print the URL instead of
 * opening a browser (the URL arrives through the output callback). */
FDP_API void fdp_set_login_mode(fdp_client *client, int interactive, int headless);
FDP_API void fdp_set_output_callback(fdp_client *client, fdp_line_fn fn, void *user);

/* Storage.  Paths: /amsc/..., relative to /amsc, or https/davs/root URLs. */
FDP_API int fdp_list(fdp_client *client, const char *path, int recursive, char **json, char **error);
/* Depth-limited recursive listing (max_depth < 0: unlimited; 1: as fdp_list).
 * json: {"entries":[...pre-order...], "errors":{"<dir path>":"<message>",..}};
 * a subdirectory that cannot be listed goes to "errors", only a failure on
 * path itself returns an error code. */
FDP_API int fdp_walk(fdp_client *client, const char *path, int max_depth, char **json, char **error);
FDP_API int fdp_stat(fdp_client *client, const char *path, int with_checksum, char **json, char **error);
FDP_API int fdp_mkdir(fdp_client *client, const char *path, int parents, char **error);
FDP_API int fdp_remove(fdp_client *client, const char *path, int recursive, int dry_run, char **json, char **error);

/* options_json: {"recursive":bool, "skip_existing":bool, "replace":bool,
 * "resume":bool, "verify_checksum":bool, "dry_run":bool, "make_parents":bool,
 * "parallel":int}.  Result: TransferResult JSON ({"items":[...],"done":..}).
 * Returns FDP_E_PARTIAL if some items failed. */
FDP_API int fdp_get(fdp_client *client, const char *const *sources, size_t n_sources, const char *local_dest,
                    const char *options_json, fdp_progress_fn progress, void *user, char **json, char **error);
FDP_API int fdp_put(fdp_client *client, const char *const *sources, size_t n_sources, const char *remote_dest,
                    const char *options_json, fdp_progress_fn progress, void *user, char **json, char **error);

/* Tokens.  role "" = issuer default role. */
FDP_API int fdp_role_for(fdp_client *client, const char *path, int write, char **role, char **error);
/* Token that would be used for path (bare path or URL; the protocol decides
 * whether public reads go anonymously), without running htgettoken:
 * {"role":..,"reason":"anonymous|override|forced|mapped|scope|cached|fetch|missing",
 *  "covers":bool,"token":{..}|null}.  See TokenManager::choose. */
FDP_API int fdp_token_for(fdp_client *client, const char *path, int write, char **json, char **error);
FDP_API int fdp_token_status(fdp_client *client, const char *role, char **json, char **error);
FDP_API int fdp_token_get(fdp_client *client, const char *role, int force, char **json, char **error);
FDP_API int fdp_token_destroy(fdp_client *client, const char *role, char **error);
/* [{"project":..,"read":..,"write":..,"read_token":{..}|null,"write_token":{..}|null}] */
FDP_API int fdp_roles(fdp_client *client, char **json, char **error);
/* Every token on disk (TokenManager::discover): [{"role":..,"source":..,"scopes":[..],
 * "seconds_left":..,...}], sorted by role, longest lifetime first. */
FDP_API int fdp_tokens(fdp_client *client, char **json, char **error);

FDP_API int fdp_diagnostics(fdp_client *client, const char *path, char **json, char **error);

/* MetaCat and AmSC helpers: op name + JSON arguments -> JSON result.
 * ops: version, session, login, logout, namespaces, datasets, dataset,
 * dataset_files, file, query, find_by_path, create_namespace,
 * create_dataset, update_dataset, declare_files, update_file_meta,
 * generate, validate, dataset_metadata.  See fdp_c(3) for arguments. */
FDP_API int fdp_metacat(fdp_client *client, const char *op, const char *args_json, char **json, char **error);

/* Globus / AmSC data movement API.
 * ops: collections, health, start_login {collections:[..], domain},
 * finish_login {verifier, code}, whoami, logout, submit {source, destination,
 * label}, status {id}, cancel {id}.  source/destination: NAME:/path,
 * UUID:/path or globus:// URLs. */
FDP_API int fdp_globus(fdp_client *client, const char *op, const char *args_json, char **json, char **error);

#ifdef __cplusplus
}
#endif

#endif /* FDP_C_H */
