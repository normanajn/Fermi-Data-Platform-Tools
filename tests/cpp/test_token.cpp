// test_token.cpp - JWT decoding, scope checks and role resolution.
#include <fdp/error.hpp>
#include <fdp/token.hpp>

#include "test_util.hpp"

#include <cppunit/extensions/HelperMacros.h>

#include <ctime>

using namespace fdp;

class TokenTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(TokenTest);
    CPPUNIT_TEST(decode);
    CPPUNIT_TEST(not_a_jwt);
    CPPUNIT_TEST(scopes);
    CPPUNIT_TEST(role_resolution);
    CPPUNIT_TEST(forced_role);
    CPPUNIT_TEST(token_files);
    CPPUNIT_TEST_SUITE_END();

public:
    void decode() {
        long exp = static_cast<long>(std::time(nullptr)) + 3600;
        std::string jwt = fdptest::make_jwt(
            "{\"sub\":\"abc\",\"iss\":\"https://cilogon.org/amsc\",\"aud\":\"https://wlcg.cern.ch/jwt/v1/any\","
            "\"scope\":\"storage.read:/dune storage.create:/dune\",\"wlcg.groups\":[\"/amsc\",\"/amsc/dune\"],"
            "\"exp\":" + std::to_string(exp) + ",\"iat\":1}");
        TokenInfo t = decode_token(jwt + "\n");
        CPPUNIT_ASSERT_EQUAL(std::string("abc"), t.subject);
        CPPUNIT_ASSERT_EQUAL(size_t(2), t.scopes.size());
        CPPUNIT_ASSERT_EQUAL(size_t(2), t.groups.size());
        CPPUNIT_ASSERT_EQUAL(size_t(1), t.audience.size());
        CPPUNIT_ASSERT(t.seconds_left() > 3500 && t.seconds_left() <= 3600);
        CPPUNIT_ASSERT(!t.expired());
        CPPUNIT_ASSERT(t.to_json().find("\"seconds_left\"") != std::string::npos);
        CPPUNIT_ASSERT(t.to_json().find(jwt) == std::string::npos);   // never leak the raw token
    }

    void not_a_jwt() {
        CPPUNIT_ASSERT_THROW(decode_token("hello"), Error);
        CPPUNIT_ASSERT_THROW(decode_token("a.%%%.c"), Error);
    }

    void scopes() {
        TokenInfo t;
        t.scopes = {"storage.read:/dune", "storage.modify:/dune/scratch", "compute.read"};
        CPPUNIT_ASSERT(t.allows(Access::Read, "/amsc/dune/x", "/amsc"));      // relative to issuer base
        CPPUNIT_ASSERT(t.allows(Access::Read, "/amsc/dune", "/amsc"));
        CPPUNIT_ASSERT(!t.allows(Access::Read, "/amsc/dunex/x", "/amsc"));    // no prefix confusion
        CPPUNIT_ASSERT(!t.allows(Access::Read, "/amsc/mu2e/x", "/amsc"));
        CPPUNIT_ASSERT(t.allows(Access::Write, "/amsc/dune/scratch/a", "/amsc"));
        CPPUNIT_ASSERT(!t.allows(Access::Write, "/amsc/dune/other", "/amsc"));
        TokenInfo abs;
        abs.scopes = {"storage.read:/amsc/nova"};
        CPPUNIT_ASSERT(abs.allows(Access::Read, "/amsc/nova/f", "/amsc"));   // absolute scope path
        TokenInfo groups_only;
        groups_only.groups = {"/amsc"};
        CPPUNIT_ASSERT(groups_only.allows(Access::Write, "/amsc/x", "/amsc")); // server decides
        TokenInfo root;
        root.scopes = {"storage.read:/"};
        CPPUNIT_ASSERT(root.allows(Access::Read, "/amsc/anything", "/amsc"));
    }

    void role_resolution() {
        Config c;
        TokenManager tm(c);
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.role_for("/amsc/public/dune/x", Access::Read));
        CPPUNIT_ASSERT_EQUAL(std::string("dunewrite"), tm.role_for("/amsc/public/dune/x", Access::Write));
        CPPUNIT_ASSERT_EQUAL(std::string("duneread"), tm.role_for("/amsc/dune/x", Access::Read));
        CPPUNIT_ASSERT_EQUAL(std::string("dunewrite"), tm.role_for("/amsc/dune/x", Access::Write));
        CPPUNIT_ASSERT_EQUAL(std::string("amscana"), tm.role_for("/amsc/amsc/data", Access::Write));
        CPPUNIT_ASSERT_EQUAL(std::string("icarusread"), tm.role_for("/amsc/icarus", Access::Read));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.role_for("/amsc", Access::Read));
        CPPUNIT_ASSERT_THROW(tm.role_for("/amsc", Access::Write), Error);
        CPPUNIT_ASSERT_EQUAL(std::string("dune"), tm.project_of("/amsc/public/dune/a/b"));
        CPPUNIT_ASSERT_EQUAL(std::string("mu2e"), tm.project_of("/amsc/mu2e"));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.project_of("/pnfs/other"));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.project_of("/amsc/amsc.txt"));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.role_for("/amsc/amsc.txt", Access::Read));
        // xrootd: public reads still need a token
        CPPUNIT_ASSERT_EQUAL(std::string("duneread"), tm.role_for("/amsc/public/dune/x", Access::Read, false));
        CPPUNIT_ASSERT_EQUAL(std::string("amscana"), tm.role_for("/amsc/public", Access::Read, false));
    }

    void forced_role() {
        Config c;
        c.role = "amscana";
        TokenManager tm(c);
        CPPUNIT_ASSERT_EQUAL(std::string("amscana"), tm.role_for("/amsc/dune/x", Access::Write));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tm.role_for("/amsc/public/x", Access::Read));
    }

    void token_files() {
        Config c;
        c.token_dir = "/tmp/fdp-test-tokens";
        TokenManager tm(c);
        std::string a = tm.token_file(tm.spec("duneread"));
        std::string b = tm.token_file(tm.spec("dunewrite"));
        CPPUNIT_ASSERT(a != b);
        CPPUNIT_ASSERT(a.find("fdp-test-tokens") != std::string::npos);
        CPPUNIT_ASSERT(a.find("fdp_bt_u") != std::string::npos);
        CPPUNIT_ASSERT(a.find("_amsc_duneread") != std::string::npos);
        CPPUNIT_ASSERT(!tm.cached(tm.spec("nosuchrole")).has_value());
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(TokenTest);
