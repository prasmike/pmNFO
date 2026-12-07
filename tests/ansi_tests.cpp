#include "pmnfo/ansi.h"
#include "pmnfo/document.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

std::vector<std::uint8_t> bytes_of(const std::string& s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

// A SAUCE record (Character / ANSi unless given) with `width` columns and the iCE flag,
// optionally with one comment line, appended after an EOF character.
std::vector<std::uint8_t> with_sauce(std::vector<std::uint8_t> content,
                                     int width,
                                     bool ice,
                                     std::uint8_t file_type = 1,
                                     bool comment = false) {
    content.push_back(0x1A);
    if (comment) {
        const std::string c = "COMNT" + std::string(64, 'c');
        content.insert(content.end(), c.begin(), c.end());
    }
    std::vector<std::uint8_t> rec(128, ' ');
    const std::string id = "SAUCE00";
    std::copy(id.begin(), id.end(), rec.begin());
    rec[94] = 1;
    rec[95] = file_type;
    rec[96] = static_cast<std::uint8_t>(width & 0xFF);
    rec[97] = static_cast<std::uint8_t>(width >> 8);
    rec[104] = comment ? 1 : 0;
    rec[105] = ice ? 1 : 0;
    content.insert(content.end(), rec.begin(), rec.end());
    return content;
}

pmnfo::Document decode(const std::vector<std::uint8_t>& b) {
    return pmnfo::decode_document(b).document;
}

void test_sauce() {
    const auto file = with_sauce(bytes_of("art"), 132, true, 1, true);
    const auto sauce = pmnfo::parse_sauce(file);
    TEST_ASSERT(sauce.has_value());
    TEST_ASSERT_EQ(sauce->width, 132);
    TEST_ASSERT(sauce->ice_colors);
    TEST_ASSERT(pmnfo::is_ansi_sauce(*sauce));
    TEST_ASSERT_EQ(sauce->content_end, 3U); // before EOF and COMNT
    TEST_ASSERT(!pmnfo::parse_sauce(bytes_of("no record here")).has_value());
    std::vector<std::uint8_t> truncated(100, 'x');
    TEST_ASSERT(!pmnfo::parse_sauce(truncated).has_value());
}

void test_detection() {
    const auto txt = bytes_of("\x1B[1;33mHELLO\x1B[0m\r\n");
    TEST_ASSERT(pmnfo::looks_like_ansi(txt, txt.size(), std::nullopt));
    TEST_ASSERT(decode(txt).ansi);
    const auto nfo = bytes_of("plain release info\r\n\x01 smile\r\n");
    TEST_ASSERT(!pmnfo::looks_like_ansi(nfo, nfo.size(), std::nullopt));
    TEST_ASSERT(!decode(nfo).ansi);
    // SAUCE-only ANSi (no escape codes) is ANSI; a SAUCE of another type is not.
    TEST_ASSERT(decode(with_sauce(bytes_of("plain"), 80, false)).ansi);
    TEST_ASSERT(!decode(with_sauce(bytes_of("plain"), 80, false, 0)).ansi);
}

void test_colors() {
    const pmnfo::Document d = decode(bytes_of("\x1B[1;31mA\x1B[0mB\x1B[7mC"));
    TEST_ASSERT(d.lines[0] == U"ABC");
    TEST_ASSERT_EQ(d.cells[0][0].fg, 0xFF5555U); // bright red
    TEST_ASSERT_EQ(d.cells[0][1].fg, 0xAAAAAAU); // reset
    TEST_ASSERT_EQ(d.cells[0][2].fg, 0x000000U); // reverse
    TEST_ASSERT_EQ(d.cells[0][2].bg, 0xAAAAAAU);
    // iCE (no SAUCE): blink selects the bright background.
    const pmnfo::Document ice = decode(bytes_of("\x1B[5;44mX"));
    TEST_ASSERT_EQ(ice.cells[0][0].bg, 0x5555FFU);
    // SAUCE without the iCE flag: blink keeps the normal background.
    const pmnfo::Document no_ice = decode(with_sauce(bytes_of("\x1B[5;44mX"), 80, false));
    TEST_ASSERT_EQ(no_ice.cells[0][0].bg, 0x0000AAU);
    // xterm 256-colour and 24-bit colours.
    const pmnfo::Document ext = decode(bytes_of("\x1B[38;5;196mR\x1B[48;2;1;2;3mT"));
    TEST_ASSERT_EQ(ext.cells[0][0].fg, 0xFF0000U);
    TEST_ASSERT_EQ(ext.cells[0][1].bg, 0x010203U);
    TEST_ASSERT_EQ(pmnfo::xterm_color(244), 0x808080U);
}

void test_cursor_and_layout() {
    const pmnfo::Document fwd = decode(bytes_of("AB \x1B[5C"
                                                "C"));
    TEST_ASSERT(fwd.lines[0] == U"AB      C");
    const pmnfo::Document wrap = decode(bytes_of("\x1B[0m" + std::string(81, 'x')));
    TEST_ASSERT_EQ(wrap.lines.size(), 2U);
    TEST_ASSERT_EQ(wrap.lines[0].size(), 80U);
    TEST_ASSERT(wrap.lines[1] == U"x");
    const pmnfo::Document narrow = decode(with_sauce(bytes_of(std::string(45, 'y')), 40, true));
    TEST_ASSERT_EQ(narrow.lines.size(), 2U);
    TEST_ASSERT_EQ(narrow.columns, 40);
    const pmnfo::Document pos = decode(bytes_of("\x1B[3;5HZ\x1B[1;1H"
                                                "a\x1B[s\r\nb\x1B[u"
                                                "c"));
    TEST_ASSERT(pos.lines[0] == U"ac");
    TEST_ASSERT(pos.lines[1] == U"b");
    TEST_ASSERT(pos.lines[2] == U"    Z");
    const pmnfo::Document erase = decode(bytes_of("abcdef\x1B[3D\x1B[K"
                                                  "\x1B[2Jq"));
    TEST_ASSERT_EQ(erase.lines.size(), 1U);
    TEST_ASSERT(erase.lines[0] == U"q");
    const pmnfo::Document tab = decode(bytes_of("\x1B[0ma\tb\x1B[?7h\x1B(Bc\x01"));
    TEST_ASSERT(tab.lines[0] == U"a       bc☺"); // TAB to column 8, ESC ( B skipped, ☺
}

void test_limits_and_hidden_sauce() {
    std::string tall = "\x1B[0m";
    for (int i = 0; i < 5000; ++i) {
        tall += "r\n";
    }
    TEST_ASSERT_EQ(decode(bytes_of(tall)).lines.size(), pmnfo::ansi_max_rows);
    const pmnfo::Document d = decode(with_sauce(bytes_of("\x1B[32mart"), 80, true, 1, true));
    TEST_ASSERT_EQ(d.lines.size(), 1U);
    TEST_ASSERT(d.lines[0] == U"art"); // no SAUCE, COMNT or EOF text
    TEST_ASSERT_EQ(d.cells[0].size(), d.lines[0].size());
}

void test_pattern_mix() {
    // Half white on black looks like 188 grey in linear light (not 128).
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFFFFFF, 0x000000, 0.5f), 0xBCBCBCU);
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFF5555, 0x0000AA, 0.0f), 0x0000AAU);
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFF5555, 0x0000AA, 1.0f), 0xFF5555U);
    // ░ light grey on black: brighter than the plain sRGB quarter mix (0x2A).
    const std::uint32_t q = pmnfo::pattern_mix_rgb(0xAAAAAA, 0x000000, 0.25f);
    TEST_ASSERT((q & 0xFF) > 0x50);
}

void test_pattern_mix_histogram() {
    pmnfo::ShadeHistogram half{};
    half[0] = 50;
    half[255] = 50;
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFFFFFF, 0x000000, half), 0xBCBCBCU);
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFF5555, 0x0000AA, half),
                   pmnfo::pattern_mix_rgb(0xFF5555, 0x0000AA, 0.5f));
    // Anti-aliased edge pixels drawn at half intensity look darker than half lit pixels.
    pmnfo::ShadeHistogram edges{};
    edges[128] = 100;
    TEST_ASSERT((pmnfo::pattern_mix_rgb(0xFFFFFF, 0x000000, edges) & 0xFF) == 0x80);
    pmnfo::ShadeHistogram empty{};
    TEST_ASSERT_EQ(pmnfo::pattern_mix_rgb(0xFFFFFF, 0x123456, empty), 0x123456U);
}

void test_shade_smoothing() {
    const auto light = pmnfo::shade_glyph_coverage(U'\u2591');
    const auto medium = pmnfo::shade_glyph_coverage(U'\u2592');
    const auto dark = pmnfo::shade_glyph_coverage(U'\u2593');
    TEST_ASSERT(light && medium && dark);
    TEST_ASSERT(std::abs(*light - 0.25f) < 0.01f);
    TEST_ASSERT(std::abs(*medium - 0.5f) < 0.01f);
    TEST_ASSERT(std::abs(*dark - 0.75f) < 0.01f);
    TEST_ASSERT(!pmnfo::shade_glyph_coverage(U'A').has_value());
    TEST_ASSERT(!pmnfo::shade_glyph_coverage(U'\u2588').has_value()); // full block: no pattern
    TEST_ASSERT(pmnfo::shade_smoothing(0.0f, 0.0f) == 0.0f);          // at rest: exact pattern
    // Moving: rises to full in two frames, and stays full however slow the motion is.
    TEST_ASSERT(pmnfo::shade_smoothing(8.0f, 0.0f) == 0.5f);
    TEST_ASSERT(pmnfo::shade_smoothing(8.0f, 0.5f) == 1.0f);
    TEST_ASSERT(pmnfo::shade_smoothing(0.1f, 1.0f) == 1.0f);
    TEST_ASSERT(pmnfo::shade_smoothing(-0.5f, 1.0f) == 1.0f);
    // Stopped after moving: fades out over frames instead of switching off.
    float o = 1.0f;
    int frames = 0;
    while (o > 0.0f && frames < 100) {
        const float next = pmnfo::shade_smoothing(0.0f, o);
        TEST_ASSERT(next < o);
        o = next;
        ++frames;
    }
    TEST_ASSERT(frames >= 8 && frames <= 15); // about 0.15-0.25 s at 60 Hz
}

} // namespace

void run_ansi_tests() {
    test_pattern_mix();
    test_pattern_mix_histogram();
    test_shade_smoothing();
    test_sauce();
    test_detection();
    test_colors();
    test_cursor_and_layout();
    test_limits_and_hidden_sauce();
}
