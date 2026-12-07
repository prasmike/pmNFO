#include "pmnfo/sid_lengths.h"
#include "test_support.h"

#include <string>

using pmnfo::parse_md5_hex;
using pmnfo::parse_song_length;
using pmnfo::SidLengthDb;

void run_sid_lengths_tests() {
    // Length tokens.
    TEST_ASSERT(parse_song_length("1:17") == 77000U);
    TEST_ASSERT(parse_song_length("0:03.5") == 3500U);
    TEST_ASSERT(parse_song_length("1:02.50") == 62500U);
    TEST_ASSERT(parse_song_length("1:02.500") == 62500U);
    TEST_ASSERT(parse_song_length("12:00") == 720000U);
    TEST_ASSERT(parse_song_length("0:06(G)") == 6000U);
    TEST_ASSERT(!parse_song_length("1:2").has_value());
    TEST_ASSERT(!parse_song_length("1:60").has_value());
    TEST_ASSERT(!parse_song_length("1:02.").has_value());
    TEST_ASSERT(!parse_song_length("1:02.5000").has_value());
    TEST_ASSERT(!parse_song_length(":30").has_value());
    TEST_ASSERT(!parse_song_length("abc").has_value());
    TEST_ASSERT(!parse_song_length("").has_value());

    // Digests.
    TEST_ASSERT(parse_md5_hex("5f08a730b280e54fd1e75a7046b93fdc").has_value());
    TEST_ASSERT(parse_md5_hex("5F08A730B280E54FD1E75A7046B93FDC").has_value());
    TEST_ASSERT(!parse_md5_hex("5f08a730b280e54fd1e75a7046b93fd").has_value());
    TEST_ASSERT(!parse_md5_hex("zf08a730b280e54fd1e75a7046b93fdc").has_value());

    // Database parsing and lookup.
    const std::string text = "\xEF\xBB\xBF[Database]\r\n"
                             "; /DEMOS/0-9/10_Orbyte.sid\r\n"
                             "5f08a730b280e54fd1e75a7046b93fdc=1:17 0:03.5\r\n"
                             "; malformed lines are skipped\r\n"
                             "2727236ead44a62f0c6e01f6dd4dc484=0:56 bad\n"
                             "nothex=1:00\n"
                             "c4c5ff8cfefdf683c50e66775cfac1ee=3:57 1:02 0:06 0:02\n";
    const std::optional<SidLengthDb> db = SidLengthDb::parse(text);
    TEST_ASSERT(db.has_value());
    TEST_ASSERT_EQ(db->size(), 2U);
    const auto orbyte = parse_md5_hex("5f08a730b280e54fd1e75a7046b93fdc");
    TEST_ASSERT(db->lookup(*orbyte, 1) == 77000U);
    TEST_ASSERT(db->lookup(*orbyte, 2) == 3500U);
    TEST_ASSERT(!db->lookup(*orbyte, 3).has_value());
    TEST_ASSERT(!db->lookup(*orbyte, 0).has_value());
    TEST_ASSERT(!db->lookup(*parse_md5_hex("2727236ead44a62f0c6e01f6dd4dc484"), 1).has_value());
    TEST_ASSERT(db->lookup(*parse_md5_hex("c4c5ff8cfefdf683c50e66775cfac1ee"), 4) == 2000U);

    // Header is required; an empty database is rejected.
    TEST_ASSERT(!SidLengthDb::parse("5f08a730b280e54fd1e75a7046b93fdc=1:17\n").has_value());
    TEST_ASSERT(!SidLengthDb::parse("[Database]\n; nothing here\n").has_value());
    TEST_ASSERT(!SidLengthDb::parse("").has_value());

    // More than 256 lengths on one line are rejected.
    std::string many = "[Database]\n5f08a730b280e54fd1e75a7046b93fdc=";
    for (int i = 0; i < 257; ++i) {
        many += "0:10 ";
    }
    many += "\nc4c5ff8cfefdf683c50e66775cfac1ee=0:20\n";
    const std::optional<SidLengthDb> many_db = SidLengthDb::parse(many);
    TEST_ASSERT(many_db.has_value());
    TEST_ASSERT_EQ(many_db->size(), 1U);
}
