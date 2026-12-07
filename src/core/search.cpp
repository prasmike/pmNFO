#include "pmnfo/search.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace pmnfo {
namespace {

char32_t ascii_fold(char32_t ch) noexcept {
    if (ch >= U'A' && ch <= U'Z') {
        return ch - U'A' + U'a';
    }
    return ch;
}

bool chars_equal(char32_t a, char32_t b) noexcept {
    return ascii_fold(a) == ascii_fold(b);
}

bool is_url_scheme(std::u32string_view text, std::size_t pos) noexcept {
    const std::u32string_view http = U"http://";
    const std::u32string_view https = U"https://";
    if (text.compare(pos, https.size(), https) == 0) {
        return true;
    }
    return text.compare(pos, http.size(), http) == 0;
}

bool is_whitespace(char32_t ch) noexcept {
    return ch == U' ' || ch == U'\t' || ch == U'\r' || ch == U'\n';
}

bool is_trailing_punctuation(char32_t ch) noexcept {
    return ch == U'.' || ch == U',' || ch == U';' || ch == U':' || ch == U'!' || ch == U'?' ||
           ch == U')' || ch == U']' || ch == U'}';
}

std::size_t find_scheme_end(std::u32string_view text, std::size_t pos) noexcept {
    if (text.compare(pos, 8, U"https://") == 0) {
        return pos + 8;
    }
    if (text.compare(pos, 7, U"http://") == 0) {
        return pos + 7;
    }
    return pos;
}

} // namespace

std::vector<SearchMatch>
find_matches(const Document& document, std::u32string_view query, std::size_t result_limit) {
    std::vector<SearchMatch> matches;
    if (query.empty()) {
        return matches;
    }
    for (std::size_t line_index = 0; line_index < document.lines.size(); ++line_index) {
        const auto& line = document.lines[line_index];
        std::size_t i = 0;
        while (i + query.size() <= line.size() && matches.size() < result_limit) {
            bool found = true;
            for (std::size_t j = 0; j < query.size(); ++j) {
                if (!chars_equal(line[i + j], query[j])) {
                    found = false;
                    break;
                }
            }
            if (found) {
                matches.push_back({{line_index, i}, {line_index, i + query.size()}});
                i += query.size();
            } else {
                ++i;
            }
        }
    }
    return matches;
}

std::vector<LinkSpan> find_links(std::u32string_view line) {
    std::vector<LinkSpan> links;
    std::size_t pos = 0;
    while (pos < line.size()) {
        if (is_url_scheme(line, pos)) {
            const std::size_t url_start = pos;
            const std::size_t after_scheme = find_scheme_end(line, pos);
            std::size_t end = after_scheme;
            while (end < line.size() && !is_whitespace(line[end])) {
                ++end;
            }
            while (end > url_start && is_trailing_punctuation(line[end - 1])) {
                --end;
            }
            links.push_back(
                {url_start, end, std::u32string(line.substr(url_start, end - url_start))});
            pos = end;
        } else {
            ++pos;
        }
    }
    return links;
}

} // namespace pmnfo
