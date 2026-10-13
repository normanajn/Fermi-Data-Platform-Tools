// test_checksum.cpp - adler32, sha256 and Digest header parsing.
#include <fdp/checksum.hpp>
#include <fdp/format.hpp>

#include <cppunit/extensions/HelperMacros.h>

#include <cstdio>
#include <string>

using namespace fdp;

class ChecksumTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(ChecksumTest);
    CPPUNIT_TEST(adler32_known);
    CPPUNIT_TEST(adler32_large);
    CPPUNIT_TEST(sha256_known);
    CPPUNIT_TEST(digest_header);
    CPPUNIT_TEST(file_sums);
    CPPUNIT_TEST(formatting);
    CPPUNIT_TEST_SUITE_END();

public:
    void adler32_known() {
        Adler32 a;
        a.update("Wikipedia", 9);
        CPPUNIT_ASSERT_EQUAL(std::string("11e60398"), a.hex());
        Adler32 empty;
        CPPUNIT_ASSERT_EQUAL(std::string("00000001"), empty.hex());
    }

    void adler32_large() {
        // Chunked updates must equal a single update (exercises the NMAX blocking).
        std::string data(100000, '\0');
        for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<char>(i * 31 + 7);
        Adler32 one, many;
        one.update(data.data(), data.size());
        for (size_t i = 0; i < data.size(); i += 777) many.update(data.data() + i, std::min<size_t>(777, data.size() - i));
        CPPUNIT_ASSERT_EQUAL(one.hex(), many.hex());
    }

    void sha256_known() {
        Sha256 s;
        s.update("abc", 3);
        CPPUNIT_ASSERT_EQUAL(std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), s.hex());
    }

    void digest_header() {
        CPPUNIT_ASSERT_EQUAL(std::string("be111976"), digest_header_value("adler32=be111976", "adler32"));
        CPPUNIT_ASSERT_EQUAL(std::string("0011aabb"), digest_header_value("ADLER32=11AABB", "adler32"));
        // sha-256 of "abc", base64
        CPPUNIT_ASSERT_EQUAL(std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
                             digest_header_value("adler32=1,sha-256=ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=", "sha256"));
        CPPUNIT_ASSERT_EQUAL(std::string(""), digest_header_value("md5=abc", "adler32"));
    }

    void file_sums() {
        std::string path = std::string(FDP_TEST_DATA) + "/../../build-checksum-test.bin";
        FILE *f = std::fopen(path.c_str(), "wb");
        std::fwrite("Wikipedia", 1, 9, f);
        std::fclose(f);
        CPPUNIT_ASSERT_EQUAL(std::string("11e60398"), file_checksum(path, "adler32"));
        CPPUNIT_ASSERT_EQUAL(size_t(64), file_checksum(path, "sha256").size());
        std::remove(path.c_str());
    }

    void formatting() {
        CPPUNIT_ASSERT_EQUAL(std::string("512"), human_size(512));
        CPPUNIT_ASSERT_EQUAL(std::string("2.2G"), human_size(2379411451LL));
        CPPUNIT_ASSERT_EQUAL(std::string("-"), human_size(-1));
        CPPUNIT_ASSERT_EQUAL(std::string("1h02m"), human_duration(3720));
        CPPUNIT_ASSERT_EQUAL(std::string("2026-03-18T23:33:25Z"), format_time_utc(1773876805));
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(ChecksumTest);
