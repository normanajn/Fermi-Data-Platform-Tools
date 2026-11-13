// test_token.cpp - JWT decoding, scope checks and role resolution.
#include <fdp/error.hpp>
#include <fdp/token.hpp>

#include "test_util.hpp"

#include <cppunit/extensions/HelperMacros.h>

#include <ctime>
#include <filesystem>
#include <fstream>

#if !defined(_WIN32)
#  include <unistd.h>
#endif

using namespace fdp;

class TokenTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(TokenTest);
    CPPUNIT_TEST(decode);
    CPPUNIT_TEST(not_a_jwt);
    CPPUNIT_TEST(scopes);
    CPPUNIT_TEST(role_resolution);
    CPPUNIT_TEST(forced_role);
    CPPUNIT_TEST(token_files);
    CPPUNIT_TEST(role_inference);
    CPPUNIT_TEST(discovery);
    CPPUNIT_TEST(issuer_specs);
    CPPUNIT_TEST(same_role_two_issuers);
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

    void role_inference() {
        TokenInfo t;
        t.groups = {"/amsc/novaendwrite", "/amsc"};
        CPPUNIT_ASSERT_EQUAL(std::string("novaendwrite"), infer_role(t, "amsc"));
        t.groups = {"/amsc"};
        CPPUNIT_ASSERT_EQUAL(std::string(""), infer_role(t, "amsc"));        // issuer default role
        t.groups = {"/dune", "/dune/production"};
        CPPUNIT_ASSERT_EQUAL(std::string("production"), infer_role(t, "amsc"));   // other issuer: 2-level group
        CPPUNIT_ASSERT_EQUAL(std::string("dune"), infer_issuer_alias(t, "amsc"));
        t.groups = {"/amsc/novaendwrite", "/amsc"};
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), infer_issuer_alias(t, "amsc"));
        t.groups = {"/amsc"};
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), infer_issuer_alias(t, "amsc"));    // issuer default role
        t.groups = {"/other"};
        CPPUNIT_ASSERT_EQUAL(std::string("other"), infer_issuer_alias(t, "amsc"));
        t.groups = {};
        CPPUNIT_ASSERT_EQUAL(std::string(""), infer_issuer_alias(t, "amsc"));
    }

    void discovery() {
#if !defined(_WIN32)
        namespace fs = std::filesystem;
        fs::path dir = fs::temp_directory_path() / ("fdp-discover-" + std::to_string(::getpid()));
        fs::remove_all(dir);
        fs::create_directories(dir);
        std::string uid = std::to_string(::getuid());
        long exp = static_cast<long>(std::time(nullptr)) + 7200;
        auto jwt = [&](const std::string &scope, const std::string &groups) {
            return fdptest::make_jwt("{\"sub\":\"u\",\"iss\":\"https://cilogon.org/fermilab\",\"scope\":\"" + scope +
                                     "\",\"wlcg.groups\":" + groups + ",\"exp\":" + std::to_string(exp) + "}");
        };
        auto put = [&](const std::string &name, const std::string &text) {
            std::ofstream(dir / name) << text << "\n";
        };
        put("fdp_bt_u" + uid + "_amsc_duneread", jwt("storage.read:/amsc/dune", "[\"/amsc/duneread\",\"/amsc\"]"));
        put("bt_u" + uid, jwt("storage.read:/amsc/novaend storage.modify:/amsc/novaend",
                              "[\"/amsc/novaendwrite\",\"/amsc\"]"));
        put("bt_u" + uid + "x", jwt("storage.read:/amsc/x", "[\"/amsc/xread\"]"));   // other uid prefix: ignored
        put("bt_u" + uid + "-junk", "not a token");                                   // not a JWT: ignored

        Config c;
        c.token_dir = dir.string();
        c.honor_env_token = false;
        TokenManager tm(c);
        auto found = tm.discover();
        CPPUNIT_ASSERT_EQUAL(size_t(2), found.size());
        CPPUNIT_ASSERT_EQUAL(std::string("duneread"), found[0].role);
        CPPUNIT_ASSERT_EQUAL(std::string("novaendwrite"), found[1].role);
        CPPUNIT_ASSERT(found[1].to_json().find("\"role\":\"novaendwrite\"") != std::string::npos);

        // A plain htgettoken output counts as the role's cached token ...
        auto cached = tm.cached(tm.spec("novaendwrite"));
        CPPUNIT_ASSERT(cached && cached->source == (dir / ("bt_u" + uid)).string());
        // ... and serves reads where the map guesses novaendread (no htgettoken run).
        tm.set_login_mode(false, false, false);
        auto t = tm.for_path("/amsc/novaend/file", Access::Read);
        CPPUNIT_ASSERT(t && t->role == "novaendwrite");
        CPPUNIT_ASSERT_THROW(tm.for_path("/amsc/mu2e/file", Access::Read), Error);   // nothing covers mu2e

        // choose(): the same decision with the reason, never fetching.
        auto ch = tm.choose("/amsc/novaend/file", Access::Read);
        CPPUNIT_ASSERT_EQUAL(std::string("scope"), ch.reason);
        CPPUNIT_ASSERT_EQUAL(std::string("novaendread"), ch.role);
        CPPUNIT_ASSERT(ch.token && ch.token->role == "novaendwrite" && ch.covers);
        CPPUNIT_ASSERT(ch.summary().find("amsc:novaendwrite") == 0);
        CPPUNIT_ASSERT_EQUAL(std::string("mapped"), tm.choose("/amsc/dune/f", Access::Read).reason);
        CPPUNIT_ASSERT_EQUAL(std::string("mapped"), tm.choose("/amsc/novaend/f", Access::Write).reason);
        CPPUNIT_ASSERT_EQUAL(std::string("anonymous"), tm.choose("/amsc/public/f", Access::Read).reason);
        CPPUNIT_ASSERT_EQUAL(std::string("missing"), tm.choose("/amsc/mu2e/f", Access::Read).reason);
        tm.set_login_mode(false, false, true);
        CPPUNIT_ASSERT_EQUAL(std::string("fetch"), tm.choose("/amsc/mu2e/f", Access::Read).reason);
        CPPUNIT_ASSERT(tm.choose("/amsc/mu2e/f", Access::Read).to_json().find("\"token\":null") != std::string::npos);
        fs::remove_all(dir);
#endif
    }

    void issuer_specs() {
        Config c;
        TokenManager tm(c);
        // ISSUER:ROLE, with the empty halves defaulted.
        CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), tm.spec("nova:novaread").str());
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), tm.spec(":novaread").str());
        CPPUNIT_ASSERT_EQUAL(std::string("nova:"), tm.spec("nova:").str());
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:"), tm.spec("").str());
        // Bare roles: the roles map's issuer, else token.issuer.
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), tm.spec("novaread").str());
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:icarusread"), tm.spec("icarusread").str());
        c.set("roles.nova.issuer", "nova");
        TokenManager tn(c);
        CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), tn.spec("novaread").str());
        CPPUNIT_ASSERT_EQUAL(std::string("nova:novawrite"), tn.spec_for("/amsc/nova/x", Access::Write).str());
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:dunewrite"), tn.spec_for("/amsc/dune/x", Access::Write).str());
        CPPUNIT_ASSERT_EQUAL(std::string("novawrite"), tn.role_for("/amsc/nova/x", Access::Write));
        CPPUNIT_ASSERT_EQUAL(std::string(""), tn.spec_for("/amsc/public/nova/x", Access::Read).role);
        CPPUNIT_ASSERT((tn.issuers() == std::vector<std::string>{"amsc", "nova"}));
        // One file per (issuer, role).
        CPPUNIT_ASSERT(tn.token_file({"amsc", "novaread"}) != tn.token_file({"nova", "novaread"}));
        CPPUNIT_ASSERT(tn.token_file(tn.spec("novaread")).find("_nova_novaread") != std::string::npos);
        // The same role listed under two issuers: a bare name is ambiguous.
        c.set("roles.novafdp.read", "novaread");
        c.set("roles.novafdp.issuer", "amsc");
        TokenManager ta(c);
        CPPUNIT_ASSERT_THROW(ta.spec("novaread"), Error);
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), ta.spec("amsc:novaread").str());
        CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), ta.spec_for("/amsc/nova/x", Access::Read).str());
        CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), ta.spec_for("/amsc/novafdp/x", Access::Read).str());
        // A forced role is parsed the same way.
        c.role = "nova:production";
        TokenManager tf(c);
        CPPUNIT_ASSERT_EQUAL(std::string("nova:production"), tf.spec_for("/amsc/dune/x", Access::Read).str());
    }

    // amsc:novaread (the FDP role) and nova:novaread (the experiment's issuer)
    // are different tokens that share a role name.  Neither may stand in for
    // the other, by file name, by wlcg.groups, or through the scope fallback.
    void same_role_two_issuers() {
#if !defined(_WIN32)
        namespace fs = std::filesystem;
        fs::path dir = fs::temp_directory_path() / ("fdp-issuers-" + std::to_string(::getpid()));
        fs::remove_all(dir);
        fs::create_directories(dir);
        std::string uid = std::to_string(::getuid());
        long exp = static_cast<long>(std::time(nullptr)) + 7200;
        auto jwt = [&](const std::string &iss, const std::string &scope, const std::string &groups) {
            return fdptest::make_jwt("{\"sub\":\"u\",\"iss\":\"https://cilogon.org/" + iss + "\",\"scope\":\"" +
                                     scope + "\",\"wlcg.groups\":" + groups + ",\"exp\":" + std::to_string(exp) + "}");
        };
        auto put = [&](const std::string &name, const std::string &text) { std::ofstream(dir / name) << text << "\n"; };
        std::string amsc_file = (dir / ("fdp_bt_u" + uid + "_amsc_novaread")).string();
        std::string nova_file = (dir / ("bt_u" + uid + "-nova")).string();
        // The experiment issuer's token: storage.read:/ relative to its own
        // storage, which would "cover" any /amsc path if issuers were mixed.
        put("bt_u" + uid + "-nova", jwt("nova", "storage.read:/", "[\"/nova\",\"/nova/novaread\"]"));

        Config c;
        c.token_dir = dir.string();
        c.honor_env_token = false;
        c.set("roles.nova.issuer", "amsc");
        {
            TokenManager tm(c);
            tm.set_login_mode(false, false, false);
            auto found = tm.discover();
            CPPUNIT_ASSERT_EQUAL(size_t(1), found.size());
            CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), found[0].ref());
            // Only the nova-issuer token exists: amsc:novaread is missing, not
            // satisfied by the other issuer's same-named role or its scopes.
            CPPUNIT_ASSERT(!tm.cached({"amsc", "novaread"}).has_value());
            auto ch = tm.choose("/amsc/nova/f", Access::Read);
            CPPUNIT_ASSERT_EQUAL(std::string("missing"), ch.reason);
            CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), ch.ref());
            CPPUNIT_ASSERT(ch.summary().find("amsc:novaread") != std::string::npos);
            CPPUNIT_ASSERT(ch.to_json().find("\"issuer\":\"amsc\"") != std::string::npos);
            CPPUNIT_ASSERT_EQUAL(nova_file, tm.cached({"nova", "novaread"})->source);
        }
        put("fdp_bt_u" + uid + "_amsc_novaread",
            jwt("amsc", "storage.read:/amsc/nova", "[\"/amsc/novaread\",\"/amsc\"]"));
        {
            TokenManager tm(c);
            tm.set_login_mode(false, false, false);
            auto found = tm.discover();
            CPPUNIT_ASSERT_EQUAL(size_t(2), found.size());   // same role, sorted by issuer
            CPPUNIT_ASSERT_EQUAL(std::string("amsc:novaread"), found[0].ref());
            CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), found[1].ref());
            CPPUNIT_ASSERT_EQUAL(amsc_file, tm.cached(tm.spec("novaread"))->source);
            CPPUNIT_ASSERT_EQUAL(nova_file, tm.cached(tm.spec("nova:novaread"))->source);
            auto ch = tm.choose("/amsc/nova/f", Access::Read);
            CPPUNIT_ASSERT_EQUAL(std::string("mapped"), ch.reason);
            CPPUNIT_ASSERT_EQUAL(amsc_file, ch.token->source);
            CPPUNIT_ASSERT(ch.summary().find("amsc:novaread,") == 0);
        }
        // Point the project at the experiment issuer: now its token is used.
        c.set("roles.nova.issuer", "nova");
        {
            TokenManager tm(c);
            tm.set_login_mode(false, false, false);
            auto ch = tm.choose("/amsc/nova/f", Access::Read);
            CPPUNIT_ASSERT_EQUAL(std::string("nova:novaread"), ch.ref());
            CPPUNIT_ASSERT_EQUAL(nova_file, ch.token->source);
        }
        // fdp_bt_* names with an issuer containing '_' parse by the known issuers.
        c.set("roles.sbnd.issuer", "fermi_lab");
        put("fdp_bt_u" + uid + "_fermi_lab_sbndread", jwt("fermilab", "storage.read:/sbnd", "[\"/fermilab\"]"));
        {
            TokenManager tm(c);
            bool seen = false;
            for (const auto &t : tm.discover())
                if (t.ref() == "fermi_lab:sbndread") seen = true;
            CPPUNIT_ASSERT(seen);
        }
        fs::remove_all(dir);
#endif
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(TokenTest);
