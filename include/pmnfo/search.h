#pragma once

#include "pmnfo/document.h"

#include <cstddef>
#include <string>
#include <vector>

namespace pmnfo {

struct TextPosition {
    std::size_t line = 0;
    std::size_t column = 0;
};

inline bool operator==(TextPosition lhs, TextPosition rhs) noexcept {
    return lhs.line == rhs.line && lhs.column == rhs.column;
}

inline bool operator!=(TextPosition lhs, TextPosition rhs) noexcept {
    return !(lhs == rhs);
}

struct SearchMatch {
    TextPosition begin;
    TextPosition end;
};

struct LinkSpan {
    std::size_t start = 0;
    std::size_t end = 0;
    std::u32string url;
};

std::vector<SearchMatch>
find_matches(const Document& document, std::u32string_view query, std::size_t result_limit = 10000);

std::vector<LinkSpan> find_links(std::u32string_view line);

} // namespace pmnfo
