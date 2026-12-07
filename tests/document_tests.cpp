#include "pmnfo/document.h"
#include "test_support.h"

#include <string>
#include <vector>

using pmnfo::decode_document;
using pmnfo::Document;
using pmnfo::TextEncoding;

namespace {

std::vector<std::uint8_t> bytes(const char* data) {
    return std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data),
                                     reinterpret_cast<const std::uint8_t*>(data) +
                                         std::char_traits<char>::length(data));
}

} // namespace

void run_document_tests() {
    {
        auto result = decode_document({});
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0].size(), 0u);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::cp437);
    }

    {
        auto result = decode_document(bytes("abc\n"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::utf8);
        TEST_ASSERT_EQ(result.document.lines.size(), 2u);
        TEST_ASSERT_EQ(result.document.lines[0], U"abc");
        TEST_ASSERT_EQ(result.document.lines[1].size(), 0u);
    }

    {
        auto result = decode_document(bytes("a\r\nb"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.lines.size(), 2u);
        TEST_ASSERT_EQ(result.document.lines[0], U"a");
        TEST_ASSERT_EQ(result.document.lines[1], U"b");
    }

    {
        auto result = decode_document(bytes("a\rb\nc"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.lines.size(), 3u);
        TEST_ASSERT_EQ(result.document.lines[0], U"a");
        TEST_ASSERT_EQ(result.document.lines[1], U"b");
        TEST_ASSERT_EQ(result.document.lines[2], U"c");
    }

    {
        // CP437: 0xC9=╔, 0xCD=═, 0xBB=╗, 0xB0=░, 0x01=☺
        auto result = decode_document(bytes("\xC9\xCD\xBB\xB0\x01"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::cp437);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0], U"\u2554\u2550\u2557\u2591\u263A");
    }

    {
        // UTF-8 BOM + é
        const char data[] = "\xEF\xBB\xBF\xC3\xA9";
        auto result = decode_document(bytes(data));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::utf8);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0], U"\u00E9");
    }

    {
        // Invalid UTF-8 falls back to CP437: 0xC3=├, 0x28=(
        auto result = decode_document(bytes("\xC3\x28"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::cp437);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0], U"\u251C\u0028");
    }

    {
        auto result = decode_document(bytes("A\tB"));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0].size(), 9u);
        TEST_ASSERT_EQ(result.document.lines[0][0], U'A');
        TEST_ASSERT_EQ(result.document.lines[0][8], U'B');
        for (std::size_t i = 1; i < 8; ++i) {
            TEST_ASSERT_EQ(result.document.lines[0][i], U' ');
        }
    }

    {
        std::vector<std::uint8_t> oversized(16 * 1024 * 1024 + 1, 'a');
        auto result = decode_document(oversized);
        TEST_ASSERT(!result.ok);
    }

    {
        // 4-byte UTF-8 (musical sign 𝄞 U+1D11E) and simple text.
        const char data[] = "\xEF\xBB\xBF\xF0\x9D\x84\x9E";
        auto result = decode_document(bytes(data));
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.document.encoding, TextEncoding::utf8);
        TEST_ASSERT_EQ(result.document.lines.size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0].size(), 1u);
        TEST_ASSERT_EQ(result.document.lines[0][0], U'\U0001D11E');
    }
}
