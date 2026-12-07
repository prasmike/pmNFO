#pragma once

#include "pmnfo/md5.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pmnfo {

// Most subtunes a SID file can declare (PSID/RSID header limit).
constexpr std::size_t max_sid_subtunes = 256;

// Parses an HVSC length token "m:ss" or "m:ss.S" .. "m:ss.SSS" into milliseconds.
// Old-format attribute suffixes such as "(G)" are ignored.
std::optional<std::uint32_t> parse_song_length(std::string_view token);

// Parses 32 hexadecimal characters into a digest.
std::optional<Md5Digest> parse_md5_hex(std::string_view text);

// HVSC Songlengths.md5 database: MD5 of the whole SID file -> one length per subtune.
class SidLengthDb {
  public:
    // Returns nothing when the text lacks the "[Database]" header or has no valid entry.
    static std::optional<SidLengthDb> parse(std::string_view text);

    // Length of a 1-based subtune in milliseconds; nothing when unknown.
    std::optional<std::uint32_t> lookup(const Md5Digest& digest, std::size_t subtune) const;
    std::size_t size() const noexcept {
        return entries_.size();
    }

  private:
    struct DigestHash {
        std::size_t operator()(const Md5Digest& d) const noexcept;
    };
    std::unordered_map<Md5Digest, std::vector<std::uint32_t>, DigestHash> entries_;
};

} // namespace pmnfo
