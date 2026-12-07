#pragma once

#include "pmnfo/bitmap_font.h"
#include "pmnfo/glyph_mask.h"
#include "pmnfo/shell/com_ptr.h"

#include <cstdint>
#include <d2d1.h>
#include <unordered_map>
#include <vector>

namespace pmnfo {

// Fast path of Blooming Spring and Arcade Nights Test: bitmap-font glyphs rasterised once into
// white coverage layers in one atlas bitmap (see GlyphLayers) and drawn with one
// FillOpacityMask per layer, instead of one FillRectangle per run of set pixels. The layers
// reproduce the rectangle path exactly at an integer device position, and with phase masks
// enabled also at the few sub-pixel phases an effect uses; otherwise draw() declines and the
// caller uses the rectangle path.
class GlyphAtlas {
  public:
    // Readies the atlas for `owner` (the top-level target; its compatible targets share the
    // bitmap), `font` and the integer cell size. Returns false when the atlas is unavailable.
    // `effect_key` identifies the active effects: when it changes, every sub-pixel phase is
    // evicted.
    bool
    prepare(ID2D1RenderTarget* owner, BitmapFontId font, int cell_w, int row_h, int effect_key);
    void discard() noexcept;
    // Starts a frame: sub-pixel phases not used since the previous frame may be evicted (and
    // their slots reused) when a new phase needs room, so offsets that change every frame (flame
    // flicker) keep using the atlas.
    void begin_frame() noexcept {
        ++frame_;
    }
    // Draws `cp` with its cell's top-left corner at (gx, gy). Returns false when the caller must
    // draw the glyph with the rectangle path instead.
    bool draw(ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy);
    // Glyphs drawn from the atlas so far, and those drawn with a sub-pixel phase mask.
    long draws() const noexcept {
        return draws_;
    }
    long phase_draws() const noexcept {
        return phase_draws_;
    }
    // Glyph masks rasterised and uploaded so far.
    long rasterised() const noexcept {
        return rasterised_;
    }

    static constexpr int slot_cols = 64;
    static constexpr int slot_rows = 32;
    static constexpr int gutter = 2;     // transparent pixels around each mask (linear sampling)
    static constexpr int max_phases = 8; // sub-pixel phases in use per frame

  private:
    struct Entry {
        std::vector<int> slots; // one atlas slot per coverage layer
    };
    struct Phase {
        int key = 0;
        long last_frame = 0;
    };
    const Entry* find_or_add(char32_t cp, int qx, int qy);
    bool touch_phase(int phase);
    void evict_phase(std::size_t index);
    void evict_all_phases();
    bool exact_phase(float x, int ix, float qx, float y, int iy, float qy) noexcept;
    bool upload_layer(const std::vector<std::uint8_t>& layer, int slot);
    D2D1_RECT_F slot_rect(int slot) const noexcept;

    ComPtr<ID2D1Bitmap> bitmap_;
    ID2D1RenderTarget* owner_ = nullptr; // identity only
    BitmapFontId font_ = BitmapFontId::vga;
    int cell_w_ = 0;
    int row_h_ = 0;
    int used_ = 0;
    bool failed_ = false;
    int effect_key_ = 0;
    long frame_ = 0;
    long draws_ = 0;
    long phase_draws_ = 0;
    long rasterised_ = 0;
    std::unordered_map<std::uint64_t, Entry> entries_; // code point, phase x, phase y
    std::vector<Phase> phases_;                        // sub-pixel (qx, qy) keys in use
    std::vector<int> free_slots_;                      // slots of evicted phase masks
    // Last row check (one per line and pass): exact y, whole pixel, phase and result.
    float checked_y_ = 0.5f;
    int checked_iy_ = 0;
    float checked_qy_ = -1.0f;
    bool checked_y_ok_ = false;
    GlyphLayers scratch_;
};

// Whether FillOpacityMask paints on this system: checked once per process by drawing a known
// mask into a small software target and reading it back (Wine implements it as a no-op). When
// it does not, every effect uses the rectangle path.
bool glyph_atlas_supported();

} // namespace pmnfo
