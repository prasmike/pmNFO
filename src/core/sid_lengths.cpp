#include "pmnfo/sid_lengths.h"

#include <string>

namespace pmnfo {
namespace {

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

// Parses a run of 1..max_len digits; advances `pos`.
std::optional<std::uint32_t>
parse_digits(std::string_view text, std::size_t& pos, std::size_t max_len) noexcept {
    std::uint32_t value = 0;
    const std::size_t start = pos;
    while (pos < text.size() && is_digit(text[pos]) && pos - start < max_len) {
        value = value * 10U + static_cast<std::uint32_t>(text[pos] - '0');
        ++pos;
    }
    if (pos == start) {
        return std::nullopt;
    }
    return value;
}

// Splits "lengths" by spaces and parses each token; nothing when any token is invalid.
std::optional<std::vector<std::uint32_t>> parse_length_list(std::string_view value) {
    std::vector<std::uint32_t> lengths;
    while (!value.empty()) {
        value = trim(value);
        const std::size_t end = value.find(' ');
        const std::string_view token = value.substr(0, end);
        if (!token.empty()) {
            const std::optional<std::uint32_t> ms = parse_song_length(token);
            if (!ms.has_value() || lengths.size() >= max_sid_subtunes) {
                return std::nullopt;
            }
            lengths.push_back(*ms);
        }
        if (end == std::string_view::npos) {
            break;
        }
        value.remove_prefix(end + 1);
    }
    if (lengths.empty()) {
        return std::nullopt;
    }
    return lengths;
}

} // namespace

std::optional<std::uint32_t> parse_song_length(std::string_view token) {
    const std::size_t attr = token.find('(');
    if (attr != std::string_view::npos) {
        token = token.substr(0, attr); // old-format attribute such as "(G)"
    }
    std::size_t pos = 0;
    const std::optional<std::uint32_t> minutes = parse_digits(token, pos, 4);
    if (!minutes.has_value() || pos >= token.size() || token[pos] != ':') {
        return std::nullopt;
    }
    ++pos;
    const std::size_t sec_start = pos;
    const std::optional<std::uint32_t> seconds = parse_digits(token, pos, 2);
    if (!seconds.has_value() || pos - sec_start != 2 || *seconds >= 60) {
        return std::nullopt;
    }
    std::uint32_t millis = 0;
    if (pos < token.size() && token[pos] == '.') {
        ++pos;
        const std::size_t ms_start = pos;
        const std::optional<std::uint32_t> frac = parse_digits(token, pos, 3);
        if (!frac.has_value()) {
            return std::nullopt;
        }
        millis = *frac;
        for (std::size_t digits = pos - ms_start; digits < 3; ++digits) {
            millis *= 10U; // ".5" means 500 ms
        }
    }
    if (pos != token.size()) {
        return std::nullopt;
    }
    return (*minutes * 60U + *seconds) * 1000U + millis;
}

std::optional<Md5Digest> parse_md5_hex(std::string_view text) {
    if (text.size() != 32) {
        return std::nullopt;
    }
    Md5Digest out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = hex_value(text[i * 2]);
        const int lo = hex_value(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

std::size_t SidLengthDb::DigestHash::operator()(const Md5Digest& d) const noexcept {
    // MD5 bytes are already well distributed: the first size_t worth of them is the hash.
    static_assert(sizeof(std::size_t) <= std::tuple_size<Md5Digest>::value, "digest too short");
    std::size_t h = 0;
    for (std::size_t i = 0; i < sizeof(std::size_t); ++i) {
        h = (h << 8U) | d[i];
    }
    return h;
}

std::optional<SidLengthDb> SidLengthDb::parse(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }
    SidLengthDb db;
    bool header_seen = false;
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        const std::string_view line = trim(text.substr(0, nl));
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        if (line.empty() || line.front() == ';') {
            continue;
        }
        if (!header_seen) {
            if (line != "[Database]") {
                return std::nullopt;
            }
            header_seen = true;
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::optional<Md5Digest> digest = parse_md5_hex(trim(line.substr(0, eq)));
        const std::optional<std::vector<std::uint32_t>> lengths =
            parse_length_list(line.substr(eq + 1));
        if (digest.has_value() && lengths.has_value()) {
            db.entries_[*digest] = *lengths;
        }
    }
    if (db.entries_.empty()) {
        return std::nullopt;
    }
    return db;
}

std::optional<std::uint32_t> SidLengthDb::lookup(const Md5Digest& digest,
                                                 std::size_t subtune) const {
    const auto it = entries_.find(digest);
    if (it == entries_.end() || subtune == 0 || subtune > it->second.size()) {
        return std::nullopt;
    }
    const std::uint32_t ms = it->second[subtune - 1];
    if (ms == 0) {
        return std::nullopt;
    }
    return ms;
}

} // namespace pmnfo
