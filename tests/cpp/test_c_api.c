/* test_c_api.c - exercise the C ABI without network access. */
#include <fdp/fdp_c.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

int main(void) {
    char *err = NULL, *out = NULL;
    CHECK(strlen(fdp_version()) > 0);
    CHECK(strcmp(fdp_error_name(FDP_E_AUTH), "auth") == 0);

    fdp_client *c = fdp_client_new("", NULL, &err);
    CHECK(c != NULL);
    if (!c) {
        fprintf(stderr, "%s\n", err ? err : "?");
        return 1;
    }

    CHECK(fdp_config_set(c, "transfer.parallel", "6", &err) == FDP_OK);
    CHECK(fdp_config_get(c, "transfer.parallel", &out, &err) == FDP_OK && strcmp(out, "6") == 0);
    fdp_free(out);

    CHECK(fdp_config_set(c, "no.such.key", "1", &err) == FDP_E_CONFIG);
    CHECK(err && strstr(err, "unknown configuration key"));
    fdp_free(err);
    err = NULL;

    CHECK(fdp_role_for(c, "/amsc/dune/x", 1, &out, &err) == FDP_OK && strcmp(out, "dunewrite") == 0);
    fdp_free(out);
    CHECK(fdp_role_for(c, "/amsc/public/x", 0, &out, &err) == FDP_OK && strcmp(out, "") == 0);
    fdp_free(out);
    CHECK(fdp_token_for(c, "/amsc/public/x", 0, &out, &err) == FDP_OK && strstr(out, "\"reason\":\"anonymous\""));
    fdp_free(out);
    CHECK(fdp_token_for(c, "/amsc/dune/x", 1, &out, &err) == FDP_OK && strstr(out, "\"role\":\"dunewrite\""));
    fdp_free(out);

    CHECK(fdp_metacat(c, "validate",
                      "{\"namespace\":\"ns\",\"files\":[{\"name\":\"a b\",\"size\":1,\"metadata\":{}}]}", &out,
                      &err) == FDP_OK);
    CHECK(out && strstr(out, "characters outside"));
    fdp_free(out);

    CHECK(fdp_metacat(c, "nonsense", "{}", &out, &err) == FDP_E_USAGE);
    fdp_free(err);
    err = NULL;

    /* Unreachable server -> network error, not a crash.  Port 9 is discard:
       usually nothing listens and the connection is refused at once, but
       Windows' Simple TCP/IP Services accepts and silently swallows, so cap
       the timeouts rather than waiting out transfer.timeout (600s). */
    CHECK(fdp_config_set(c, "endpoints.webdav", "http://127.0.0.1:9", &err) == FDP_OK);
    CHECK(fdp_config_set(c, "transfer.retries", "0", &err) == FDP_OK);
    CHECK(fdp_config_set(c, "transfer.connect_timeout", "2", &err) == FDP_OK);
    CHECK(fdp_config_set(c, "transfer.timeout", "5", &err) == FDP_OK);
    CHECK(fdp_list(c, "/amsc/public", 0, &out, &err) == FDP_E_NETWORK);
    fdp_free(err);
    err = NULL;
    CHECK(fdp_walk(c, "/amsc/public", 2, &out, &err) == FDP_E_NETWORK);
    fdp_free(err);

    CHECK(fdp_config_yaml(c, &out, NULL) == FDP_OK && strstr(out, "127.0.0.1:9"));
    fdp_free(out);

    fdp_client_free(c);
    if (failures) fprintf(stderr, "%d failure(s)\n", failures);
    else printf("C API tests OK\n");
    return failures ? 1 : 0;
}
