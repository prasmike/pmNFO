#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pmnfo {

using Md5Digest = std::array<std::uint8_t, 16>;

// MD5 (RFC 1321) of a byte buffer. Used as the HVSC song length database key, not for security.
Md5Digest md5(const std::uint8_t* data, std::size_t size) noexcept;

// Lowercase 32-character hexadecimal form of a digest.
std::string md5_hex(const Md5Digest& digest);

} // namespace pmnfo
