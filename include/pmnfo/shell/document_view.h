#pragma once

#include "pmnfo/shell/animated_fx.h"
#include "pmnfo/shell/ansi_layer.h"
#include "pmnfo/shell/com_ptr.h"
#include "pmnfo/shell/crt_overlay.h"
#include "pmnfo/shell/glyph_atlas.h"
#include "pmnfo/shell/text_glyph_atlas.h"
#include "pmnfo/shell/text_layer.h"
#include "pmnfo/water_sim.h"

#include "pmnfo/document.h"
#include "pmnfo/search.h"
#include "pmnfo/selection.h"
#include "pmnfo/settings.h"
#include "pmnfo/shell/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <d2d1.h>
#include <dwrite.h>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmnfo {

struct ContentColors {
    std::uint32_t bg = 0x1E1E24;
    std::uint32_t fg = 0xD4D4DC;
};

struct SparkleWord {
    std::size_t line = 0;
    std::size_t col = 0;
    std::size_t len = 0;
    float phase = 1.0f;
    float speed = 0.6f;
};

struct GlitchSlice {
    std::size_t start_line = 0;
    std::size_t line_count = 0;
    float offset_x = 0.0f;
};

struct AudioRipple {
    float doc_x = 0.0f;
    float doc_y = 0.0f;
    float radius = 0.0f;
    float strength = 0.0f;
    bool active = false;
};

struct EffectsAnimationState {
    float time_sec = 0.0f;
    float reveal_progress = 1.0f;
    float audio_energy = 0.0f;
    float ripple_cooldown = 0.0f;
    bool glitch_active = false;
    float glitch_timer = 0.0f;
    float next_glitch_delay = 2.8f;
    std::array<GlitchSlice, 4> glitch_slices{};
    std::array<SparkleWord, 18> sparkles{};
    std::array<AudioRipple, 4> ripples{};
};

ContentColors resolve_content_colors(const Settings& settings, const ThemeColors& theme) noexcept;
Document create_default_document();
enum class DocumentLoad { ok, unreadable, binary };
// Reads and decodes a text document; a binary file (see file_kind.h) is refused as `binary`.
DocumentLoad load_document_file_checked(const wchar_t* path, Document& out);
// Same, reporting only success.
bool load_document_file(const wchar_t* path, Document& out);

class ShellDocumentView {
  public:
    ShellDocumentView() = default;
    ~ShellDocumentView();

    ShellDocumentView(const ShellDocumentView&) = delete;
    ShellDocumentView& operator=(const ShellDocumentView&) = delete;

    void set_document(Document doc);
    const Document& document() const noexcept {
        return doc_;
    }
    // The shown document is ANSI art: drawn with its own colours and the VGA font, without
    // colouring effects, palette or invert (see ansi_view_settings).
    bool is_ansi() const noexcept {
        return doc_.ansi;
    }
    // Opacity of the shade smoothing in the last frame (0: the exact ANSI patterns are shown).
    float ansi_shade_opacity_drawn() const noexcept {
        return shade_opacity_;
    }
    // The shade smoothing is fading back to the exact patterns: more frames are needed.
    bool ansi_shade_settling() const noexcept {
        return doc_.ansi && settings_.ansi_shade_mode == AnsiShadeMode::smooth_while_scrolling &&
               shade_opacity_ > 0.0f;
    }

    void set_settings(const Settings& settings);
    const Settings& settings() const noexcept {
        return settings_;
    }

    void trigger_matrix_reveal() noexcept;
    // Shows the enabled colouring effect's reference background instead of the palette's.
    // Playing With Water: pointer path in viewport pixels (relative to the content area).
    void water_push(float x0, float y0, float x1, float y1);
    // Disables the water surface (Screensaver Mode) and clears it.
    void set_water_enabled(bool enabled) noexcept;
    bool water_active() const noexcept;
    // Sizes the water surface to the viewport (also done on every render).
    void water_resize(float width, float height) {
        water_.resize(width, height);
    }
    void set_effect_background(bool enabled) noexcept {
        effect_background_ = enabled;
        anim_fx_.set_background_override(enabled);
    }
    bool effect_background() const noexcept {
        return effect_background_;
    }
    // PNG export: the whole image (`width` x `height` px from the document origin) becomes the
    // window of window-anchored effects, so bands rendered one after another join seamlessly;
    // the CRT vignette is left out.
    void set_export_frame(float width, float height) noexcept {
        export_w_ = width;
        export_h_ = height;
    }
    // Freezes the effects at time `t` (PNG export): the reveal is complete.
    void set_effect_time(float t) noexcept {
        fx_.time_sec = t;
        fx_.reveal_progress = 1.0f;
    }
    float effect_time() const noexcept {
        return fx_.time_sec;
    }
    void set_audio_rms(float rms) noexcept {
        fx_.audio_energy = rms;
    }
    bool
    step_effects(float dt, bool audio_playing, float center_doc_x, float center_doc_y) noexcept;

    void discard_resources() noexcept;
    float content_height() const noexcept;
    float content_width() const noexcept;
    float line_height() const noexcept;
    // Number of offscreen render targets created so far (glow layers, bloom pyramid, smooth
    // bitmap-font target); they should only be created when the window size changes.
    long offscreen_target_creations() const noexcept {
        return offscreen_creations_;
    }
    // Test hooks: switch the colouring effects' soft glow layers off (--test-atlas-check), force
    // the reference rectangle path and full-area glow blends ("-rects" scenes), and the number
    // of glyph masks and phase masks drawn from the atlas.
    void set_soft_glow_enabled(bool enabled) noexcept {
        soft_glow_enabled_ = enabled;
    }
    void set_fast_path_enabled(bool enabled) noexcept {
        fast_path_enabled_ = enabled;
    }
    // Horizontal sub-pixel phases of the DirectWrite glyph atlas ("-ph<N>" scenes): 1, 4, 8 or 16;
    // anything else (0) keeps the per-mode default.
    void set_text_atlas_phases(int phases) noexcept {
        text_atlas_phases_ = TextGlyphAtlas::supported_phases(phases) ? phases : 0;
    }
    // Clips DirectWrite atlas glyphs to their cells in smooth mode too ("-clip" scenes; pixel-
    // perfect mode always clips).
    // Draws the effect passes from a per-frame text layer when possible ("-glyphs" scenes turn it
    // off to measure the per-glyph path).
    void set_text_layer_enabled(bool enabled) noexcept {
        text_layer_enabled_ = enabled;
    }
    void set_text_clip_always(bool enabled) noexcept {
        text_clip_always_ = enabled;
    }
    // How the DirectWrite atlas chose its phases (empty when the atlas was not used).
    std::string text_atlas_calibration() const {
        return frame_text_atlas_ != nullptr ? text_atlas_.calibration() : std::string();
    }
    long atlas_glyph_draws() const noexcept {
        return atlas_.draws() + text_atlas_.draws();
    }
    long atlas_phase_draws() const noexcept {
        return atlas_.phase_draws();
    }
    // Effect preparation and water simulation time since the last call (--frame-log).
    struct FrameTimings {
        double prepare_ms = 0.0;
        double water_ms = 0.0;
    };
    FrameTimings take_frame_timings() noexcept {
        const FrameTimings t{prepare_ms_, water_ms_};
        prepare_ms_ = 0.0;
        water_ms_ = 0.0;
        return t;
    }
    // Running draw statistics for the benchmarks and the frame log.
    struct DrawStats {
        long atlas_draws = 0;   // glyphs drawn from the atlas
        long phase_draws = 0;   // of those, glyphs with a sub-pixel phase mask
        long rect_glyphs = 0;   // glyphs drawn with rectangles or DrawText
        long rect_calls = 0;    // FillRectangle calls of those glyphs
        long masks_created = 0; // glyph masks rasterised and uploaded
        long layer_builds = 0;  // text layer redraws
        long layer_fills = 0;   // passes drawn from the text layer
    };
    DrawStats draw_stats() const noexcept {
        return {atlas_.draws() + text_atlas_.draws(),
                atlas_.phase_draws(),
                rect_glyphs_,
                rect_calls_,
                atlas_.rasterised() + text_atlas_.rasterised(),
                text_layer_.builds(),
                text_layer_.fills()};
    }
    // Measures the system font so content_width() uses the advance that is actually drawn.
    // Column check (tests): lines that would be laid out as one run although one of their
    // characters has another advance than the cell (every later column would shift). Returns
    // that count; `report` lists the counts of lines drawn as one run and cell by cell.
    int count_drifting_lines(IDWriteFactory* write_factory, std::wstring& report);
    void prepare_text_metrics(IDWriteFactory* write_factory) {
        if (!uses_bitmap_font()) {
            ensure_format(write_factory);
        }
    }
    float cell_width() const noexcept;
    // Horizontal advance of one character as drawn with the active font and zoom.
    float text_advance() const noexcept;

    TextPosition hit_test_position(
        float x, float y, float top_offset, float scroll_x, float scroll_y) const noexcept;
    void set_selection(const SelectionRange& range) noexcept;
    const SelectionRange& selection() const noexcept {
        return selection_;
    }
    bool has_selection() const noexcept;
    void clear_selection() noexcept;
    std::wstring selected_wstring() const;

    void set_search_query(const std::wstring& query);
    const std::wstring& search_query() const noexcept {
        return search_query_;
    }
    const std::vector<SearchMatch>& search_matches() const noexcept {
        return search_matches_;
    }
    std::size_t current_match_index() const noexcept {
        return current_match_;
    }
    bool next_search_match(float& out_target_scroll, float viewport_height) noexcept;
    bool prev_search_match(float& out_target_scroll, float viewport_height) noexcept;

    std::wstring link_at(float x, float y, float top_offset, float scroll_x, float scroll_y) const;

    void render(ID2D1RenderTarget* target,
                IDWriteFactory* write_factory,
                const ThemeColors& theme,
                float width,
                float top_offset,
                float bottom_limit,
                float scroll_x,
                float scroll_y,
                bool center_horizontally = false);

  private:
    bool uses_bitmap_font() const noexcept;
    bool ensure_format(IDWriteFactory* write_factory);
    void respawn_sparkle(SparkleWord& sw) noexcept;
    void render_system_line(ID2D1RenderTarget* target,
                            ID2D1Brush* text_brush,
                            const std::u32string& line,
                            float x,
                            float y,
                            float max_right,
                            float row_h);
    void render_ripple_line(ID2D1RenderTarget* target,
                            ID2D1Brush* base_brush,
                            ID2D1SolidColorBrush* hi_brush,
                            ID2D1SolidColorBrush* lo_brush,
                            const std::u32string& line,
                            std::size_t line_index,
                            float screen_x,
                            float screen_y,
                            float cell_w,
                            float row_h,
                            bool use_bitmap);
    // The selected DirectWrite font and the characters it lacks (resolved in ensure_format).
    void resolve_font(IDWriteFactory* write_factory,
                      IDWriteFontCollection* collection,
                      const wchar_t* family);
    bool font_lacks(char32_t cp);
    bool line_lacks_glyph(const std::u32string& line);
    // A box-drawing or block character the font lacks, drawn as pixel-snapped geometry filling
    // the cell (see box_glyphs.h).
    void draw_builtin_glyph(
        ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy, float row_h);
    // Another missing character: the fallback font's glyph, narrowed to the cell when wider.
    void draw_fallback_glyph(
        ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy, float row_h);
    // Draws one character at (gx, gy) with the bitmap font or DirectWrite.
    void draw_glyph(ID2D1RenderTarget* target,
                    ID2D1Brush* brush,
                    char32_t cp,
                    float gx,
                    float gy,
                    float cell_w,
                    float row_h,
                    bool use_bitmap);
    // Smooth Ripple: every glyph displaced by the animated radial wave.
    // Draws `line` glyph by glyph at its water / ripple displaced positions; a pass offset
    // (pass_dx, pass_dy) moves every glyph from its own displaced position, vertically by the
    // whole pixels its line's baseline moves (as DirectWrite snaps baselines).
    void render_smooth_ripple_line(ID2D1RenderTarget* target,
                                   ID2D1Brush* brush,
                                   const std::u32string& line,
                                   float x,
                                   float y,
                                   float cell_w,
                                   float row_h,
                                   bool use_bitmap,
                                   float pass_dx = 0.0f,
                                   float pass_dy = 0.0f);
    // y of a glyph at `glyph_y` moved by a pass at `pass_dy`, for a line at `line_y` (DIPs).
    void measure_text_metrics(IDWriteFactory* write_factory);
    bool text_layer_useful() const;
    float pass_glyph_y(float line_y, float glyph_y, float pass_dy, float sy, bool use_bitmap) const;
    struct GlowTarget {
        ComPtr<ID2D1BitmapRenderTarget> rt;
        ID2D1RenderTarget* owner = nullptr; // identity only
        D2D1_SIZE_F size{0.0f, 0.0f};
    };
    using DrawPassFn = std::function<void(ID2D1Brush*, const std::u32string&, float, float)>;
    // One visible line as this frame draws it: reveal state applied, glitch shift included.
    struct LineDraw {
        std::size_t index = 0;
        float x = 0.0f;
        float y = 0.0f;
        std::u32string display;
        std::u32string head; // Matrix reveal head glyphs (spaces elsewhere)
        bool has_head = false;
        bool glitched = false;
    };
    // Brushes of the text passes of a frame (null when the pass is off).
    struct PassBrushes {
        ID2D1Brush* shadow = nullptr;
        ID2D1Brush* split_red = nullptr;
        ID2D1Brush* split_blue = nullptr;
        ID2D1Brush* main = nullptr;
        ID2D1Brush* fx_fill = nullptr;
        ID2D1Brush* neon = nullptr;
        ID2D1Brush* glitch_red = nullptr;
        ID2D1Brush* glitch_cyan = nullptr;
        ID2D1Brush* matrix = nullptr;
    };
    // Geometry shared by the line drawing of a frame.
    struct LineGeometry {
        float cell_w = 0.0f;
        float row_h = 0.0f;
        float advance_w = 0.0f;
        float max_right = 0.0f;
        bool use_bitmap = false;
    };
    static bool line_visible(
        const LineDraw& ld, std::size_t first_vis, float row_h, float top, float bottom) noexcept;
    LineDraw make_line_draw(std::size_t index,
                            float base_x,
                            float base_y,
                            float row_h,
                            std::size_t first_vis,
                            float reveal_span) const;
    void apply_reveal(LineDraw& ld, float rel_line, float reveal_span) const;
    // Draws `line`'s text (white, glyph by glyph or DrawText, displaced when glyphs move).
    void draw_line_text(ID2D1RenderTarget* target,
                        ID2D1Brush* brush,
                        const LineDraw& line,
                        const LineGeometry& g);
    // Builds this frame's text layer from `lines`; false when the layer cannot be used.
    bool build_text_layer(ID2D1RenderTarget* target,
                          const std::vector<LineDraw>& lines,
                          const D2D1_RECT_F& area,
                          const LineGeometry& g);
    // Draws one text pass at (dx, dy) for every line: from the layer when the offset allows it,
    // otherwise line by line with `per_line`.
    void layer_pass(ID2D1RenderTarget* target,
                    ID2D1Brush* brush,
                    float dx,
                    float dy,
                    const std::vector<LineDraw>& lines,
                    const LineGeometry& g,
                    const std::function<void(const LineDraw&)>& per_line);
    // Whole-pixel layer offset of a pass that matches the per-glyph drawing exactly.
    bool exact_layer_offset(ID2D1RenderTarget* target,
                            float dx,
                            float dy,
                            const std::vector<LineDraw>& lines,
                            const LineGeometry& g,
                            int& ox,
                            int& oy) const;
    using LineDrawAt = std::function<void(const LineDraw&, ID2D1Brush*, float, float)>;
    void render_lines_with_ghosts(ID2D1RenderTarget* target,
                                  const std::vector<LineDraw>& lines,
                                  const PassBrushes& brushes,
                                  const LineGeometry& g,
                                  const LineDrawAt& draw_at);
    void render_line_overlays(ID2D1RenderTarget* target,
                              const std::vector<LineDraw>& lines,
                              const PassBrushes& brushes,
                              const LineGeometry& g,
                              const LineDrawAt& draw_at);
    // The visible lines' text passes in pass order, drawn from the text layer where possible.
    void render_lines_layered(ID2D1RenderTarget* target,
                              const ThemeColors& theme,
                              const std::vector<LineDraw>& lines,
                              const PassBrushes& brushes,
                              const LineGeometry& g);
    void render_layered_fx_passes(
        ID2D1RenderTarget* target,
        const std::vector<LineDraw>& lines,
        const PassBrushes& brushes,
        const LineGeometry& g,
        bool ghosts_per_line,
        const std::function<void(const LineDraw&, ID2D1Brush*, float, float)>& draw_at);
    // Draws every visible line (plus a margin) onto `target` with `brush`, shifted down by `dy`.
    using DrawLinesFn = std::function<void(ID2D1RenderTarget*, ID2D1Brush*, float)>;
    // Soft blurred glow: the text drawn into a 1/4 (level 0) or 1/8 (level 1) size offscreen
    // target and stretched back over `area` with linear filtering.
    void render_soft_glow(ID2D1RenderTarget* target,
                          const D2D1_RECT_F& area,
                          int level,
                          float opacity,
                          ID2D1Brush* brush,
                          float dy,
                          float spread,
                          const DrawLinesFn& draw_lines);
    bool ensure_glow_target(GlowTarget& gt, ID2D1RenderTarget* owner, D2D1_SIZE_F size);
    // Fast path: texel rectangle `used` of a glow layer (scale, spread) that covers
    // glow_bounds_, and the slightly larger `clip` to clear. False when it is empty.
    bool bounded_glow_rect(const D2D1_RECT_F& area,
                           float scale,
                           float spread,
                           D2D1_SIZE_F size,
                           D2D1_RECT_F& used,
                           D2D1_RECT_F& clip) const noexcept;
    std::optional<D2D1_RECT_F> text_bounds(std::size_t first,
                                           std::size_t last,
                                           float base_x,
                                           float base_y,
                                           float advance_w,
                                           float row_h) const noexcept;
    bool build_bloom_pyramid(ID2D1RenderTarget* target,
                             const D2D1_RECT_F& area,
                             ID2D1Brush* brush,
                             const DrawLinesFn& draw_lines);
    void render_bloom_halo(ID2D1RenderTarget* target,
                           const D2D1_RECT_F& area,
                           std::uint32_t rgb,
                           float wave,
                           const DrawLinesFn& draw_lines);
    void render_effect_glows(ID2D1RenderTarget* target,
                             const D2D1_RECT_F& area,
                             float row_h,
                             const DrawLinesFn& draw_lines);
    // Animated-effect glow passes and Summer Flames ghosts for one line (before the main pass).
    void render_fx_glow_passes(ID2D1RenderTarget* target,
                               ID2D1Brush* fill,
                               ID2D1Brush* neon,
                               const std::u32string& line,
                               float x,
                               float y,
                               float cell_w,
                               float row_h,
                               bool use_bitmap,
                               const DrawPassFn& draw_pass);
    void render_bitmap_line(ID2D1RenderTarget* target,
                            ID2D1Brush* text_brush,
                            const std::u32string& line,
                            float x,
                            float y,
                            float cell_w,
                            float row_h);
    void render_highlights(ID2D1RenderTarget* target,
                           const ThemeColors& theme,
                           std::size_t line_index,
                           float x,
                           float y,
                           float cell_w,
                           float row_h);
    void render_sparkles_on_line(ID2D1RenderTarget* target,
                                 std::size_t line_index,
                                 const std::u32string& line,
                                 float x,
                                 float y,
                                 float cell_w,
                                 float row_h);
    void render_copper_bars(ID2D1RenderTarget* target,
                            float width,
                            float top_offset,
                            float bottom_limit);
    void render_post_effects(ID2D1RenderTarget* target,
                             const ThemeColors& theme,
                             float width,
                             float top_offset,
                             float bottom_limit);
    void render_scene_direct(ID2D1RenderTarget* target,
                             IDWriteFactory* write_factory,
                             const ThemeColors& theme,
                             float width,
                             float top_offset,
                             float bottom_limit,
                             float scroll_x,
                             float scroll_y,
                             bool center_horizontally);
    // Geometry of one frame of render_scene_direct.
    struct SceneFrame {
        float width = 0.0f;
        float top_offset = 0.0f;
        float bottom_limit = 0.0f;
        float row_h = 0.0f;
        float cell_w = 0.0f;
        float advance_w = 0.0f;
        float dpi_y = 96.0f;
        std::size_t first_vis = 0;
        std::size_t vis_count = 0;
        float reveal_span = 0.0f;
        float base_x = 0.0f;
        float base_y = 0.0f;
        float max_right = 0.0f;
        bool use_bitmap = false;
        float window_top = 0.0f;
        float window_bottom = 0.0f;
        bool exporting = false;
    };
    // Text and effect brushes of one frame (null when the effect is off).
    struct FrameBrushes {
        float bloom_wave = 0.0f;
        float fg_alpha = 1.0f;
        std::uint32_t main_fg_rgb = 0;
        bool has_active_ripple = false;
        ComPtr<ID2D1SolidColorBrush> text_brush;
        ComPtr<ID2D1SolidColorBrush> ripple_hi_brush;
        ComPtr<ID2D1SolidColorBrush> ripple_lo_brush;
        ComPtr<ID2D1SolidColorBrush> shadow_brush;
        ComPtr<ID2D1SolidColorBrush> matrix_brush;
        ComPtr<ID2D1SolidColorBrush> glitch_red;
        ComPtr<ID2D1SolidColorBrush> glitch_cyan;
        ComPtr<ID2D1SolidColorBrush> split_red;
        ComPtr<ID2D1SolidColorBrush> split_blue;
        ComPtr<ID2D1SolidColorBrush> neon_brush;
    };
    void fill_page_background(ID2D1RenderTarget* target,
                              const ContentColors& colors,
                              float width,
                              float top_offset,
                              float bottom_limit);
    bool
    make_frame_brushes(ID2D1RenderTarget* target, const ContentColors& colors, FrameBrushes& fb);
    SceneFrame scene_frame(ID2D1RenderTarget* target,
                           float width,
                           float top_offset,
                           float bottom_limit,
                           float scroll_x,
                           float scroll_y,
                           bool center_horizontally,
                           bool use_bitmap) const;
    ID2D1Brush* prepare_scene_effects(ID2D1RenderTarget* target, const SceneFrame& f);
    std::vector<LineDraw> build_scene_layer(ID2D1RenderTarget* target,
                                            const SceneFrame& f,
                                            bool has_active_ripple,
                                            const LineGeometry& geo);
    void render_scene_glows(ID2D1RenderTarget* target,
                            const SceneFrame& f,
                            const std::vector<LineDraw>& layer_lines,
                            const FrameBrushes& fb);
    PassBrushes
    make_pass_brushes(ID2D1RenderTarget* target, FrameBrushes& fb, ID2D1Brush* ansi_fill);
    bool line_in_ripple(std::size_t i, float row_h) const;
    void render_line_direct(ID2D1RenderTarget* target,
                            const ThemeColors& theme,
                            const SceneFrame& f,
                            const FrameBrushes& fb,
                            const PassBrushes& brushes,
                            std::size_t i,
                            float y);

    void apply_view_settings();
    void update_px_per_dip(ID2D1RenderTarget* target) noexcept;
    float ansi_shade_opacity(float scroll_x, float scroll_y) noexcept;
    // Measures how ░ ▒ ▓ are drawn at the current cell size, display scaling and anti-aliasing
    // (white on black in an offscreen target, through the same glyph path) when any of them
    // changed; the shade cover colours are computed from it.
    void calibrate_shades(ID2D1RenderTarget* target);
    bool render_shade_sample(ID2D1Factory* factory, std::array<ShadeHistogram, 3>& out);
    ID2D1Brush* prepare_ansi_colors(ID2D1RenderTarget* target,
                                    std::size_t first_vis,
                                    std::size_t vis_count,
                                    float base_x,
                                    float base_y);

    Document doc_;
    std::uint64_t doc_generation_ = 0; // bumped by set_document (ANSI colour layer key)
    std::size_t max_line_chars_ = 80;
    Settings user_settings_; // as set by the window
    Settings settings_;      // what is drawn: user_settings_, adjusted for ANSI art
    AnsiColorLayer ansi_layer_;
    float px_per_dip_ = 1.0f; // display scaling of the last render target
    // Scroll of the previous frame, for the motion-dependent ANSI shade smoothing.
    float last_scroll_x_ = 0.0f;
    float last_scroll_y_ = 0.0f;
    std::uint64_t shade_motion_generation_ = 0;        // doc_generation_ the last scroll belongs to
    float shade_opacity_ = 0.0f;                       // smoothing drawn in the last frame
    std::array<ShadeHistogram, 3> shade_histograms_{}; // measured look of ░ ▒ ▓
    std::uint64_t shade_sample_key_ = 0;               // scale and mode they were measured at
    bool shade_histograms_valid_ = false;
    EffectsAnimationState fx_;
    SelectionRange selection_{};
    std::wstring search_query_;
    std::vector<SearchMatch> search_matches_;
    std::size_t current_match_ = 0;
    ComPtr<IDWriteTextFormat> text_format_;
    ComPtr<IDWriteFont> text_font_;           // the font text_format_ selects (glyph coverage)
    ComPtr<IDWriteFactory> fallback_factory_; // measures fallback glyphs
    std::unordered_map<char32_t, bool> font_lacks_;
    std::unordered_map<char32_t, float> fallback_width_;
    // Reused offscreen target for smoothed bitmap fonts (see render()).
    ComPtr<ID2D1BitmapRenderTarget> compat_target_;
    ID2D1RenderTarget* compat_owner_ = nullptr; // identity only
    D2D1_SIZE_F compat_size_{0.0f, 0.0f};
    FontPreset cached_font_ = FontPreset::modern;
    int cached_zoom_ = 100;
    float measured_cell_w_ = 8.0f;
    AnimatedFxRenderer anim_fx_;
    CrtOverlay crt_;
    WaterSim water_;
    bool water_enabled_ = true;
    bool water_was_active_ = false; // forces one repaint after the surface settles
    float scene_top_ = 0.0f;        // viewport top of the scene being drawn
    // Combined glyph offset (ripple/ocean + water) and water highlight at a glyph centre.
    D2D1_POINT_2F glyph_offset(float cx, float cy) const noexcept;
    bool displaced_glyphs() const noexcept;
    std::array<GlowTarget, 2> glow_targets_{};
    // Phosphor Bloom pyramid: full size, then 1/2 down to 1/16 (each a 2x2 average of the last).
    std::array<GlowTarget, 5> bloom_targets_{};
    // Glyph atlas for this frame (null when the rectangle path is used).
    GlyphAtlas atlas_;
    GlyphAtlas* frame_atlas_ = nullptr;
    // DirectWrite glyph atlas for this frame (null when DrawText is used).
    TextGlyphAtlas text_atlas_;
    TextGlyphAtlas* frame_text_atlas_ = nullptr;
    TextLayer text_layer_;
    bool text_layer_enabled_ = true;
    bool frame_layer_ = false;       // this frame's text layer is valid
    std::uint64_t layer_motion_ = 0; // bumped every frame while glyphs are displaced
    float text_baseline_ = 0.0f;     // DirectWrite first-line baseline (DIPs)
    void prepare_text_atlas(ID2D1RenderTarget* target, IDWriteFactory* write_factory);
    bool soft_glow_enabled_ = true;
    long rect_glyphs_ = 0;
    double prepare_ms_ = 0.0;
    double water_ms_ = 0.0;
    long rect_calls_ = 0;
    // Glyph atlas (bitmap fonts, when the self-test passes) and bounded glow blends; off for
    // the "-rects" reference scenes.
    bool fast_path_enabled_ = true;
    int text_atlas_phases_ = 0; // 0: per antialias mode
    bool text_clip_always_ = false;
    // Identifies the effects that decide which sub-pixel phases glyphs are drawn at; the atlas
    // drops its phase masks when it changes.
    int atlas_effect_key() const noexcept {
        const std::optional<AnimatedEffect> effect = active_color_effect(settings_);
        return (effect.has_value() ? static_cast<int>(*effect) + 1 : 0) |
               (settings_.fx_bad_dreams ? 1 << 5 : 0) |
               (settings_.fx_playing_with_water ? 1 << 6 : 0) |
               (settings_.fx_audio_pulse ? 1 << 7 : 0) | (settings_.fx_vhs_glitch ? 1 << 8 : 0) |
               (settings_.fx_drop_shadow ? 1 << 9 : 0);
    }
    // Padded bounds of the text the glow layers are drawn from (fast path only).
    std::optional<D2D1_RECT_F> glow_bounds_;
    long offscreen_creations_ = 0;
    bool effect_background_ = true;
    float export_w_ = 0.0f; // > 0: PNG export frame (see set_export_frame)
    float export_h_ = 0.0f;
};

} // namespace pmnfo
