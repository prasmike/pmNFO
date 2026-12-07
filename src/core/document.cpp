#include "pmnfo/document.h"

#include "pmnfo/ansi.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmnfo {
namespace {

constexpr std::size_t default_max_document_bytes = 16ULL * 1024ULL * 1024ULL;

// CP437 display mapping. Line-break and tab bytes (0x09, 0x0A, 0x0D) are
// preserved as layout controls; 0x00 is mapped to a space; all other control
// bytes use their traditional CP437 glyph.
constexpr std::array<char32_t, 256> cp437_table = {
    U' ', U'☺',      U'☻', U'♥',      U'♦', U'♣', U'♠', U'•', U'◘',      U'\u0009', U'\u000A', U'♂',
    U'♀', U'\u000D', U'♪', U'♫',      U'☼', U'►', U'◄', U'↕', U'‼',      U'¶',      U'§',      U'▬',
    U'↨', U'↑',      U'↓', U'→',      U'←', U'∟', U'↔', U'▲', U' ',      U'!',      U'"',      U'#',
    U'$', U'%',      U'&', U'\u0027', U'(', U')', U'*', U'+', U',',      U'-',      U'.',      U'/',
    U'0', U'1',      U'2', U'3',      U'4', U'5', U'6', U'7', U'8',      U'9',      U':',      U';',
    U'<', U'=',      U'>', U'?',      U'@', U'A', U'B', U'C', U'D',      U'E',      U'F',      U'G',
    U'H', U'I',      U'J', U'K',      U'L', U'M', U'N', U'O', U'P',      U'Q',      U'R',      U'S',
    U'T', U'U',      U'V', U'W',      U'X', U'Y', U'Z', U'[', U'\u005C', U']',      U'^',      U'_',
    U'`', U'a',      U'b', U'c',      U'd', U'e', U'f', U'g', U'h',      U'i',      U'j',      U'k',
    U'l', U'm',      U'n', U'o',      U'p', U'q', U'r', U's', U't',      U'u',      U'v',      U'w',
    U'x', U'y',      U'z', U'{',      U'|', U'}', U'~', U'⌂', U'Ç',      U'ü',      U'é',      U'â',
    U'ä', U'à',      U'å', U'ç',      U'ê', U'ë', U'è', U'ï', U'î',      U'ì',      U'Ä',      U'Å',
    U'É', U'æ',      U'Æ', U'ô',      U'ö', U'ò', U'û', U'ù', U'ÿ',      U'Ö',      U'Ü',      U'¢',
    U'£', U'¥',      U'₧', U'ƒ',      U'á', U'í', U'ó', U'ú', U'ñ',      U'Ñ',      U'ª',      U'º',
    U'¿', U'⌐',      U'¬', U'½',      U'¼', U'¡', U'«', U'»', U'░',      U'▒',      U'▓',      U'│',
    U'┤', U'╡',      U'╢', U'╖',      U'╕', U'╣', U'║', U'╗', U'╝',      U'╜',      U'╛',      U'┐',
    U'└', U'┴',      U'┬', U'├',      U'─', U'┼', U'╞', U'╟', U'╚',      U'╔',      U'╩',      U'╦',
    U'╠', U'═',      U'╬', U'╧',      U'╨', U'╤', U'╥', U'╙', U'╘',      U'╒',      U'╓',      U'╫',
    U'╪', U'┘',      U'┌', U'█',      U'▄', U'▌', U'▐', U'▀', U'α',      U'ß',      U'Γ',      U'π',
    U'Σ', U'σ',      U'µ', U'τ',      U'Φ', U'Θ', U'Ω', U'δ', U'∞',      U'φ',      U'ε',      U'∩',
    U'≡', U'±',      U'≥', U'≤',      U'⌠', U'⌡', U'÷', U'≈', U'°',      U'∙',      U'·',      U'√',
    U'ⁿ', U'²',      U'■', U'\u00A0'};

bool is_continuation(std::uint8_t byte) {
    return (byte & 0xC0) == 0x80;
}

bool is_valid_utf8(const std::vector<std::uint8_t>& bytes) {
    const std::size_t n = bytes.size();
    for (std::size_t i = 0; i < n;) {
        const std::uint8_t b1 = bytes[i];
        std::size_t length = 0;
        std::uint32_t min_cp = 0;
        std::uint32_t max_cp = 0x10FFFF;
        if ((b1 & 0x80) == 0) {
            ++i;
            continue;
        } else if ((b1 & 0xE0) == 0xC0) {
            length = 2;
            min_cp = 0x80;
        } else if ((b1 & 0xF0) == 0xE0) {
            length = 3;
            min_cp = 0x800;
        } else if ((b1 & 0xF8) == 0xF0) {
            length = 4;
            min_cp = 0x10000;
        } else {
            return false;
        }
        if (i + length > n) {
            return false;
        }
        std::uint32_t cp = b1 & (0x3F >> (length - 2));
        for (std::size_t j = 1; j < length; ++j) {
            const std::uint8_t c = bytes[i + j];
            if (!is_continuation(c)) {
                return false;
            }
            cp = (cp << 6) | (c & 0x3F);
        }
        if (cp < min_cp || cp > max_cp || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

std::u32string decode_utf8(const std::vector<std::uint8_t>& bytes, std::size_t skip) {
    std::u32string result;
    const std::size_t n = bytes.size();
    for (std::size_t i = skip; i < n;) {
        const std::uint8_t b1 = bytes[i];
        std::size_t length = 1;
        if ((b1 & 0x80) != 0) {
            if ((b1 & 0xE0) == 0xC0) {
                length = 2;
            } else if ((b1 & 0xF0) == 0xE0) {
                length = 3;
            } else if ((b1 & 0xF8) == 0xF0) {
                length = 4;
            }
        }
        std::uint32_t cp = 0;
        if (length == 1) {
            cp = b1;
        } else {
            cp = b1 & (0xFFU >> (length + 1));
        }
        for (std::size_t j = 1; j < length; ++j) {
            cp = (cp << 6) | (bytes[i + j] & 0x3F);
        }
        result.push_back(static_cast<char32_t>(cp));
        i += length;
    }
    return result;
}

std::u32string decode_cp437(const std::vector<std::uint8_t>& bytes) {
    std::u32string result;
    result.reserve(bytes.size());
    for (std::uint8_t byte : bytes) {
        result.push_back(cp437_table[byte]);
    }
    return result;
}

std::u32string expand_tabs(const std::u32string& text) {
    std::u32string result;
    result.reserve(text.size());
    std::size_t column = 0;
    for (char32_t ch : text) {
        if (ch == U'\t') {
            const std::size_t spaces = 8 - (column % 8);
            result.append(spaces, U' ');
            column += spaces;
        } else {
            result.push_back(ch);
            ++column;
        }
    }
    return result;
}

std::vector<std::u32string> split_lines(const std::u32string& text) {
    std::vector<std::u32string> lines;
    std::u32string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char32_t ch = text[i];
        if (ch == U'\r') {
            lines.push_back(std::move(current));
            current.clear();
            if (i + 1 < text.size() && text[i + 1] == U'\n') {
                ++i;
            }
        } else if (ch == U'\n') {
            lines.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    lines.push_back(std::move(current));
    return lines;
}

} // namespace

char32_t cp437_to_unicode(std::uint8_t byte) noexcept {
    return cp437_table[byte];
}

namespace {

// Code points of ANSI content with control characters kept raw for the interpreter.
std::u32string ansi_text(const std::vector<std::uint8_t>& content, bool& utf8) {
    utf8 = is_valid_utf8(content);
    if (utf8) {
        const bool bom =
            content.size() >= 3 && content[0] == 0xEF && content[1] == 0xBB && content[2] == 0xBF;
        return decode_utf8(content, bom ? 3 : 0);
    }
    std::u32string text;
    text.reserve(content.size());
    for (const std::uint8_t b : content) {
        text.push_back(b < 0x20 ? static_cast<char32_t>(b) : cp437_table[b]);
    }
    return text;
}

// ANSI art (escape codes or an ANSi SAUCE record) laid out on its screen, or nothing.
std::optional<Document> decode_ansi(const std::vector<std::uint8_t>& bytes) {
    const std::optional<SauceInfo> sauce = parse_sauce(bytes);
    const std::size_t end = sauce.has_value() ? sauce->content_end : bytes.size();
    if (!looks_like_ansi(bytes, end, sauce)) {
        return std::nullopt;
    }
    const bool ansi_sauce = sauce.has_value() && is_ansi_sauce(*sauce);
    const int width = (ansi_sauce && sauce->width > 0) ? sauce->width : ansi_default_width;
    const bool ice = ansi_sauce ? sauce->ice_colors : true;
    const std::vector<std::uint8_t> content(bytes.begin(),
                                            bytes.begin() + static_cast<std::ptrdiff_t>(end));
    bool utf8 = false;
    Document doc = interpret_ansi(ansi_text(content, utf8), width, ice);
    doc.encoding = utf8 ? TextEncoding::utf8 : TextEncoding::cp437;
    return doc;
}

} // namespace

DecodeResult decode_document(const std::vector<std::uint8_t>& bytes, std::size_t max_bytes) {
    if (bytes.size() > max_bytes) {
        return {Document{}, false, "input exceeds maximum size"};
    }
    if (bytes.empty()) {
        Document doc;
        doc.lines.emplace_back();
        return {std::move(doc), true, nullptr};
    }
    if (std::optional<Document> ansi = decode_ansi(bytes)) {
        return {std::move(*ansi), true, nullptr};
    }
    const bool has_bom =
        bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF;
    TextEncoding encoding = TextEncoding::cp437;
    std::u32string text;
    if (has_bom) {
        if (is_valid_utf8(bytes)) {
            encoding = TextEncoding::utf8;
            text = decode_utf8(bytes, 3);
        } else {
            text = decode_cp437(bytes);
        }
    } else if (is_valid_utf8(bytes)) {
        encoding = TextEncoding::utf8;
        text = decode_utf8(bytes, 0);
    } else {
        text = decode_cp437(bytes);
    }
    Document doc;
    doc.encoding = encoding;
    doc.lines = split_lines(expand_tabs(text));
    return {std::move(doc), true, nullptr};
}

} // namespace pmnfo
