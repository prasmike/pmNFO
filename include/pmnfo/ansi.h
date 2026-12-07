#pragma once

#include "pmnfo/document.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmnfo {

// SAUCE record (https://www.acid.org/info/sauce/sauce.htm): the last 128 bytes of a file,
// optionally preceded by a COMNT block and the DOS EOF character.
struct SauceInfo {
    std::uint8_t data_type = 0;  // 1 = Character
    std::uint8_t file_type = 0;  // with data type 1: 1 = ANSi
    int width = 0;               // TInfo1, columns (0 = not given)
    bool ice_colors = false;     // ANSiFlags bit 0: non-blink mode (bright backgrounds)
    std::size_t content_end = 0; // bytes before the COMNT block / EOF / record
};

constexpr int ansi_default_width = 80;
constexpr int ansi_max_width = 1000;
constexpr std::size_t ansi_max_rows = 4096;

std::optional<SauceInfo> parse_sauce(const std::vector<std::uint8_t>& bytes);

// Bytes before a trailing SAUCE record, its COMNT block and the EOF characters; `size` when the
// data has no SAUCE record.
std::size_t sauce_content_end(const std::uint8_t* data, std::size_t size) noexcept;

// True when the SAUCE record marks ANSi art.
bool is_ansi_sauce(const SauceInfo& sauce) noexcept;

// True when `bytes[0, end)` contain an ANSI control sequence (ESC '[' parameters and a final
// byte '@'-'~') or the SAUCE record marks ANSi art.
bool looks_like_ansi(const std::vector<std::uint8_t>& bytes,
                     std::size_t end,
                     const std::optional<SauceInfo>& sauce);

// The 16 VGA colours (0-7 normal, 8-15 bright) and the xterm 256-colour palette entry `n`.
std::uint32_t vga_color(int index) noexcept;
std::uint32_t xterm_color(int index) noexcept;

// Lays out ANSI art on a `width`-column screen as ANSI.SYS does. `text` holds code points with
// control characters kept raw (ESC, CR, LF, TAB, BS); other control characters are drawn as
// their CP437 glyphs. With `ice_colors` the blink attribute selects a bright background.
Document interpret_ansi(const std::u32string& text, int width, bool ice_colors);

// Share of lit pixels of a CP437 shade glyph (░ ▒ ▓) in the VGA font; nothing for other
// characters. Its 1-pixel checkerboard cannot move by one screen pixel without inverting, so
// while scrolling it is shown as this mix of its foreground and background colour.
std::optional<float> shade_glyph_coverage(char32_t ch) noexcept;

// Colour a pattern of `coverage` foreground pixels on background looks like: the mix is made in
// linear light (sRGB decoded, averaged, encoded again), as the eye and the display average a fine
// pattern. Averaging the sRGB values instead would look clearly darker (128 instead of 188 for
// half white on black).
std::uint32_t pattern_mix_rgb(std::uint32_t fg, std::uint32_t bg, float coverage) noexcept;

// Histogram of how a shade glyph is actually drawn: bin h counts screen pixels that get
// h / 255 of the foreground (0 = background, 255 = foreground; edge pixels of fractional scales
// fall in between). Measured by drawing the glyph white on black at the current scale.
using ShadeHistogram = std::array<std::uint32_t, 256>;

// Colour a drawn pattern looks like: each pixel is the sRGB blend the renderer produces for its
// intensity, and the pixels are averaged in linear light. With a histogram of only 0 and 255
// this equals pattern_mix_rgb with the share of 255. Returns `bg` for an empty histogram.
std::uint32_t
pattern_mix_rgb(std::uint32_t fg, std::uint32_t bg, const ShadeHistogram& hist) noexcept;

// Opacity of the smoothed shade colour for a frame that moved by `motion_px` screen pixels,
// given the opacity of the previous frame. While the art moves at all (even slow inertia that
// moves the drawing only every other frame) it rises to full in ansi_smoothing_rise steps;
// once it rests it fades out by ansi_smoothing_decay per frame (about 0.2 s at 60 Hz) to 0,
// where the exact pattern shows.
constexpr float ansi_motion_epsilon_px = 0.01f;
constexpr float ansi_smoothing_rise = 0.5f;
constexpr float ansi_smoothing_decay = 0.7f;
float shade_smoothing(float motion_px, float previous) noexcept;

} // namespace pmnfo
