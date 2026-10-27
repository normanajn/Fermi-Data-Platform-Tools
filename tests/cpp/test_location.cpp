// test_location.cpp - remote path and URL parsing.
#include <fdp/error.hpp>
#include <fdp/globus.hpp>
#include <fdp/storage.hpp>
#include <fdp/tpc.hpp>

#include "core/http.hpp"

#include <cppunit/extensions/HelperMacros.h>

using namespace fdp;

class LocationTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(LocationTest);
    CPPUNIT_TEST(bare_paths);
    CPPUNIT_TEST(working_directory);
    CPPUNIT_TEST(origins);
    CPPUNIT_TEST(urls);
    CPPUNIT_TEST(encoding);
    CPPUNIT_TEST(navigation);
    CPPUNIT_TEST(globus);
    CPPUNIT_TEST(perf_markers);
    CPPUNIT_TEST_SUITE_END();

public:
    void bare_paths() {
        Config c;
        Location l = Location::parse("/amsc/public//dune/./x/../y/", c);
        CPPUNIT_ASSERT(l.protocol == Protocol::WebDAV);
        CPPUNIT_ASSERT_EQUAL(std::string("https://amsc.fnal.gov:2880"), l.server);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/dune/y"), l.path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/dune"), Location::parse("public/dune", c).path);
        c.default_protocol = "xrootd";
        Location x = Location::parse("/amsc/public", c);
        CPPUNIT_ASSERT(x.protocol == Protocol::XRootD);
        CPPUNIT_ASSERT_EQUAL(std::string("root://amsc.fnal.gov//amsc/public"), x.url());
        CPPUNIT_ASSERT_THROW(Location::parse("", c), Error);
    }

    void working_directory() {
        Config c;
        c.cwd = "/amsc/dune/scratch";
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/dune/scratch/a.h5"), Location::parse("a.h5", c).path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/dune/scratch"), Location::parse(".", c).path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/dune/x"), Location::parse("../x", c).path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public"), Location::parse("/amsc/public", c).path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/b"),
                             Location::parse("https://amsc.fnal.gov:2880/amsc/public/b", c).path);
        c.cwd = "mu2e/data";   // relative cwd: under base_path
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/mu2e/data/f"), Location::parse("f", c).path);
        c.cwd.clear();
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc"), Location::parse(".", c).path);
        c.set("storage.cwd", "/amsc/nova");
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/nova"), c.get("storage.cwd"));
    }

    // Tokens are sent only to the configured endpoints (review H1): the origin
    // comparison must handle default ports, case and XRootD URLs.
    void origins() {
        using fdp::http::same_origin;
        CPPUNIT_ASSERT(same_origin("https://amsc.fnal.gov:2880/amsc/dune/x", "https://AMSC.fnal.gov:2880"));
        CPPUNIT_ASSERT(same_origin("https://h/x", "https://h:443"));
        CPPUNIT_ASSERT(!same_origin("http://amsc.fnal.gov:2880/x", "https://amsc.fnal.gov:2880"));   // cleartext
        CPPUNIT_ASSERT(!same_origin("https://other.host:2880/amsc", "https://amsc.fnal.gov:2880"));
        CPPUNIT_ASSERT(!same_origin("https://amsc.fnal.gov:2881/amsc", "https://amsc.fnal.gov:2880"));
        CPPUNIT_ASSERT(same_origin("root://amsc.fnal.gov/", "root://amsc.fnal.gov"));
        CPPUNIT_ASSERT(same_origin("root://amsc.fnal.gov:1094/", "root://amsc.fnal.gov"));
        CPPUNIT_ASSERT(!same_origin("root://other.host/", "root://amsc.fnal.gov"));
        CPPUNIT_ASSERT(!same_origin("roots://amsc.fnal.gov/", "root://amsc.fnal.gov"));
        CPPUNIT_ASSERT(!same_origin("not a url", "not a url"));
    }

    void urls() {
        Config c;
        Location a = Location::parse("https://amsc.fnal.gov:2880/amsc/public/a%20b?x=1", c);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/a b"), a.path);
        CPPUNIT_ASSERT_EQUAL(std::string("https://amsc.fnal.gov:2880"), a.server);
        Location d = Location::parse("davs://fndcadoor.fnal.gov:2880/pnfs/x", c);
        CPPUNIT_ASSERT_EQUAL(std::string("https://fndcadoor.fnal.gov:2880"), d.server);
        Location r = Location::parse("root://amsc.fnal.gov//amsc/public/f.h5", c);
        CPPUNIT_ASSERT(r.protocol == Protocol::XRootD);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/f.h5"), r.path);
        CPPUNIT_ASSERT(Location::looks_remote("roots://h/x"));
        CPPUNIT_ASSERT(!Location::looks_remote("/tmp/x"));
    }

    void encoding() {
        CPPUNIT_ASSERT_EQUAL(std::string("/a%20b/c%23d"), percent_encode_path("/a b/c#d"));
        CPPUNIT_ASSERT_EQUAL(std::string("/a b/c#d"), percent_decode("/a%20b/c%23d"));
        Config c;
        CPPUNIT_ASSERT_EQUAL(std::string("https://amsc.fnal.gov:2880/amsc/x%20y"), Location::parse("/amsc/x y", c).url());
    }

    void globus() {
        Config c;
        CPPUNIT_ASSERT_EQUAL(std::string("globus://73edb319-d876-4143-b5fc-5a47c61b0c02/amsc/public/x"),
                             globus_url(c, "fdp_public:/amsc/public/x"));
        CPPUNIT_ASSERT_EQUAL(std::string("globus://9d6d994a-6d04-11e5-ba46-22000b92c6ec/pscratch/a"),
                             globus_url(c, "9d6d994a-6d04-11e5-ba46-22000b92c6ec:pscratch/a"));
        CPPUNIT_ASSERT_EQUAL(std::string("globus://u/p"), globus_url(c, "globus://u/p"));
        CPPUNIT_ASSERT_THROW(globus_url(c, "nosuch:/x"), Error);
        GlobusAuth a(c);
        std::string s = a.scope_for({"fdp_public"});
        CPPUNIT_ASSERT_EQUAL(std::string("https://auth.globus.org/scopes/08da012c-6998-46f9-9375-a6985ebe3f2b/transfer"
                                         "[urn:globus:auth:scope:transfer.api.globus.org:all"
                                         "[https://auth.globus.org/scopes/73edb319-d876-4143-b5fc-5a47c61b0c02/data_access]]"),
                             s);
        auto r1 = a.start_login({}), r2 = a.start_login({});
        CPPUNIT_ASSERT(r1.verifier != r2.verifier && r1.verifier.size() >= 43);
        CPPUNIT_ASSERT(r1.url.find("code_challenge_method=S256") != std::string::npos);
    }

    void perf_markers() {
        std::string st;
        std::string text = "Perf Marker\n Timestamp: 1\n Stripe Bytes Transferred: 1048576\nEnd\n"
                           "Perf Marker\n Stripe Bytes Transferred: 2097152\nEnd\nsuccess: Created\n";
        CPPUNIT_ASSERT_EQUAL(std::int64_t(2097152), parse_perf_markers(text, st));
        CPPUNIT_ASSERT_EQUAL(std::string("success: Created"), st);
        st.clear();
        parse_perf_markers("failure: 500 boom\n", st);
        CPPUNIT_ASSERT_EQUAL(std::string("failure: 500 boom"), st);
    }

    void navigation() {
        Config c;
        Location l = Location::parse("/amsc/dune/a", c);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/dune"), l.parent().path);
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/dune/a/b/c"), l.child("b/c").path);
        CPPUNIT_ASSERT_EQUAL(std::string("a"), l.name());
        CPPUNIT_ASSERT_EQUAL(std::string("/"), Location::parse("/amsc", c).parent().parent().path);
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(LocationTest);
