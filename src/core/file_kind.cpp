#include "pmnfo/file_kind.h"

#include "pmnfo/ansi.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

namespace pmnfo {

namespace {

// Signatures at offset 0 that mark a binary file whatever follows.
constexpr std::array<std::string_view, 21> binary_signatures = {
    std::string_view("MZ"),
    std::string_view("\x7F"
                     "ELF",
                     4),
    std::string_view("PK\x03\x04", 4),
    std::string_view("PK\x05\x06", 4),
    std::string_view("Rar!\x1A\x07", 6),
    std::string_view("7z\xBC\xAF\x27\x1C", 6),
    std::string_view("\x1F\x8B", 2),
    std::string_view("%PDF"),
    std::string_view("\x89PNG", 4),
    std::string_view("GIF8"),
    std::string_view("\xFF\xD8\xFF", 3),
    std::string_view("RIFF"),
    std::string_view("OggS"),
    std::string_view("fLaC"),
    std::string_view("ID3"),
    std::string_view("PSID"),
    std::string_view("RSID"),
    std::string_view("NESM\x1A", 5),
    std::string_view("NSFE"),
    std::string_view("SNES-SPC700"),
    std::string_view("Vgm "),
};

bool starts_with(const std::uint8_t* data, std::size_t size, std::string_view sig) noexcept {
    return size >= sig.size() && std::memcmp(data, sig.data(), sig.size()) == 0;
}

// Control bytes that text documents use: tab, LF, FF, CR, EOF (0x1A) and ESC (ANSI art).
bool allowed_control(std::uint8_t b) noexcept {
    return b == 0x09 || b == 0x0A || b == 0x0C || b == 0x0D || b == 0x1A || b == 0x1B;
}

} // namespace

FileKind classify_file(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size == 0) {
        return FileKind::text;
    }
    for (std::string_view sig : binary_signatures) {
        if (starts_with(data, size, sig)) {
            return FileKind::binary;
        }
    }
    // A trailing SAUCE record (the text-art metadata standard) holds binary fields such as the
    // file size and NUL padding; only the content before it is examined.
    const std::size_t n = std::min(sauce_content_end(data, size), file_kind_scan_bytes);
    if (n == 0) {
        return FileKind::text;
    }
    std::size_t controls = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (data[i] == 0) {
            return FileKind::binary;
        }
        if (data[i] < 0x20 && !allowed_control(data[i])) {
            ++controls;
        }
    }
    if (n < file_kind_min_share_bytes) {
        return FileKind::text;
    }
    const double share = static_cast<double>(controls) / static_cast<double>(n);
    return share > file_kind_max_control_share ? FileKind::binary : FileKind::text;
}

} // namespace pmnfo
