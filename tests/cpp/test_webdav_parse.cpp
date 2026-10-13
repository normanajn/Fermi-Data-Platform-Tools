// test_webdav_parse.cpp - PROPFIND multistatus parsing on captured dCache responses.
#include <fdp/error.hpp>

#include "storage/backends.hpp"
#include "test_util.hpp"

#include <cppunit/extensions/HelperMacros.h>

using namespace fdp;

class WebDavParseTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(WebDavParseTest);
    CPPUNIT_TEST(directory_listing);
    CPPUNIT_TEST(file_entries);
    CPPUNIT_TEST(other_prefixes_and_absolute_hrefs);
    CPPUNIT_TEST(malformed);
    CPPUNIT_TEST_SUITE_END();

public:
    void directory_listing() {
        auto e = parse_multistatus(fdptest::read_data("propfind_aoj.xml"));
        CPPUNIT_ASSERT_EQUAL(size_t(2), e.size());
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/treasure/aoj"), e[0].path);
        CPPUNIT_ASSERT(e[0].is_dir());
        CPPUNIT_ASSERT_EQUAL(std::string("data"), e[1].name);
        CPPUNIT_ASSERT(e[1].is_dir());
        CPPUNIT_ASSERT(e[1].mtime > 1700000000);
    }

    void file_entries() {
        auto e = parse_multistatus(fdptest::read_data("propfind_aoj_data.xml"));
        CPPUNIT_ASSERT(e.size() > 10);
        const Entry *b0 = nullptr;
        for (const auto &x : e)
            if (x.name == "RunG_batch0.h5") b0 = &x;
        CPPUNIT_ASSERT(b0);
        CPPUNIT_ASSERT(!b0->is_dir());
        CPPUNIT_ASSERT_EQUAL(std::int64_t(2379411451LL), b0->size);
        CPPUNIT_ASSERT_EQUAL(std::string("be111976"), b0->checksums.at("adler32"));
        CPPUNIT_ASSERT_EQUAL(std::string("/amsc/public/treasure/aoj/data/RunG_batch0.h5"), b0->path);
    }

    void other_prefixes_and_absolute_hrefs() {
        std::string xml =
            "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\">"
            "<D:response><D:href>https://h:2880/a/b%20c/</D:href><D:propstat><D:prop>"
            "<D:resourcetype><D:collection/></D:resourcetype></D:prop><D:status>HTTP/1.1 200 OK</D:status>"
            "</D:propstat></D:response>"
            "<D:response><D:href>/a/b%20c/f.txt</D:href><D:propstat><D:prop><D:getcontentlength>12</D:getcontentlength>"
            "<D:resourcetype/></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            "</D:multistatus>";
        auto e = parse_multistatus(xml);
        CPPUNIT_ASSERT_EQUAL(size_t(2), e.size());
        CPPUNIT_ASSERT_EQUAL(std::string("/a/b c"), e[0].path);
        CPPUNIT_ASSERT(e[0].is_dir());
        CPPUNIT_ASSERT_EQUAL(std::int64_t(12), e[1].size);
    }

    void malformed() {
        CPPUNIT_ASSERT_THROW(parse_multistatus("<html>"), Error);
        CPPUNIT_ASSERT_THROW(parse_multistatus("<?xml version=\"1.0\"?><x/>"), Error);
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(WebDavParseTest);
