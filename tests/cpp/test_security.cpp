// test_security.cpp - internals behind the security fixes (issues #11, #12, #16).
#include "core/bearer_env.hpp"
#include "core/http.hpp"
#include "storage/backends.hpp"
#include "test_util.hpp"

#include <cppunit/extensions/HelperMacros.h>

#include <cstdlib>
#include <string>

using namespace fdp;

class SecurityTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(SecurityTest);
    CPPUNIT_TEST(trace_redaction);
    CPPUNIT_TEST(direct_child);
    CPPUNIT_TEST(bearer_environment);
    CPPUNIT_TEST_SUITE_END();

public:
    void trace_redaction() {
        const std::vector<std::string> req = {"Authorization: Bearer s3cr3t-value", "Accept: text/json"};
        auto gone = [&](const std::string &line) {
            std::string out = http::redact_trace(line, req);
            CPPUNIT_ASSERT_MESSAGE(out, out.find("s3cr3t") == std::string::npos);
        };
        gone("Authorization: Bearer s3cr3t-value\r\n");
        gone("[HTTP/2] [1] [authorization: Bearer s3cr3t-value]\n");
        gone("h2h3 [x-authentication-token: s3cr3t-other]\n");
        gone("Added cookie sid=\"s3cr3t-cookie\" for domain x\n");
        gone("TransferHeaderAuthorization: Bearer s3cr3t-tpc\r\n");
        gone("a format nobody has seen: s3cr3t-value s3cr3t-value\n");   // by value
        CPPUNIT_ASSERT_EQUAL(std::string("Accept: text/json\r\nHost: x\r\n"),
                             http::redact_trace("Accept: text/json\r\nHost: x\r\n", req));
        // a value contained in the mask itself must not loop
        http::redact_trace("x redacted y\n", {"Cookie: redacted"});
    }

    void direct_child() {
        CPPUNIT_ASSERT(is_direct_child("/a/b", "/a"));
        CPPUNIT_ASSERT(is_direct_child("/a", "/"));
        for (const char *p : {"/a", "/", "/ab", "/a/b/c", "/b/a", "/a/"}) CPPUNIT_ASSERT(!is_direct_child(p, "/a"));
    }

    void bearer_environment() {
        auto env = [](const char *n) { const char *v = std::getenv(n); return std::string(v ? v : ""); };
        fdptest::set_env("BEARER_TOKEN", "user-token");
        fdptest::set_env("BEARER_TOKEN_FILE", nullptr);
        bearer_env::select_file("/tmp/role-a");
        // ztn looks at BEARER_TOKEN first: it must not hide the chosen file.
        CPPUNIT_ASSERT_EQUAL(std::string(), env("BEARER_TOKEN"));
        CPPUNIT_ASSERT_EQUAL(std::string("/tmp/role-a"), env("BEARER_TOKEN_FILE"));
        bearer_env::select_file("/tmp/role-b");
        CPPUNIT_ASSERT_EQUAL(std::string("user-token"), bearer_env::user_value("BEARER_TOKEN"));
        CPPUNIT_ASSERT_EQUAL(std::string(), bearer_env::user_value("BEARER_TOKEN_FILE"));
        bearer_env::select_user();
        CPPUNIT_ASSERT_EQUAL(std::string("user-token"), env("BEARER_TOKEN"));
        CPPUNIT_ASSERT_EQUAL(std::string(), env("BEARER_TOKEN_FILE"));
        fdptest::set_env("BEARER_TOKEN", nullptr);
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(SecurityTest);
