// test_config.cpp - configuration layering.
#include <fdp/config.hpp>
#include <fdp/error.hpp>

#include "test_util.hpp"

#include <cppunit/extensions/HelperMacros.h>

#include <cstdio>
#include <fstream>

using namespace fdp;

class ConfigTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(ConfigTest);
    CPPUNIT_TEST(defaults);
    CPPUNIT_TEST(set_get);
    CPPUNIT_TEST(bad_values);
    CPPUNIT_TEST(yaml);
    CPPUNIT_TEST(roles_fallback);
    CPPUNIT_TEST(env_file_and_environment_precedence);
    CPPUNIT_TEST(yaml_roundtrip);
    CPPUNIT_TEST(role_issuers);
    CPPUNIT_TEST_SUITE_END();

public:
    void defaults() {
        Config c = Config::defaults();
        CPPUNIT_ASSERT_EQUAL(std::string("https://amsc.fnal.gov:2880"), c.webdav_url);
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), c.issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("htvaultprod.fnal.gov"), c.vault);
        CPPUNIT_ASSERT_EQUAL(std::string("amscana"), c.roles_for("amsc").read);
    }

    void set_get() {
        Config c;
        c.set("endpoints.webdav", "https://example:2880");
        c.set("transfer.parallel", "8");
        c.set("transfer.verify_checksum", "no");
        c.set("roles.dune.write", "duneprod");
        c.set("globus.collections.nersc", "9d6d994a-6d04-11e5-ba46-22000b92c6ec");
        CPPUNIT_ASSERT_EQUAL(std::string("https://example:2880"), c.get("endpoints.webdav"));
        CPPUNIT_ASSERT_EQUAL(8, c.parallel);
        CPPUNIT_ASSERT(!c.verify_checksum);
        CPPUNIT_ASSERT_EQUAL(std::string("duneprod"), c.get("roles.dune.write"));
        CPPUNIT_ASSERT_EQUAL(std::string("duneread"), c.get("roles.dune.read"));
        CPPUNIT_ASSERT_EQUAL(std::string("9d6d994a-6d04-11e5-ba46-22000b92c6ec"), c.get("globus.collections.nersc"));
    }

    void bad_values() {
        Config c;
        CPPUNIT_ASSERT_THROW(c.set("no.such.key", "x"), Error);
        CPPUNIT_ASSERT_THROW(c.set("transfer.parallel", "four"), Error);
        CPPUNIT_ASSERT_THROW(c.set("transfer.verify_checksum", "maybe"), Error);
        CPPUNIT_ASSERT_THROW(c.set("storage.default_protocol", "ftp"), Error);
    }

    void yaml() {
        Config c;
        c.apply_yaml_string(
            "endpoints:\n  metacat: https://m/app\n"
            "token:\n  min_lifetime: 120\n  role: \"\"\n"
            "roles:\n  icarus: {read: icarusana, write: icaruspro}\n");
        CPPUNIT_ASSERT_EQUAL(std::string("https://m/app"), c.metacat_url);
        CPPUNIT_ASSERT_EQUAL(120L, c.min_lifetime);
        CPPUNIT_ASSERT_EQUAL(std::string("icaruspro"), c.roles_for("icarus").write);
        CPPUNIT_ASSERT_THROW(c.apply_yaml_string("transfer: [1, 2]\n"), Error);
    }

    void roles_fallback() {
        Config c;
        CPPUNIT_ASSERT_EQUAL(std::string("sbndread"), c.roles_for("sbnd").read);
        CPPUNIT_ASSERT_EQUAL(std::string("sbndwrite"), c.roles_for("sbnd").write);
    }

    void env_file_and_environment_precedence() {
        std::string yaml = std::string(FDP_TEST_DATA) + "/../../build-test-config.yaml";
        std::string envf = std::string(FDP_TEST_DATA) + "/../../build-test.env";
        {
            std::ofstream y(yaml);
            y << "transfer:\n  parallel: 2\n  retries: 7\n  timeout: 99\n";
            std::ofstream e(envf);
            e << "# comment\nexport FDP_TRANSFER_PARALLEL=5\nFDP_TRANSFER_RETRIES='6'\nOTHER=1\n"
                 "FDP_ENDPOINTS_METACAT_AUTH=https://auth.example/x\nFDP_ROLES_EDGE_AI_READ=edgeread\n";
        }
        fdptest::set_env("FDP_TRANSFER_PARALLEL", "9");
        Config c = Config::load(yaml, envf);
        fdptest::set_env("FDP_TRANSFER_PARALLEL", nullptr);
        std::remove(yaml.c_str());
        std::remove(envf.c_str());
        CPPUNIT_ASSERT_EQUAL(9, c.parallel);      // environment beats .env
        CPPUNIT_ASSERT_EQUAL(6, c.retries);       // .env beats YAML
        CPPUNIT_ASSERT_EQUAL(99L, c.timeout);     // YAML beats default
        CPPUNIT_ASSERT_EQUAL(std::string("https://auth.example/x"), c.metacat_auth_url);
        CPPUNIT_ASSERT_EQUAL(std::string("edgeread"), c.roles_for("edge_ai").read);
        CPPUNIT_ASSERT_EQUAL(size_t(2), c.sources.size());
    }

    void role_issuers() {
        Config c;
        // Unset: inherits token.issuer (also when token.issuer changes later).
        CPPUNIT_ASSERT_EQUAL(std::string(""), c.roles["nova"].issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), c.roles_for("nova").issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), c.roles_for("unlisted").issuer);
        c.set("token.issuer", "fdp");
        CPPUNIT_ASSERT_EQUAL(std::string("fdp"), c.get("roles.nova.issuer"));
        c.apply_yaml_string("roles:\n  nova: {read: novaread, write: novawrite, issuer: amsc}\n"
                            "  novaexp: {read: novaread, issuer: nova}\n");
        CPPUNIT_ASSERT_EQUAL(std::string("amsc"), c.roles_for("nova").issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("nova"), c.roles_for("novaexp").issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("novaexpwrite"), c.roles_for("novaexp").write);
        fdptest::set_env("FDP_ROLES_MU2E_ISSUER", "mu2e");
        c.apply_environment();
        fdptest::set_env("FDP_ROLES_MU2E_ISSUER", nullptr);
        CPPUNIT_ASSERT_EQUAL(std::string("mu2e"), c.roles_for("mu2e").issuer);
        CPPUNIT_ASSERT_EQUAL(std::string("mu2eread"), c.roles_for("mu2e").read);
        // ':' separates ISSUER:ROLE, so it cannot be part of either name.
        CPPUNIT_ASSERT_THROW(c.set("roles.nova.issuer", "a:b"), Error);
        CPPUNIT_ASSERT_THROW(c.set("roles.nova.read", "x:y"), Error);
        // Round trip keeps explicit issuers and leaves inherited ones unset.
        Config b;
        b.apply_yaml_string(c.to_yaml());
        CPPUNIT_ASSERT_EQUAL(std::string("nova"), b.roles["novaexp"].issuer);
        CPPUNIT_ASSERT_EQUAL(std::string(""), b.roles["dune"].issuer);
        CPPUNIT_ASSERT(c.to_yaml().find("dune: {read: duneread, write: dunewrite}") != std::string::npos);
    }

    void yaml_roundtrip() {
        Config a;
        a.set("roles.icarus.read", "icarusana");
        a.set("transfer.parallel", "3");
        Config b;
        b.apply_yaml_string(a.to_yaml());
        CPPUNIT_ASSERT_EQUAL(3, b.parallel);
        CPPUNIT_ASSERT_EQUAL(std::string("icarusana"), b.roles_for("icarus").read);
        CPPUNIT_ASSERT_EQUAL(a.webdav_url, b.webdav_url);
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(ConfigTest);
