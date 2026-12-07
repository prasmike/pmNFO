#include "pmnfo/text_convert.h"
#include "test_support.h"

#include <string>

using pmnfo::is_valid_utf8;
using pmnfo::utf8_to_wide;
using pmnfo::wide_to_utf8;

namespace {

// U+1F3B5 (musical note) in the platform's wchar_t form.
std::wstring note_wide() {
    if constexpr (sizeof(wchar_t) == 2) {
        return std::wstring{static_cast<wchar_t>(0xD83C), static_cast<wchar_t>(0xDFB5)};
    } else {
        return std::wstring(1, static_cast<wchar_t>(0x1F3B5));
    }
}

} // namespace

void run_text_convert_tests() {
    TEST_ASSERT(utf8_to_wide("").empty());
    TEST_ASSERT(wide_to_utf8(L"").empty());
    TEST_ASSERT(utf8_to_wide("plain ASCII") == L"plain ASCII");
    TEST_ASSERT(wide_to_utf8(L"plain ASCII") == "plain ASCII");

    // Two- and three-byte forms: "Hülsbeck €".
    const std::string accents = "H\xC3\xBClsbeck \xE2\x82\xAC";
    const std::wstring accents_w = L"Hülsbeck €";
    TEST_ASSERT(utf8_to_wide(accents) == accents_w);
    TEST_ASSERT(wide_to_utf8(accents_w) == accents);
    TEST_ASSERT(is_valid_utf8(accents));

    // Four-byte form round-trips through a surrogate pair on Windows.
    const std::string note = "\xF0\x9F\x8E\xB5";
    TEST_ASSERT(utf8_to_wide(note) == note_wide());
    TEST_ASSERT(wide_to_utf8(note_wide()) == note);
    TEST_ASSERT(is_valid_utf8(note));

    // Malformed input becomes U+FFFD and is reported as invalid.
    TEST_ASSERT(utf8_to_wide("a\xFF"
                             "b") == L"a�b");
    TEST_ASSERT(utf8_to_wide("\xC3") == L"�");         // truncated sequence
    TEST_ASSERT(utf8_to_wide("\xC0\xAF") == L"�");     // overlong '/'
    TEST_ASSERT(utf8_to_wide("\xED\xA0\x80") == L"�"); // encoded surrogate
    TEST_ASSERT(utf8_to_wide("\xE2\x82x") == L"�x");   // cut short by an ASCII byte
    TEST_ASSERT(!is_valid_utf8("a\xFF"));
    TEST_ASSERT(!is_valid_utf8("\xC0\xAF"));
    TEST_ASSERT(!is_valid_utf8("caf\xE9"));     // Latin-1, not UTF-8
    TEST_ASSERT(is_valid_utf8("\xEF\xBF\xBD")); // a real U+FFFD is valid

    // An unpaired surrogate is encoded as U+FFFD.
    if constexpr (sizeof(wchar_t) == 2) {
        const std::wstring lone(1, static_cast<wchar_t>(0xD800));
        TEST_ASSERT(wide_to_utf8(lone) == "\xEF\xBF\xBD");
    }
}
