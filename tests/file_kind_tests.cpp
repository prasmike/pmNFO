#include "pmnfo/file_kind.h"
#include "test_support.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

pmnfo::FileKind kind_of(const std::string& bytes) {
    return pmnfo::classify_file(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
}

// Text of `n` bytes in which `controls` bytes are 0x01 (a ☺ glyph in CP437).
std::string with_controls(std::size_t n, std::size_t controls) {
    std::string s(n, 'A');
    for (std::size_t i = 0; i < controls; ++i) {
        s[i * (n / controls)] = '\x01';
    }
    return s;
}

void test_signatures() {
    const std::vector<std::string> sigs = {std::string("MZ\x90\x00", 4),
                                           std::string("\x7F"
                                                       "ELF\x02",
                                                       5),
                                           std::string("PK\x03\x04rest", 8),
                                           std::string("PK\x05\x06", 4),
                                           std::string("Rar!\x1A\x07\x00", 7),
                                           std::string("7z\xBC\xAF\x27\x1C", 6),
                                           std::string("\x1F\x8B\x08", 3),
                                           "%PDF-1.7 text",
                                           std::string("\x89PNG\r\n", 6),
                                           "GIF89a",
                                           std::string("\xFF\xD8\xFF\xE0", 4),
                                           "RIFF\x24\x08\x00\x00WAVE",
                                           "OggS",
                                           "fLaC",
                                           "ID3 tag",
                                           "PSID header",
                                           "RSID header",
                                           std::string("NESM\x1A\x01", 6),
                                           "NSFE",
                                           "SNES-SPC700 Sound File Data",
                                           "Vgm  header"};
    for (const std::string& s : sigs) {
        TEST_ASSERT(kind_of(s) == pmnfo::FileKind::binary);
    }
}

void test_text_documents() {
    TEST_ASSERT(kind_of("") == pmnfo::FileKind::text);
    TEST_ASSERT(kind_of("Plain NFO text\r\n\twith a tab\f\x1A") == pmnfo::FileKind::text);
    // ANSI art: ESC sequences.
    TEST_ASSERT(kind_of("\x1B[1;33mGREETINGS\x1B[0m\r\n") == pmnfo::FileKind::text);
    // UTF-8 with a BOM and box drawing.
    TEST_ASSERT(kind_of("\xEF\xBB\xBF\xE2\x95\x94\xE2\x95\x90 pmNFO") == pmnfo::FileKind::text);
    // CP437 art with a few control-code glyphs (☺ ♥ ►) and high-bit blocks.
    TEST_ASSERT(kind_of("\xDB\xDB\xB2\xB1\xB0 \x01 \x03 \x10 cool art \xB0\xB1\xB2\xDB\r\n") ==
                pmnfo::FileKind::text);
}

// Art with a SAUCE record: the record's binary fields (NULs, sizes) do not make it binary.
void test_sauce_record_ignored() {
    std::string art = "\x1B[0;1;35;40m\xC9\xCD\xCD\xBB\r\n";
    art.push_back('\x1A');
    std::string rec(128, '\0');
    rec.replace(0, 7, "SAUCE00");
    rec[94] = 1;
    rec[95] = 1;
    rec[96] = 80;
    TEST_ASSERT(kind_of(art + rec) == pmnfo::FileKind::text);
    // Without the SAUCE id the same NULs mark a binary file.
    rec.replace(0, 7, "NOSAUCE");
    TEST_ASSERT(kind_of(art + rec) == pmnfo::FileKind::binary);
}

void test_nul_and_control_share() {
    TEST_ASSERT(kind_of(std::string("text\0more", 9)) == pmnfo::FileKind::binary);
    TEST_ASSERT(kind_of(with_controls(1000, 90)) == pmnfo::FileKind::text);    // 9 %
    TEST_ASSERT(kind_of(with_controls(1000, 110)) == pmnfo::FileKind::binary); // 11 %
    // Under 512 bytes the share is not judged (a short DIZ with glyphs stays text).
    TEST_ASSERT(kind_of(with_controls(400, 100)) == pmnfo::FileKind::text);
}

} // namespace

void run_file_kind_tests() {
    test_signatures();
    test_text_documents();
    test_nul_and_control_share();
    test_sauce_record_ignored();
}
