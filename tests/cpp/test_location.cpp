// test_location.cpp - remote path and URL parsing.
#include <fdp/error.hpp>
#include <fdp/storage.hpp>

#include <cppunit/extensions/HelperMacros.h>

using namespace fdp;

class LocationTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(LocationTest);
    CPPUNIT_TEST(bare_paths);
    CPPUNIT_TEST(urls);
    CPPUNIT_TEST(encoding);
    CPPUNIT_TEST(navigation);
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
