#pragma once

#include "pmnfo/glyph_seam.h"
#include "pmnfo/phase_calibration.h"
#include "pmnfo/shell/com_ptr.h"

#include <cstdint>
#include <d2d1.h>
#include <dwrite.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace pmnfo {

// DirectWrite counterpart of GlyphAtlas: each character is drawn once by DirectWrite itself
// (white, in the screen's text antialias mode, with font fallback) into a scratch target at one
// of N horizontal sub-pixel phases (1 in aliased mode, 8 otherwise, as DrawText positions
// glyphs; a test may request 1, 4, 8 or 16), copied into one atlas bitmap
// and then drawn with FillOpacityMask for every pass. Like DrawText without
// D2D1_DRAW_TEXT_OPTIONS_NO_SNAP, the baseline is snapped to whole pixels vertically.
class TextGlyphAtlas {
  public:
    struct Params {
        IDWriteFactory* factory = nullptr;
        IDWriteTextFormat* format = nullptr;
        int font_key = 0;     // font preset and zoom
        float advance = 0.0f; // the font's (monospaced) advance
        int row_h = 0;
        D2D1_TEXT_ANTIALIAS_MODE mode = D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE;
        int phases = 0; // horizontal sub-pixel positions per pixel: 1, 4, 8 or 16; 0: per mode
    };

    // Readies the atlas for `owner` (the top-level target; its compatible targets share the
    // bitmap). Returns false when the atlas is unavailable.
    bool prepare(ID2D1RenderTarget* owner, const Params& params);
    void discard() noexcept;
    // Whether a whole line may be drawn glyph by glyph: the font draws pairs of characters
    // exactly like the characters on their own (no ligatures or kerning), and every character
    // of `line` has the font's advance.
    bool line_usable(const std::u32string& line);
    // Draws `cp` with its layout box's top-left corner at (gx, gy). Returns false when the
    // caller must draw it with DrawText instead.
    bool draw(ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy);

    // Neighbours of a glyph within a line (0: none, a space or the line end), drawn at `prev_gx`
    // and `next_gx`. Each side is split where neither glyph loses ink and no pixel is painted by
    // both (lossless_split on their ink masks), so overlapping neighbours leave no seam in
    // semi-transparent passes, as DrawText of the whole line; without such a split that side is
    // not clipped.
    struct CellClip {
        char32_t prev = 0;
        char32_t next = 0;
        float prev_gx = 0.0f;
        float next_gx = 0.0f;
    };
    // Like draw(), clipped by `clip` (ignored under a scaled transform).
    bool draw(ID2D1RenderTarget* target,
              ID2D1Brush* brush,
              char32_t cp,
              float gx,
              float gy,
              const CellClip& clip);

    long draws() const noexcept {
        return draws_;
    }
    long rasterised() const noexcept {
        return rasterised_;
    }
    // Whether the font forms ligatures or kerns (whole lines are then drawn with DrawText).
    bool ligatures() const noexcept {
        return ligatures_;
    }
    // How the phase count was chosen: "calibrated N classes (first offsets/32 a b c)", "fixed N"
    // (calibration unavailable) or "forced N" (a test's phase count).
    const std::string& calibration() const noexcept {
        return calibration_;
    }

    // Whether `phases` is a supported phase count (1, 4, 8 or 16).
    static bool supported_phases(int phases) noexcept;
    // `requested` when supported, otherwise the count matching DrawText in `mode`: 1 when aliased
    // (whole-pixel glyph positions), 8 otherwise.
    static int resolve_phases(int requested, D2D1_TEXT_ANTIALIAS_MODE mode) noexcept;
    static constexpr int gutter = 2; // transparent pixels around each mask (linear sampling)

  private:
    struct InkProbe; // software target rendering ink masks (defined in the .cpp)

    bool create_targets(ID2D1RenderTarget* owner);
    // Creates the ink-mask probe target once; false when it is unavailable.
    bool ensure_probe();
    // Renders `cp` white into the probe at the slot's glyph origin plus `offset` device pixels;
    // `bgra` receives the whole probe image.
    bool probe_render(char32_t cp, float offset, std::vector<std::uint8_t>& bgra);
    // Measures DirectWrite's horizontal position classes for this font, size and mode, and sets
    // phases_, table_ and calibration_ (fixed 1 / 8 when the probe fails).
    void calibrate();
    // Sub-pixel offset (device pixels) a phase is rasterised at.
    float phase_offset(int phase) const noexcept;
    // Ink mask of `cp` at phase 0, rendered once like the atlas slot; null when unavailable.
    const InkMask* ink_mask(char32_t cp);
    // Cached lossless_split of `a` followed by `b` with origins `gap` pixels apart.
    std::optional<int> pair_split(char32_t a, char32_t b, int gap);
    // Pixels to leave out at the left and right of the slot of `cp` (glyph origin `origin_x`,
    // slot left edge `slot_x`, device pixels) for the neighbours in `clip`.
    void clip_cuts(const CellClip& clip,
                   char32_t cp,
                   float origin_x,
                   float slot_x,
                   const D2D1_MATRIX_3X2_F& m,
                   float sx,
                   float& cut_left,
                   float& cut_right);
    bool char_usable(char32_t cp);
    int find_or_add(char32_t cp, int phase);
    bool rasterise(char32_t cp, int phase, int slot);
    D2D1_RECT_F slot_rect(int slot) const noexcept;
    // Snapped device x of a glyph origin and its phase.
    float snapped_origin(float dev_x, int& phase) const noexcept;
    // Draws the slot with its top-left corner at (x, y) in DIPs, leaving out `cut_left` and
    // `cut_right` whole device pixels at its sides.
    void draw_slot(ID2D1RenderTarget* target,
                   ID2D1Brush* brush,
                   int slot,
                   float x,
                   float y,
                   float cut_left,
                   float cut_right);

    ComPtr<ID2D1Bitmap> bitmap_;
    ComPtr<ID2D1BitmapRenderTarget> scratch_;
    ComPtr<ID2D1SolidColorBrush> white_;
    ComPtr<IDWriteFactory> factory_;
    ComPtr<IDWriteTextFormat> format_;
    ID2D1RenderTarget* owner_ = nullptr; // identity only
    Params params_{};
    int phases_ = 1;
    int cell_ = 0;   // whole-pixel advance (left padding of a slot)
    int slot_w_ = 0; // slot size without gutters
    int slot_h_ = 0;
    int pad_y_ = 0; // rows above the layout box inside a slot
    int cols_ = 0;
    int capacity_ = 0;
    int used_ = 0;
    float baseline_ = 0.0f;
    bool failed_ = false;
    bool ligatures_ = false;
    long draws_ = 0;
    long rasterised_ = 0;
    std::unordered_map<std::uint64_t, int> entries_; // code point and phase -> slot (-1: none)
    std::unordered_map<char32_t, bool> usable_;      // advance check per code point
    std::shared_ptr<InkProbe> probe_;
    bool probe_failed_ = false;
    std::optional<PhaseTable> table_; // measured classes (none: fixed or forced phases)
    std::string calibration_;
    std::unordered_map<char32_t, InkMask> masks_;   // ink mask per code point (empty: none)
    std::unordered_map<std::uint64_t, int> splits_; // pair and gap -> split (no_split: none)
};

// Whether drawing the probe strings whole and character by character gives the same pixels
// with `format` (false when the font forms ligatures or kerns). Rendered once per font in a
// software target.
bool font_draws_per_character(IDWriteTextFormat* format,
                              float advance,
                              D2D1_TEXT_ANTIALIAS_MODE mode);

} // namespace pmnfo
