#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pmnfo {

enum class TextEncoding { utf8, cp437 };

// Colours of one ANSI art cell, 0xRRGGBB.
struct CellColor {
    std::uint32_t fg = 0xAAAAAA;
    std::uint32_t bg = 0x000000;
};

struct Document {
    std::vector<std::u32string> lines;
    TextEncoding encoding = TextEncoding::cp437;
    // ANSI art: `cells[row][col]` holds the colours of `lines[row][col]` (same lengths), and
    // `columns` is the screen width the art was laid out for. Empty for plain documents.
    bool ansi = false;
    int columns = 0;
    std::vector<std::vector<CellColor>> cells;
};

// Unicode character shown for a CP437 byte (control bytes map to their CP437 glyphs, except
// tab, line feed and carriage return, which stay layout controls).
char32_t cp437_to_unicode(std::uint8_t byte) noexcept;

struct DecodeResult {
    Document document;
    bool ok = false;
    const char* error = nullptr;
};

constexpr std::size_t default_max_document_bytes = 16ULL * 1024ULL * 1024ULL;

DecodeResult decode_document(const std::vector<std::uint8_t>& bytes,
                             std::size_t max_bytes = default_max_document_bytes);

} // namespace pmnfo
