#pragma once

#include <string>
#include <string_view>

namespace pmnfo {

// UTF-8 <-> wide-string conversion shared by the whole program. wchar_t is UTF-16 on Windows
// (code points above U+FFFF become surrogate pairs) and UTF-32 elsewhere.

// True when `text` is well-formed UTF-8 (no overlong forms, surrogates or values > U+10FFFF).
bool is_valid_utf8(std::string_view text) noexcept;

// Decodes UTF-8; every malformed sequence becomes U+FFFD.
std::wstring utf8_to_wide(std::string_view text);

// Encodes as UTF-8; an unpaired surrogate becomes U+FFFD.
std::string wide_to_utf8(std::wstring_view text);

} // namespace pmnfo
