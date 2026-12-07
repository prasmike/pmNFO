#include "pmnfo/ansi.h"

#include "pmnfo/bitmap_font.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace pmnfo {

namespace {

constexpr std::size_t sauce_size = 128;
constexpr std::size_t comment_line_size = 64;
constexpr char32_t esc = 0x1B;
constexpr int default_fg = 7;
constexpr int max_params = 16;
constexpr int max_param_value = 9999;

constexpr std::array<std::uint32_t, 16> vga_palette = {0x000000,
                                                       0xAA0000,
                                                       0x00AA00,
                                                       0xAA5500,
                                                       0x0000AA,
                                                       0xAA00AA,
                                                       0x00AAAA,
                                                       0xAAAAAA,
                                                       0x555555,
                                                       0xFF5555,
                                                       0x55FF55,
                                                       0xFFFF55,
                                                       0x5555FF,
                                                       0xFF55FF,
                                                       0x55FFFF,
                                                       0xFFFFFF};

std::uint16_t read_le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

// A colour: a VGA palette index (0-15, brightened by bold / iCE) or a direct RGB value.
struct Color {
    int index = 0; // -1: rgb is used as is
    std::uint32_t rgb = 0;
};

// Parameters of one CSI sequence.
struct Csi {
    std::array<int, max_params> params{};
    int count = 0;
    char32_t final_char = 0;
    int param(int i, int fallback) const noexcept {
        return (i < count && params[static_cast<std::size_t>(i)] > 0)
                   ? params[static_cast<std::size_t>(i)]
                   : fallback;
    }
};

// Reads a CSI sequence starting after "ESC [" at `i`; returns the index after its final byte.
std::size_t read_csi(const std::u32string& text, std::size_t i, Csi& out) noexcept {
    bool in_param = false;
    while (i < text.size()) {
        const char32_t c = text[i++];
        if (c >= U'0' && c <= U'9') {
            if (!in_param && out.count < max_params) {
                ++out.count;
                in_param = true;
            }
            int& v = out.params[static_cast<std::size_t>(std::max(0, out.count - 1))];
            v = std::min(max_param_value, v * 10 + static_cast<int>(c - U'0'));
        } else if (c == U';') {
            if (!in_param && out.count < max_params) {
                ++out.count; // an empty parameter counts as 0
            }
            in_param = false;
        } else if (c >= 0x40 && c <= 0x7E) {
            out.final_char = c;
            return i;
        } else if (c < 0x20 || c > 0x7E) {
            return i - 1; // malformed: resume at this character
        }
    }
    return i;
}

class AnsiScreen {
  public:
    AnsiScreen(int width, bool ice) : width_(width), ice_(ice) {}

    void write(char32_t ch);
    void control(char32_t ch);
    void apply_csi(const Csi& csi);
    Document finish();

  private:
    void apply_sgr(const Csi& csi);
    std::size_t apply_extended(const Csi& csi, std::size_t i, Color& target) const noexcept;
    void erase_display(int mode);
    void erase_line(int mode);
    CellColor current_colors() const noexcept;
    bool ensure_row(std::size_t row);

    int width_;
    bool ice_;
    int x_ = 0;
    std::size_t y_ = 0;
    int saved_x_ = 0;
    std::size_t saved_y_ = 0;
    Color fg_{default_fg, 0};
    Color bg_{0, 0};
    bool bold_ = false;
    bool blink_ = false;
    bool reverse_ = false;
    std::vector<std::u32string> rows_;
    std::vector<std::vector<CellColor>> cells_;
};

std::uint32_t resolve(const Color& c, bool brighten) noexcept {
    if (c.index < 0) {
        return c.rgb;
    }
    const int idx = (brighten && c.index < 8) ? c.index + 8 : c.index;
    return vga_color(idx);
}

CellColor AnsiScreen::current_colors() const noexcept {
    CellColor out;
    out.fg = resolve(fg_, bold_);
    out.bg = resolve(bg_, blink_ && ice_);
    if (reverse_) {
        std::swap(out.fg, out.bg);
    }
    return out;
}

bool AnsiScreen::ensure_row(std::size_t row) {
    if (row >= ansi_max_rows) {
        return false;
    }
    if (rows_.size() <= row) {
        rows_.resize(row + 1);
        cells_.resize(row + 1);
    }
    return true;
}

void AnsiScreen::write(char32_t ch) {
    if (ensure_row(y_)) {
        std::u32string& row = rows_[y_];
        std::vector<CellColor>& cells = cells_[y_];
        const auto col = static_cast<std::size_t>(x_);
        if (row.size() <= col) {
            row.resize(col + 1, U' ');
            cells.resize(col + 1, CellColor{});
        }
        row[col] = ch;
        cells[col] = current_colors();
    }
    if (++x_ >= width_) {
        x_ = 0;
        ++y_;
    }
}

void AnsiScreen::control(char32_t ch) {
    switch (ch) {
    case U'\r':
        x_ = 0;
        break;
    case U'\n': // ANSI art files use LF as a new line (as ANSI.SYS-era viewers do)
        x_ = 0;
        ++y_;
        break;
    case U'\t':
        x_ = std::min(width_ - 1, (x_ / 8 + 1) * 8);
        break;
    case U'\b':
        x_ = std::max(0, x_ - 1);
        break;
    default:
        write(cp437_to_unicode(static_cast<std::uint8_t>(ch)));
        break;
    }
}

void AnsiScreen::erase_display(int mode) {
    if (mode == 2) {
        rows_.clear();
        cells_.clear();
        x_ = 0;
        y_ = 0;
    }
}

void AnsiScreen::erase_line(int mode) {
    if (y_ >= rows_.size()) {
        return;
    }
    const auto col = static_cast<std::size_t>(x_);
    if (mode == 0 && col < rows_[y_].size()) {
        rows_[y_].resize(col);
        cells_[y_].resize(col);
    } else if (mode == 2) {
        rows_[y_].clear();
        cells_[y_].clear();
    }
}

void AnsiScreen::apply_csi(const Csi& csi) {
    const int n = csi.param(0, 1);
    switch (csi.final_char) {
    case U'A':
        y_ = (static_cast<std::size_t>(n) > y_) ? 0 : y_ - static_cast<std::size_t>(n);
        break;
    case U'B':
        y_ += static_cast<std::size_t>(n);
        break;
    case U'C':
        x_ = std::min(width_ - 1, x_ + n);
        break;
    case U'D':
        x_ = std::max(0, x_ - n);
        break;
    case U'H':
    case U'f':
        y_ = static_cast<std::size_t>(csi.param(0, 1) - 1);
        x_ = std::min(width_ - 1, csi.param(1, 1) - 1);
        break;
    case U'J':
        erase_display(csi.count > 0 ? csi.params[0] : 0);
        break;
    case U'K':
        erase_line(csi.count > 0 ? csi.params[0] : 0);
        break;
    case U's':
        saved_x_ = x_;
        saved_y_ = y_;
        break;
    case U'u':
        x_ = saved_x_;
        y_ = saved_y_;
        break;
    case U'm':
        apply_sgr(csi);
        break;
    default:
        break; // other sequences are skipped
    }
}

// 38;5;n and 38;2;r;g;b (and the same with 48): sets `target`, returns the index of the last
// parameter used.
std::size_t
AnsiScreen::apply_extended(const Csi& csi, std::size_t i, Color& target) const noexcept {
    const auto at = [&](std::size_t k) {
        return k < static_cast<std::size_t>(csi.count) ? csi.params[k] : 0;
    };
    if (at(i + 1) == 5) {
        target = Color{-1, xterm_color(at(i + 2))};
        return i + 2;
    }
    if (at(i + 1) == 2) {
        const auto ch = [&](std::size_t k) {
            return static_cast<std::uint32_t>(std::clamp(at(k), 0, 255));
        };
        target = Color{-1, (ch(i + 2) << 16) | (ch(i + 3) << 8) | ch(i + 4)};
        return i + 4;
    }
    return i + 1;
}

void AnsiScreen::apply_sgr(const Csi& csi) {
    const std::size_t count = csi.count == 0 ? 1 : static_cast<std::size_t>(csi.count);
    for (std::size_t i = 0; i < count; ++i) {
        const int p = csi.params[i];
        if (p == 0) {
            fg_ = Color{default_fg, 0};
            bg_ = Color{0, 0};
            bold_ = blink_ = reverse_ = false;
        } else if (p == 1 || p == 2 || p == 22) {
            bold_ = (p == 1);
        } else if (p == 5 || p == 6 || p == 25) {
            blink_ = (p != 25);
        } else if (p == 7 || p == 27) {
            reverse_ = (p == 7);
        } else if (p >= 30 && p <= 37) {
            fg_ = Color{p - 30, 0};
        } else if (p >= 40 && p <= 47) {
            bg_ = Color{p - 40, 0};
        } else if (p >= 90 && p <= 97) {
            fg_ = Color{p - 90 + 8, 0};
        } else if (p >= 100 && p <= 107) {
            bg_ = Color{p - 100 + 8, 0};
        } else if (p == 39) {
            fg_ = Color{default_fg, 0};
        } else if (p == 49) {
            bg_ = Color{0, 0};
        } else if (p == 38 || p == 48) {
            i = apply_extended(csi, i, p == 38 ? fg_ : bg_);
        }
    }
}

Document AnsiScreen::finish() {
    Document doc;
    doc.ansi = true;
    doc.columns = width_;
    // Trailing blanks with the default black background carry nothing visible.
    for (std::size_t r = 0; r < rows_.size(); ++r) {
        while (!rows_[r].empty() && rows_[r].back() == U' ' && cells_[r].back().bg == 0) {
            rows_[r].pop_back();
            cells_[r].pop_back();
        }
    }
    doc.lines = std::move(rows_);
    doc.cells = std::move(cells_);
    if (doc.lines.empty()) {
        doc.lines.emplace_back();
        doc.cells.emplace_back();
    }
    return doc;
}

} // namespace

std::uint32_t vga_color(int index) noexcept {
    return vga_palette[static_cast<std::size_t>(std::clamp(index, 0, 15))];
}

std::uint32_t xterm_color(int index) noexcept {
    index = std::clamp(index, 0, 255);
    if (index < 16) {
        return vga_color(index);
    }
    if (index >= 232) {
        const auto g = static_cast<std::uint32_t>(8 + (index - 232) * 10);
        return (g << 16) | (g << 8) | g;
    }
    static constexpr std::array<std::uint32_t, 6> level = {0, 95, 135, 175, 215, 255};
    const int c = index - 16;
    return (level[static_cast<std::size_t>(c / 36)] << 16) |
           (level[static_cast<std::size_t>((c / 6) % 6)] << 8) |
           level[static_cast<std::size_t>(c % 6)];
}

std::size_t sauce_content_end(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size < sauce_size) {
        return size;
    }
    const std::uint8_t* rec = data + size - sauce_size;
    if (std::memcmp(rec, "SAUCE00", 7) != 0) {
        return size;
    }
    std::size_t end = size - sauce_size;
    const std::size_t comments = rec[104];
    const std::size_t block = 5 + comments * comment_line_size;
    if (comments > 0 && end >= block && std::memcmp(data + end - block, "COMNT", 5) == 0) {
        end -= block;
    }
    while (end > 0 && data[end - 1] == 0x1A) {
        --end;
    }
    return end;
}

std::optional<SauceInfo> parse_sauce(const std::vector<std::uint8_t>& bytes) {
    const std::size_t end = sauce_content_end(bytes.data(), bytes.size());
    if (end == bytes.size()) {
        return std::nullopt;
    }
    const std::uint8_t* rec = bytes.data() + bytes.size() - sauce_size;
    SauceInfo info;
    info.data_type = rec[94];
    info.file_type = rec[95];
    info.width = read_le16(rec + 96);
    info.ice_colors = (rec[105] & 0x01) != 0;
    info.content_end = end;
    return info;
}

bool is_ansi_sauce(const SauceInfo& sauce) noexcept {
    return sauce.data_type == 1 && sauce.file_type == 1;
}

bool looks_like_ansi(const std::vector<std::uint8_t>& bytes,
                     std::size_t end,
                     const std::optional<SauceInfo>& sauce) {
    if (sauce.has_value() && is_ansi_sauce(*sauce)) {
        return true;
    }
    end = std::min(end, bytes.size());
    for (std::size_t i = 0; i + 2 < end; ++i) {
        if (bytes[i] != 0x1B || bytes[i + 1] != '[') {
            continue;
        }
        std::size_t k = i + 2;
        while (k < end &&
               ((bytes[k] >= '0' && bytes[k] <= '9') || bytes[k] == ';' || bytes[k] == '?')) {
            ++k;
        }
        if (k < end && bytes[k] >= 0x40 && bytes[k] <= 0x7E) {
            return true;
        }
    }
    return false;
}

Document interpret_ansi(const std::u32string& text, int width, bool ice_colors) {
    AnsiScreen screen(std::clamp(width, 1, ansi_max_width), ice_colors);
    std::size_t i = 0;
    while (i < text.size()) {
        const char32_t c = text[i];
        if (c == 0x1A) {
            break; // DOS end of file
        }
        if (c == esc && i + 1 < text.size() && text[i + 1] == U'[') {
            Csi csi;
            i = read_csi(text, i + 2, csi);
            screen.apply_csi(csi);
        } else if (c == esc) {
            // Other escape sequences: ESC and one character, or ESC ( / ) and a charset id.
            const bool charset =
                i + 1 < text.size() && (text[i + 1] == U'(' || text[i + 1] == U')');
            i += charset ? 3 : 2;
        } else if (c < 0x20) {
            screen.control(c);
            ++i;
        } else {
            screen.write(c);
            ++i;
        }
    }
    return screen.finish();
}

std::optional<float> shade_glyph_coverage(char32_t ch) noexcept {
    if (ch != U'\u2591' && ch != U'\u2592' && ch != U'\u2593') {
        return std::nullopt;
    }
    const GlyphReference glyph = find_bitmap_glyph(BitmapFontId::vga, ch);
    if (glyph.bitmap == nullptr) {
        return std::nullopt;
    }
    constexpr int rows = 16;
    int lit = 0;
    for (int r = 0; r < rows; ++r) {
        for (std::uint8_t bits = glyph.bitmap[r]; bits != 0;
             bits &= static_cast<std::uint8_t>(bits - 1)) {
            ++lit;
        }
    }
    return static_cast<float>(lit) / static_cast<float>(rows * 8);
}

float shade_smoothing(float motion_px, float previous) noexcept {
    const float prev = std::clamp(previous, 0.0f, 1.0f);
    if (std::abs(motion_px) > ansi_motion_epsilon_px) {
        return std::min(1.0f, prev + ansi_smoothing_rise);
    }
    const float out = prev * ansi_smoothing_decay;
    return out < 0.02f ? 0.0f : out;
}

namespace {

float srgb_to_linear(float c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float c) noexcept {
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

} // namespace

std::uint32_t pattern_mix_rgb(std::uint32_t fg, std::uint32_t bg, float coverage) noexcept {
    const float t = std::clamp(coverage, 0.0f, 1.0f);
    std::uint32_t out = 0;
    for (const int shift : {16, 8, 0}) {
        const float f = srgb_to_linear(static_cast<float>((fg >> shift) & 0xFFU) / 255.0f);
        const float b = srgb_to_linear(static_cast<float>((bg >> shift) & 0xFFU) / 255.0f);
        const float v = linear_to_srgb(b + (f - b) * t);
        out |= static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)) << shift;
    }
    return out;
}

std::uint32_t
pattern_mix_rgb(std::uint32_t fg, std::uint32_t bg, const ShadeHistogram& hist) noexcept {
    double total = 0.0;
    for (const std::uint32_t n : hist) {
        total += static_cast<double>(n);
    }
    if (total <= 0.0) {
        return bg;
    }
    std::uint32_t out = 0;
    for (const int shift : {16, 8, 0}) {
        const float f = static_cast<float>((fg >> shift) & 0xFFU);
        const float b = static_cast<float>((bg >> shift) & 0xFFU);
        double light = 0.0;
        for (std::size_t h = 0; h < hist.size(); ++h) {
            if (hist[h] == 0) {
                continue;
            }
            const float drawn = (b + (f - b) * static_cast<float>(h) / 255.0f) / 255.0f;
            light += static_cast<double>(hist[h]) * static_cast<double>(srgb_to_linear(drawn));
        }
        const float v = linear_to_srgb(static_cast<float>(light / total));
        out |= static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)) << shift;
    }
    return out;
}

} // namespace pmnfo
