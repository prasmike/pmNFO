#include "pmnfo/shell/document_view.h"

#include "pmnfo/ansi.h"
#include "pmnfo/bitmap_font.h"
#include "pmnfo/box_glyphs.h"
#include "pmnfo/effect_catalog.h"
#include "pmnfo/file_io.h"
#include "pmnfo/file_kind.h"
#include "pmnfo/palette.h"
#include "pmnfo/shell/font_loader.h"
#include "pmnfo/shell/offscreen_target.h"

#include <wincodec.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace pmnfo {
namespace {

// One bitmap-font glyph as a FillRectangle per run of set pixels in each of its 16 rows, snapped
// to whole pixels. Returns the number of rectangles drawn.
long fill_glyph_rects(ID2D1RenderTarget* target,
                      ID2D1Brush* brush,
                      const std::uint8_t* bitmap,
                      float gx,
                      float y,
                      float px_w,
                      float px_h) {
    long calls = 0;
    for (std::size_t row = 0; row < 16; ++row) {
        const std::uint8_t bits = bitmap[row];
        if (bits == 0) {
            continue;
        }
        const float py = y + static_cast<float>(row) * px_h;
        std::size_t bit = 0;
        while (bit < 8) {
            if ((bits & (0x80U >> bit)) == 0) {
                ++bit;
                continue;
            }
            const std::size_t start_bit = bit;
            while (bit < 8 && (bits & (0x80U >> bit)) != 0) {
                ++bit;
            }
            const float rx0 = gx + static_cast<float>(start_bit) * px_w;
            const float rx1 = gx + static_cast<float>(bit) * px_w;
            target->FillRectangle(
                D2D1::RectF(std::floor(rx0), std::floor(py), std::ceil(rx1), std::ceil(py + px_h)),
                brush);
            ++calls;
        }
    }
    return calls;
}

// Blends a soft glow layer (texels `used`) onto `dst`, plus four copies offset by `spread`
// pixels at reduced opacity that widen the halo.
void composite_glow(ID2D1RenderTarget* target,
                    ID2D1Bitmap* bmp,
                    const D2D1_RECT_F& dst,
                    const D2D1_RECT_F& used,
                    float opacity,
                    float spread) {
    target->DrawBitmap(bmp, dst, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &used);
    if (spread <= 0.0f) {
        return;
    }
    const std::array<D2D1_POINT_2F, 4> offsets = {D2D1::Point2F(spread, 0.0f),
                                                  D2D1::Point2F(-spread, 0.0f),
                                                  D2D1::Point2F(0.0f, spread),
                                                  D2D1::Point2F(0.0f, -spread)};
    for (const D2D1_POINT_2F& o : offsets) {
        const D2D1_RECT_F r =
            D2D1::RectF(dst.left + o.x, dst.top + o.y, dst.right + o.x, dst.bottom + o.y);
        target->DrawBitmap(bmp, r, opacity * 0.6f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &used);
    }
}

// Phosphor Bloom halo opacity of pyramid level `level` (2 = 1/4, 3 = 1/8, 4 = 1/16) at bloom
// wave `w` (0..1); the smaller copies are dimmer per pixel, so they get more opacity.
float bloom_level_opacity(std::size_t level, float w) noexcept {
    switch (level) {
    case 2:
        return 0.15f + 0.2f * w;
    case 3:
        return 0.3f + 0.35f * w;
    default:
        return 0.45f + 0.5f * w;
    }
}

constexpr float content_padding = 16.0f;
constexpr float base_cell_w = 8.0f;
constexpr float base_cell_h = 16.0f;

std::uint32_t rgba_to_rgb(const RgbaColor& c) noexcept {
    return (static_cast<std::uint32_t>(c.r) << 16) | (static_cast<std::uint32_t>(c.g) << 8) |
           static_cast<std::uint32_t>(c.b);
}

std::uint32_t blend_rgb(std::uint32_t a, std::uint32_t b, float t) noexcept {
    const float clamped = std::clamp(t, 0.0f, 1.0f);
    const float ar = static_cast<float>((a >> 16) & 0xFF);
    const float ag = static_cast<float>((a >> 8) & 0xFF);
    const float ab = static_cast<float>(a & 0xFF);
    const float br = static_cast<float>((b >> 16) & 0xFF);
    const float bg = static_cast<float>((b >> 8) & 0xFF);
    const float bb = static_cast<float>(b & 0xFF);

    const auto r = static_cast<std::uint32_t>(ar + (br - ar) * clamped);
    const auto g = static_cast<std::uint32_t>(ag + (bg - ag) * clamped);
    const auto bl = static_cast<std::uint32_t>(ab + (bb - ab) * clamped);
    return (r << 16) | (g << 8) | bl;
}

std::uint32_t compute_shadow_rgb(std::uint32_t fg, std::uint32_t bg) noexcept {
    const int bg_luma = static_cast<int>((bg >> 16) & 0xFF) + static_cast<int>((bg >> 8) & 0xFF) +
                        static_cast<int>(bg & 0xFF);
    if (bg_luma < 240) {
        return blend_rgb(fg, 0x000000, 0.55f);
    }
    return blend_rgb(fg, bg, 0.45f);
}

std::wstring u32_to_wstring(const std::u32string& str) {
    std::wstring out;
    out.reserve(str.size());
    for (char32_t cp : str) {
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            const char32_t v = cp - 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
        }
    }
    return out;
}

std::u32string wstring_to_u32(const std::wstring& str) {
    std::u32string out;
    out.reserve(str.size());
    for (wchar_t ch : str) {
        out.push_back(static_cast<char32_t>(ch));
    }
    return out;
}

const wchar_t* system_font_family_name(FontPreset preset) noexcept {
    switch (preset) {
    case FontPreset::cascadia_mono:
        return L"Cascadia Mono";
    case FontPreset::jetbrains_mono:
        return L"JetBrains Mono";
    case FontPreset::monaspace_neon:
        return L"Monaspace Neon";
    case FontPreset::ibm_plex_mono:
        return L"IBM Plex Mono";
    case FontPreset::anonymous_pro:
        return L"Anonymous Pro";
    case FontPreset::comic_mono:
        return L"Comic Mono";
    case FontPreset::fantasma:
        return L"Fantasque Sans Mono";
    case FontPreset::fira_code:
        return L"Fira Code";
    case FontPreset::meslo_lgs_nf:
        return L"MesloLGS NF";
    default:
        return L"Consolas";
    }
}

bool is_font_installed(IDWriteFactory* wf, const wchar_t* family) {
    if (wf == nullptr || family == nullptr) {
        return false;
    }
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(wf->GetSystemFontCollection(collection.put(), FALSE)) || !collection) {
        return false;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    collection->FindFamilyName(family, &index, &exists);
    return exists != FALSE;
}

} // namespace

ContentColors resolve_content_colors(const Settings& settings, const ThemeColors& theme) noexcept {
    std::uint32_t bg = theme.bg;
    std::uint32_t fg = theme.nfoText;

    if (settings.palette_name != "Default") {
        if (const Palette* pal = find_palette(settings.palette_name)) {
            bg = rgba_to_rgb(pal->background);
            fg = rgba_to_rgb(pal->foreground);
        }
    }
    if (settings.inverted) {
        std::swap(bg, fg);
    }
    return {bg, fg};
}

Document create_default_document() {
    Document doc;
    doc.lines = {U"╔════════════════════════════════════════════════════════════════════════════╗",
                 U"║                     pmNFO - The Definitive NFO Viewer                      ║",
                 U"╠════════════════════════════════════════════════════════════════════════════╣",
                 U"║  ███▓▒░  Classic CP437 & ASCII Art Viewer for Windows 10 / 11      ░▒▓███  ║",
                 U"║                                                                            ║",
                 U"║  • Hover the top edge below the titlebar or press ALT for the menu bar     ║",
                 U"║  • Point to the bottom edge to reveal the audio controls                   ║",
                 U"║  • Left-click and drag anywhere to pan with smooth inertia physics         ║",
                 U"║  • Right-click and drag (or Shift + Left-drag) to select text (+ Ctrl+C)   ║",
                 U"║  • Press F11 for Screensaver Mode or T to Minimize to System Tray          ║",
                 U"╚════════════════════════════════════════════════════════════════════════════╝"};
    return doc;
}

DocumentLoad load_document_file_checked(const wchar_t* path, Document& out) {
    if (path == nullptr || path[0] == L'\0') {
        return DocumentLoad::unreadable;
    }
    const FileReadResult read_res = read_file(path);
    if (!read_res.ok) {
        return DocumentLoad::unreadable;
    }
    if (classify_file(read_res.bytes.data(), read_res.bytes.size()) == FileKind::binary) {
        return DocumentLoad::binary;
    }
    DecodeResult dec = decode_document(read_res.bytes);
    if (!dec.ok) {
        return DocumentLoad::unreadable;
    }
    out = std::move(dec.document);
    return DocumentLoad::ok;
}

bool load_document_file(const wchar_t* path, Document& out) {
    return load_document_file_checked(path, out) == DocumentLoad::ok;
}

ShellDocumentView::~ShellDocumentView() {
    discard_resources();
}

void ShellDocumentView::set_document(Document doc) {
    doc_ = std::move(doc);
    ++doc_generation_;
    shade_opacity_ = 0.0f; // a new document starts at rest
    apply_view_settings();
    max_line_chars_ = 1;
    for (const auto& ln : doc_.lines) {
        if (ln.size() > max_line_chars_) {
            max_line_chars_ = ln.size();
        }
    }
    clear_selection();
    set_search_query(search_query_);
    for (std::size_t i = 0; i < fx_.sparkles.size(); ++i) {
        respawn_sparkle(fx_.sparkles[i]);
        fx_.sparkles[i].phase = static_cast<float>(i) * 0.14f;
    }
    if (settings_.fx_matrix_reveal) {
        trigger_matrix_reveal();
    } else {
        fx_.reveal_progress = 1.0f;
    }
}

void ShellDocumentView::set_settings(const Settings& new_settings) {
    user_settings_ = new_settings;
    apply_view_settings();
}

void ShellDocumentView::apply_view_settings() {
    const Settings new_settings = doc_.ansi ? ansi_view_settings(user_settings_) : user_settings_;
    if (settings_.font != new_settings.font ||
        settings_.zoom_percent != new_settings.zoom_percent) {
        discard_resources();
    }
    if (!settings_.fx_matrix_reveal && new_settings.fx_matrix_reveal) {
        trigger_matrix_reveal();
    }
    if (!settings_.fx_sparkle && new_settings.fx_sparkle) {
        for (std::size_t i = 0; i < fx_.sparkles.size(); ++i) {
            respawn_sparkle(fx_.sparkles[i]);
            fx_.sparkles[i].phase = static_cast<float>(i) * 0.13f;
        }
    }
    settings_ = new_settings;
}

void ShellDocumentView::trigger_matrix_reveal() noexcept {
    fx_.reveal_progress = 0.0f;
}

void ShellDocumentView::respawn_sparkle(SparkleWord& sw) noexcept {
    if (doc_.lines.empty()) {
        return;
    }
    for (int tries = 0; tries < 25; ++tries) {
        const std::size_t ln = static_cast<std::size_t>(std::rand()) % doc_.lines.size();
        const auto& line = doc_.lines[ln];
        if (line.size() < 3) {
            continue;
        }
        const std::size_t start_search = static_cast<std::size_t>(std::rand()) % line.size();
        std::size_t c = start_search;
        while (c < line.size() && line[c] == U' ') {
            ++c;
        }
        if (c >= line.size()) {
            continue;
        }
        std::size_t end_c = c;
        while (end_c < line.size() && line[end_c] != U' ' && (end_c - c) < 14) {
            ++end_c;
        }
        if (end_c > c + 1) {
            sw.line = ln;
            sw.col = c;
            sw.len = end_c - c;
            sw.phase = 0.0f;
            sw.speed = 0.45f + static_cast<float>(std::rand() % 100) / 240.0f;
            return;
        }
    }
    sw.phase = 0.0f;
    sw.len = 0;
}

bool ShellDocumentView::step_effects(float dt,
                                     bool audio_playing,
                                     float center_doc_x,
                                     float center_doc_y) noexcept {
    bool active = false;
    fx_.time_sec += dt;

    if (fx_.reveal_progress < 1.0f) {
        fx_.reveal_progress = std::min(1.0f, fx_.reveal_progress + dt * 0.42f);
        active = true;
    }

    if (settings_.fx_bloom || settings_.fx_copper_bars || any_animated_effect(settings_)) {
        active = true;
    }
    if (settings_.fx_playing_with_water && water_enabled_) {
        const auto water_start = std::chrono::steady_clock::now();
        water_.update(dt);
        water_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                               water_start)
                         .count();
        // One more frame after the surface settles redraws every glyph at its home position.
        const bool water_now = water_.active();
        active = active || water_now || water_was_active_;
        water_was_active_ = water_now;
    }

    // Concentric Water-Drop Audio-Reactive Ripple (anchored in document-space coordinates!)
    if (settings_.fx_audio_pulse) {
        fx_.ripple_cooldown = std::max(0.0f, fx_.ripple_cooldown - dt);
        const float energy =
            audio_playing ? fx_.audio_energy : (0.45f + 0.35f * std::sin(fx_.time_sec * 2.1f));
        if (energy > 0.30f && fx_.ripple_cooldown <= 0.0f) {
            for (auto& rp : fx_.ripples) {
                if (!rp.active) {
                    rp.active = true;
                    rp.doc_x = center_doc_x;
                    rp.doc_y = center_doc_y;
                    rp.radius = 0.0f;
                    rp.strength = std::clamp(energy, 0.35f, 1.0f);
                    fx_.ripple_cooldown = 0.72f;
                    break;
                }
            }
        }
        for (auto& rp : fx_.ripples) {
            if (rp.active) {
                rp.radius += dt * 220.0f;
                rp.strength *= std::exp(-1.10f * dt);
                if (rp.radius > 780.0f || rp.strength < 0.04f) {
                    rp.active = false;
                }
            }
        }
        active = true;
    } else {
        for (auto& rp : fx_.ripples) {
            rp.active = false;
        }
    }

    if (settings_.fx_sparkle && !doc_.lines.empty()) {
        for (auto& sw : fx_.sparkles) {
            sw.phase += dt * sw.speed;
            if (sw.phase >= 1.15f || sw.len == 0) {
                respawn_sparkle(sw);
            }
        }
        active = true;
    }

    if (settings_.fx_vhs_glitch && !doc_.lines.empty()) {
        fx_.glitch_timer += dt;
        if (!fx_.glitch_active && fx_.glitch_timer >= fx_.next_glitch_delay) {
            fx_.glitch_active = true;
            fx_.glitch_timer = 0.0f;
            for (auto& slice : fx_.glitch_slices) {
                slice.start_line = static_cast<std::size_t>(std::rand()) % doc_.lines.size();
                slice.line_count = 2 + static_cast<std::size_t>(std::rand() % 6);
                const float mag = 14.0f + static_cast<float>(std::rand() % 30);
                slice.offset_x = ((std::rand() % 2) == 0) ? mag : -mag;
            }
        } else if (fx_.glitch_active && fx_.glitch_timer >= 0.14f) {
            fx_.glitch_active = false;
            fx_.glitch_timer = 0.0f;
            fx_.next_glitch_delay = 1.6f + static_cast<float>(std::rand() % 280) / 100.0f;
        }
        active = true;
    } else {
        fx_.glitch_active = false;
    }

    return active;
}

void ShellDocumentView::discard_resources() noexcept {
    anim_fx_.discard();
    atlas_.discard();
    frame_atlas_ = nullptr;
    text_atlas_.discard();
    frame_text_atlas_ = nullptr;
    text_layer_.discard();
    frame_layer_ = false;
    glow_targets_ = {};
    crt_.discard();
    ansi_layer_.discard();
    text_format_.reset();
    text_font_.reset();
    fallback_factory_.reset();
    font_lacks_.clear();
    fallback_width_.clear();
    compat_target_.reset();
    compat_owner_ = nullptr;
}

float ShellDocumentView::cell_width() const noexcept {
    const float scale = static_cast<float>(settings_.zoom_percent) / 100.0f;
    return std::max(4.0f, std::round(base_cell_w * scale));
}

bool ShellDocumentView::uses_bitmap_font() const noexcept {
    return settings_.font == FontPreset::classic_pc || settings_.font == FontPreset::amiga;
}

float ShellDocumentView::text_advance() const noexcept {
    if (uses_bitmap_font() || !text_format_ || cached_font_ != settings_.font ||
        cached_zoom_ != settings_.zoom_percent) {
        return cell_width();
    }
    return measured_cell_w_;
}

float ShellDocumentView::line_height() const noexcept {
    const float scale = static_cast<float>(settings_.zoom_percent) / 100.0f;
    return std::max(8.0f, std::round(base_cell_h * scale));
}

float ShellDocumentView::content_height() const noexcept {
    return static_cast<float>(doc_.lines.size()) * line_height() + content_padding * 2.0f;
}

float ShellDocumentView::content_width() const noexcept {
    return static_cast<float>(max_line_chars_) * text_advance() + content_padding * 2.0f;
}

TextPosition ShellDocumentView::hit_test_position(
    float x, float y, float top_offset, float scroll_x, float scroll_y) const noexcept {
    if (doc_.lines.empty()) {
        return {0, 0};
    }
    const float rel_y = y - top_offset - content_padding + scroll_y;
    const float lh = line_height();
    const int raw_line = static_cast<int>(std::floor(rel_y / lh));
    const std::size_t line =
        static_cast<std::size_t>(std::clamp(raw_line, 0, static_cast<int>(doc_.lines.size()) - 1));

    const float rel_x = std::max(0.0f, x - content_padding + scroll_x);
    const float cw = text_advance();
    const std::size_t raw_col = static_cast<std::size_t>(std::floor(rel_x / cw));
    const std::size_t col = std::min(raw_col, doc_.lines[line].size());
    return {line, col};
}

void ShellDocumentView::set_selection(const SelectionRange& range) noexcept {
    selection_ = range;
}

bool ShellDocumentView::has_selection() const noexcept {
    return selection_.start != selection_.end;
}

void ShellDocumentView::clear_selection() noexcept {
    selection_ = {};
}

std::wstring ShellDocumentView::selected_wstring() const {
    if (!has_selection()) {
        return {};
    }
    return u32_to_wstring(selected_text(doc_, selection_));
}

void ShellDocumentView::set_search_query(const std::wstring& query) {
    search_query_ = query;
    search_matches_ = find_matches(doc_, wstring_to_u32(query));
    current_match_ = 0;
}

bool ShellDocumentView::next_search_match(float& out_target_scroll,
                                          float viewport_height) noexcept {
    if (search_matches_.empty()) {
        return false;
    }
    current_match_ = (current_match_ + 1) % search_matches_.size();
    const float y = static_cast<float>(search_matches_[current_match_].begin.line) * line_height();
    out_target_scroll = std::max(0.0f, y - viewport_height * 0.35f);
    return true;
}

bool ShellDocumentView::prev_search_match(float& out_target_scroll,
                                          float viewport_height) noexcept {
    if (search_matches_.empty()) {
        return false;
    }
    current_match_ = (current_match_ + search_matches_.size() - 1) % search_matches_.size();
    const float y = static_cast<float>(search_matches_[current_match_].begin.line) * line_height();
    out_target_scroll = std::max(0.0f, y - viewport_height * 0.35f);
    return true;
}

std::wstring ShellDocumentView::link_at(
    float x, float y, float top_offset, float scroll_x, float scroll_y) const {
    if (doc_.lines.empty()) {
        return {};
    }
    const TextPosition pos = hit_test_position(x, y, top_offset, scroll_x, scroll_y);
    if (pos.line >= doc_.lines.size()) {
        return {};
    }
    const auto links = find_links(doc_.lines[pos.line]);
    for (const auto& link : links) {
        if (pos.column >= link.start && pos.column < link.end) {
            return u32_to_wstring(link.url);
        }
    }
    return {};
}

// The advance actually drawn (8 'M's) and the first-line baseline of the current text format.
void ShellDocumentView::measure_text_metrics(IDWriteFactory* write_factory) {
    measured_cell_w_ = cell_width();
    ComPtr<IDWriteTextLayout> probe;
    if (SUCCEEDED(write_factory->CreateTextLayout(
            L"MMMMMMMM", 8, text_format_.get(), 4000.0f, 200.0f, probe.put())) &&
        probe.get()) {
        DWRITE_TEXT_METRICS tm = {};
        if (SUCCEEDED(probe->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
            measured_cell_w_ = tm.widthIncludingTrailingWhitespace / 8.0f;
        }
        DWRITE_LINE_METRICS lm = {};
        UINT32 lines = 0;
        if (SUCCEEDED(probe->GetLineMetrics(&lm, 1, &lines)) && lines >= 1) {
            text_baseline_ = lm.baseline;
        }
    }
}

bool ShellDocumentView::ensure_format(IDWriteFactory* write_factory) {
    if (text_format_ && cached_font_ == settings_.font && cached_zoom_ == settings_.zoom_percent) {
        return true;
    }
    discard_resources();
    if (write_factory == nullptr) {
        return false;
    }

    const wchar_t* family = system_font_family_name(settings_.font);
    const float fsize = 14.0f * (static_cast<float>(settings_.zoom_percent) / 100.0f);

    // Non-owning: the embedded collection is owned by font_loader.
    IDWriteFontCollection* collection = nullptr;
    if (settings_.font != FontPreset::modern) {
        collection = get_embedded_font_collection(write_factory);
        if (collection != nullptr) {
            UINT32 idx = 0;
            BOOL exists = FALSE;
            if (FAILED(collection->FindFamilyName(family, &idx, &exists)) || exists == FALSE) {
                collection = nullptr;
                if (!is_font_installed(write_factory, family)) {
                    family = L"Consolas";
                }
            }
        }
    }

    const HRESULT hr = write_factory->CreateTextFormat(family,
                                                       collection,
                                                       DWRITE_FONT_WEIGHT_NORMAL,
                                                       DWRITE_FONT_STYLE_NORMAL,
                                                       DWRITE_FONT_STRETCH_NORMAL,
                                                       fsize,
                                                       L"en-us",
                                                       text_format_.put());
    if (FAILED(hr) || !text_format_) {
        return false;
    }
    text_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    resolve_font(write_factory, collection, family);
    measure_text_metrics(write_factory);
    cached_font_ = settings_.font;
    cached_zoom_ = settings_.zoom_percent;
    return true;
}

void ShellDocumentView::resolve_font(IDWriteFactory* write_factory,
                                     IDWriteFontCollection* collection,
                                     const wchar_t* family) {
    write_factory->AddRef();
    fallback_factory_ = ComPtr<IDWriteFactory>(write_factory);
    ComPtr<IDWriteFontCollection> system;
    if (collection == nullptr) {
        if (FAILED(write_factory->GetSystemFontCollection(system.put(), FALSE)) || !system) {
            return;
        }
        collection = system.get();
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    ComPtr<IDWriteFontFamily> font_family;
    if (FAILED(collection->FindFamilyName(family, &index, &exists)) || exists == FALSE ||
        FAILED(collection->GetFontFamily(index, font_family.put())) || !font_family) {
        return;
    }
    font_family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL,
                                      text_font_.put());
}

// True when the selected font has no glyph for `cp` (DirectWrite would use a fallback font with
// another advance). Unknown coverage counts as present, so nothing changes without a font.
bool ShellDocumentView::font_lacks(char32_t cp) {
    if (!text_font_ || cp < 0x80) {
        return false;
    }
    const auto it = font_lacks_.find(cp);
    if (it != font_lacks_.end()) {
        return it->second;
    }
    BOOL has = TRUE;
    const bool lacks =
        SUCCEEDED(text_font_->HasCharacter(static_cast<UINT32>(cp), &has)) && has == FALSE;
    font_lacks_.emplace(cp, lacks);
    return lacks;
}

int ShellDocumentView::count_drifting_lines(IDWriteFactory* write_factory, std::wstring& report) {
    if (uses_bitmap_font() || !ensure_format(write_factory)) {
        report = L"bitmap font or no text format: nothing to check";
        return 0;
    }
    std::unordered_map<char32_t, bool> off_advance; // natural advance (with fallback) != cell
    const auto is_off = [&](char32_t cp) {
        const auto it = off_advance.find(cp);
        if (it != off_advance.end()) {
            return it->second;
        }
        const std::wstring text(1, static_cast<wchar_t>(cp));
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS tm{};
        const bool off =
            cp <= 0xFFFF &&
            SUCCEEDED(write_factory->CreateTextLayout(
                text.c_str(), 1, text_format_.get(), 10000.0f, 1000.0f, layout.put())) &&
            layout && SUCCEEDED(layout->GetMetrics(&tm)) &&
            std::fabs(tm.widthIncludingTrailingWhitespace - measured_cell_w_) > 0.02f;
        off_advance.emplace(cp, off);
        return off;
    };
    int whole = 0;
    int per_cell = 0;
    int drifting = 0;
    for (const std::u32string& line : doc_.lines) {
        if (line_lacks_glyph(line)) {
            ++per_cell;
        } else if (std::any_of(line.begin(), line.end(), is_off)) {
            ++drifting;
        } else {
            ++whole;
        }
    }
    report = std::to_wstring(doc_.lines.size()) + L" lines: " + std::to_wstring(whole) +
             L" drawn as one run, " + std::to_wstring(per_cell) + L" cell by cell, " +
             std::to_wstring(drifting) + L" drifting";
    return drifting;
}

bool ShellDocumentView::line_lacks_glyph(const std::u32string& line) {
    return std::any_of(line.begin(), line.end(), [this](char32_t cp) { return font_lacks(cp); });
}

void ShellDocumentView::draw_builtin_glyph(
    ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy, float row_h) {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    const float sx = dpi_x / 96.0f;
    const float sy = dpi_y / 96.0f;
    // Cell edges rounded to device pixels: neighbours share their edge exactly.
    const PixelCell cell{static_cast<int>(std::lround(gx * sx)),
                         static_cast<int>(std::lround(gy * sy)),
                         static_cast<int>(std::lround((gx + measured_cell_w_) * sx)),
                         static_cast<int>(std::lround((gy + row_h) * sy))};
    const BuiltinGlyphShape shape = builtin_glyph_shape(cp, cell);
    const auto dip = [sx, sy](int x0, int y0, int x1, int y1) {
        return D2D1::RectF(static_cast<float>(x0) / sx,
                           static_cast<float>(y0) / sy,
                           static_cast<float>(x1) / sx,
                           static_cast<float>(y1) / sy);
    };
    for (const PixelRect& r : shape.rects) {
        target->FillRectangle(dip(r.x0, r.y0, r.x1, r.y1), brush);
    }
    if (shape.shade > 0.0f) {
        const float opacity = brush->GetOpacity();
        brush->SetOpacity(opacity * shape.shade); // a flat shade, like Always Smooth for ANSI
        target->FillRectangle(dip(cell.x0, cell.y0, cell.x1, cell.y1), brush);
        brush->SetOpacity(opacity);
    }
    if (shape.diagonals != 0) {
        const D2D1_RECT_F c = dip(cell.x0, cell.y0, cell.x1, cell.y1);
        const float w = static_cast<float>(shape.line_px) / sx;
        if ((shape.diagonals & 1) != 0) {
            target->DrawLine(
                D2D1::Point2F(c.left, c.bottom), D2D1::Point2F(c.right, c.top), brush, w);
        }
        if ((shape.diagonals & 2) != 0) {
            target->DrawLine(
                D2D1::Point2F(c.left, c.top), D2D1::Point2F(c.right, c.bottom), brush, w);
        }
    }
}

void ShellDocumentView::draw_fallback_glyph(
    ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy, float row_h) {
    const std::wstring text =
        cp <= 0xFFFF ? std::wstring(1, static_cast<wchar_t>(cp))
                     : std::wstring{static_cast<wchar_t>(0xD800 + ((cp - 0x10000) >> 10)),
                                    static_cast<wchar_t>(0xDC00 + ((cp - 0x10000) & 0x3FF))};
    auto it = fallback_width_.find(cp);
    if (it == fallback_width_.end()) {
        float width = measured_cell_w_;
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS tm{};
        if (fallback_factory_ &&
            SUCCEEDED(fallback_factory_->CreateTextLayout(text.c_str(),
                                                          static_cast<UINT32>(text.size()),
                                                          text_format_.get(),
                                                          10000.0f,
                                                          1000.0f,
                                                          layout.put())) &&
            layout && SUCCEEDED(layout->GetMetrics(&tm)) &&
            tm.widthIncludingTrailingWhitespace > 0.0f) {
            width = tm.widthIncludingTrailingWhitespace;
        }
        it = fallback_width_.emplace(cp, width).first;
    }
    const float width = it->second;
    D2D1_MATRIX_3X2_F old{};
    target->GetTransform(&old);
    const bool narrow = width > measured_cell_w_ * 1.01f;
    if (narrow) { // squeeze the wider fallback glyph into its own cell
        target->SetTransform(
            D2D1::Matrix3x2F::Scale(measured_cell_w_ / width, 1.0f, D2D1::Point2F(gx, gy)) * old);
    }
    const D2D1_RECT_F rect =
        D2D1::RectF(gx, gy, gx + std::max(width, measured_cell_w_) * 2.0f, gy + row_h);
    target->DrawText(text.c_str(),
                     static_cast<UINT32>(text.size()),
                     text_format_.get(),
                     &rect,
                     brush,
                     D2D1_DRAW_TEXT_OPTIONS_NONE,
                     DWRITE_MEASURING_MODE_NATURAL);
    if (narrow) {
        target->SetTransform(old);
    }
}

void ShellDocumentView::render_system_line(ID2D1RenderTarget* target,
                                           ID2D1Brush* text_brush,
                                           const std::u32string& line,
                                           float x,
                                           float y,
                                           float max_right,
                                           float row_h) {
    if (line_lacks_glyph(line)) {
        // A character the font lacks would make DirectWrite lay the line out with a fallback
        // advance and shift every later column: draw each character in its own cell instead.
        for (std::size_t col = 0; col < line.size(); ++col) {
            if (line[col] != U' ') {
                draw_glyph(target,
                           text_brush,
                           line[col],
                           x + static_cast<float>(col) * measured_cell_w_,
                           y,
                           cell_width(),
                           row_h,
                           false);
            }
        }
        return;
    }
    if (frame_text_atlas_ != nullptr && frame_text_atlas_->line_usable(line)) {
        const float cell_w = cell_width();
        // Pixel-perfect neighbours are split where neither loses ink, so a pixel two overlapping
        // glyphs share is painted once, as by DrawText (no seams).
        const bool clip = settings_.pixel_perfect || text_clip_always_;
        for (std::size_t col = 0; col < line.size(); ++col) {
            if (line[col] == U' ') {
                continue;
            }
            const float gx = x + static_cast<float>(col) * measured_cell_w_;
            TextGlyphAtlas::CellClip edges;
            edges.prev = (clip && col > 0) ? line[col - 1] : U' ';
            edges.next = (clip && col + 1 < line.size()) ? line[col + 1] : U' ';
            edges.prev = edges.prev == U' ' ? 0 : edges.prev;
            edges.next = edges.next == U' ' ? 0 : edges.next;
            edges.prev_gx = gx - measured_cell_w_;
            edges.next_gx = gx + measured_cell_w_;
            if (!frame_text_atlas_->draw(target, text_brush, line[col], gx, y, edges)) {
                draw_glyph(target, text_brush, line[col], gx, y, cell_w, row_h, false);
            }
        }
        return;
    }
    rect_glyphs_ += static_cast<long>(
        std::count_if(line.begin(), line.end(), [](char32_t cp) { return cp != U' '; }));
    const std::wstring wline = u32_to_wstring(line);
    const D2D1_RECT_F rect = D2D1::RectF(x, y, max_right, y + row_h);
    target->DrawText(wline.c_str(),
                     static_cast<UINT32>(wline.size()),
                     text_format_.get(),
                     &rect,
                     text_brush,
                     D2D1_DRAW_TEXT_OPTIONS_NONE,
                     DWRITE_MEASURING_MODE_NATURAL);
}

// DirectWrite glyph atlas for this frame: only for system fonts, when the fast path is on and
// FillOpacityMask works.
void ShellDocumentView::prepare_text_atlas(ID2D1RenderTarget* target,
                                           IDWriteFactory* write_factory) {
    frame_text_atlas_ = nullptr;
    if (!fast_path_enabled_ || uses_bitmap_font() || !text_format_ || write_factory == nullptr ||
        !glyph_atlas_supported()) {
        return;
    }
    TextGlyphAtlas::Params params;
    params.factory = write_factory;
    params.format = text_format_.get();
    params.font_key = static_cast<int>(settings_.font) * 10000 + settings_.zoom_percent;
    params.advance = measured_cell_w_;
    params.row_h = static_cast<int>(line_height());
    params.mode = settings_.pixel_perfect ? D2D1_TEXT_ANTIALIAS_MODE_ALIASED
                                          : D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE;
    params.phases = text_atlas_phases_;
    if (text_atlas_.prepare(target, params)) {
        frame_text_atlas_ = &text_atlas_;
    }
}

void ShellDocumentView::render_bitmap_line(ID2D1RenderTarget* target,
                                           ID2D1Brush* text_brush,
                                           const std::u32string& line,
                                           float x,
                                           float y,
                                           float cell_w,
                                           float row_h) {
    const BitmapFontId font_id =
        (settings_.font == FontPreset::amiga) ? BitmapFontId::topaz : BitmapFontId::vga;
    const float px_w = cell_w / 8.0f;
    const float px_h = row_h / 16.0f;

    for (std::size_t col = 0; col < line.size(); ++col) {
        const char32_t cp = line[col];
        if (cp == U' ') {
            continue;
        }
        const GlyphReference glyph = find_bitmap_glyph(font_id, cp);
        if (glyph.bitmap == nullptr) {
            continue;
        }
        const float gx = x + static_cast<float>(col) * cell_w;
        if (frame_atlas_ != nullptr && frame_atlas_->draw(target, text_brush, cp, gx, y)) {
            continue;
        }
        rect_calls_ += fill_glyph_rects(target, text_brush, glyph.bitmap, gx, y, px_w, px_h);
        ++rect_glyphs_;
    }
}

void ShellDocumentView::render_sparkles_on_line(ID2D1RenderTarget* target,
                                                std::size_t line_index,
                                                const std::u32string& line,
                                                float x,
                                                float y,
                                                float cell_w,
                                                float row_h) {
    if (!settings_.fx_sparkle) {
        return;
    }
    for (const auto& sw : fx_.sparkles) {
        if (sw.line != line_index || sw.len == 0 || sw.phase > 1.0f) {
            continue;
        }
        const float head_col = static_cast<float>(sw.col) + sw.phase * static_cast<float>(sw.len);
        for (std::size_t c = sw.col; c < sw.col + sw.len && c < line.size(); ++c) {
            if (line[c] == U' ') {
                continue;
            }
            const float dist = std::fabs(static_cast<float>(c) - head_col);
            if (dist > 2.2f) {
                continue;
            }
            const float intensity = std::clamp(1.0f - dist / 2.2f, 0.0f, 1.0f);
            const float cx = x + (static_cast<float>(c) + 0.5f) * cell_w;
            const float cy = y + row_h * 0.35f;
            ComPtr<ID2D1SolidColorBrush> star;
            if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(0xFFFFFF, intensity * 0.95f),
                                                        star.put()))) {
                const float r = (2.5f + intensity * 4.5f);
                target->DrawLine(
                    D2D1::Point2F(cx - r, cy), D2D1::Point2F(cx + r, cy), star.get(), 1.3f);
                target->DrawLine(
                    D2D1::Point2F(cx, cy - r), D2D1::Point2F(cx, cy + r), star.get(), 1.3f);
                target->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.6f * intensity, 1.6f * intensity),
                    star.get());
            }
        }
    }
}

void ShellDocumentView::render_highlights(ID2D1RenderTarget* target,
                                          const ThemeColors& theme,
                                          std::size_t line_index,
                                          float x,
                                          float y,
                                          float cell_w,
                                          float row_h) {
    if (has_selection()) {
        const SelectionRange norm = normalize_selection(selection_);
        if (line_index >= norm.start.line && line_index <= norm.end.line) {
            const std::size_t line_len = doc_.lines[line_index].size();
            const std::size_t c0 = (line_index == norm.start.line) ? norm.start.column : 0;
            const std::size_t c1 = (line_index == norm.end.line) ? norm.end.column : line_len;
            if (c1 > c0) {
                ComPtr<ID2D1SolidColorBrush> sel_brush;
                if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(theme.accent, 0.35f),
                                                            sel_brush.put()))) {
                    target->FillRectangle(D2D1::RectF(x + static_cast<float>(c0) * cell_w,
                                                      y,
                                                      x + static_cast<float>(c1) * cell_w,
                                                      y + row_h),
                                          sel_brush.get());
                }
            }
        }
    }

    for (std::size_t m = 0; m < search_matches_.size(); ++m) {
        const auto& match = search_matches_[m];
        if (match.begin.line != line_index) {
            continue;
        }
        const bool active = (m == current_match_);
        ComPtr<ID2D1SolidColorBrush> m_brush;
        const std::uint32_t color = active ? 0xF5C211 : theme.accent;
        const float alpha = active ? 0.55f : 0.28f;
        if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(color, alpha), m_brush.put()))) {
            target->FillRectangle(D2D1::RectF(x + static_cast<float>(match.begin.column) * cell_w,
                                              y,
                                              x + static_cast<float>(match.end.column) * cell_w,
                                              y + row_h),
                                  m_brush.get());
        }
    }
}

void ShellDocumentView::render_copper_bars(ID2D1RenderTarget* target,
                                           float width,
                                           float top_offset,
                                           float bottom_limit) {
    if (!settings_.fx_copper_bars) {
        return;
    }
    constexpr float copper_peak_alpha = 0.22f;
    constexpr std::array<std::uint32_t, 3> bar_cores = {0xFF2A38, 0x15A6F0, 0xB84DFF};
    constexpr std::array<std::uint32_t, 3> bar_edges = {0x600810, 0x062C48, 0x380A58};
    const float mid = (top_offset + bottom_limit) * 0.5f;
    const float amp = (bottom_limit - top_offset) * 0.34f;

    for (std::size_t b = 0; b < bar_cores.size(); ++b) {
        const float cy = mid + std::sin(fx_.time_sec * 1.6f + static_cast<float>(b) * 2.09f) * amp;
        constexpr int slices = 14;
        constexpr float slice_h = 4.0f;
        for (int s = -slices; s <= slices; ++s) {
            const float norm = std::fabs(static_cast<float>(s)) / static_cast<float>(slices + 1);
            const float profile = std::cos(norm * 1.570796f);
            // Drawn over the text: a faint white highlight instead of a white core, and a low
            // peak opacity, so glyphs keep their contrast while solid blocks show the colour.
            const std::uint32_t col =
                (norm < 0.22f)
                    ? blend_rgb(blend_rgb(0xFFFFFF, bar_cores[b], 0.6f), bar_cores[b], norm / 0.22f)
                    : blend_rgb(bar_cores[b], bar_edges[b], (norm - 0.22f) / 0.78f);
            ComPtr<ID2D1SolidColorBrush> cb;
            if (SUCCEEDED(target->CreateSolidColorBrush(
                    to_d2d_color(col, profile * copper_peak_alpha), cb.put()))) {
                const float sy = cy + static_cast<float>(s) * slice_h;
                target->FillRectangle(D2D1::RectF(0.0f, sy, width, sy + slice_h), cb.get());
            }
        }
    }
}

void ShellDocumentView::render_post_effects(ID2D1RenderTarget* target,
                                            const ThemeColors& /*theme*/,
                                            float width,
                                            float top_offset,
                                            float bottom_limit) {
    if (settings_.fx_scanlines) {
        crt_.draw(target, D2D1::RectF(0.0f, top_offset, width, bottom_limit), export_w_ <= 0.0f);
    }

    if (fx_.glitch_active) {
        ComPtr<ID2D1SolidColorBrush> noise;
        if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(0xFFFFFF, 0.22f), noise.put()))) {
            const float h = bottom_limit - top_offset;
            for (int n = 0; n < 4; ++n) {
                const float ny =
                    top_offset + std::fmod(fx_.time_sec * 650.0f + static_cast<float>(n) * 137.0f,
                                           std::max(10.0f, h - 4.0f));
                target->FillRectangle(D2D1::RectF(0.0f, ny, width, ny + 1.5f), noise.get());
            }
        }
    }
}

void ShellDocumentView::render_ripple_line(ID2D1RenderTarget* target,
                                           ID2D1Brush* base_brush,
                                           ID2D1SolidColorBrush* hi_brush,
                                           ID2D1SolidColorBrush* lo_brush,
                                           const std::u32string& line,
                                           std::size_t line_index,
                                           float screen_x,
                                           float screen_y,
                                           float cell_w,
                                           float row_h,
                                           bool use_bitmap) {
    const float doc_y = content_padding + static_cast<float>(line_index) * row_h + row_h * 0.5f;
    const float adv_w = use_bitmap ? cell_w : measured_cell_w_;

    for (std::size_t col = 0; col < line.size(); ++col) {
        const char32_t cp = line[col];
        if (cp == U' ') {
            continue;
        }
        const float doc_x = content_padding + static_cast<float>(col) * adv_w + adv_w * 0.5f;
        float disp_x = 0.0f;
        float disp_y = 0.0f;
        float z_total = 0.0f;

        for (const auto& rp : fx_.ripples) {
            if (!rp.active) {
                continue;
            }
            const float dx = doc_x - rp.doc_x;
            const float dy = doc_y - rp.doc_y;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float diff = dist - rp.radius;
            if (std::fabs(diff) > 110.0f) {
                continue;
            }
            const float env = std::exp(-std::fabs(diff) * 0.022f);
            const float z = rp.strength * std::sin(diff * 0.085f) * env;
            const float inv_d = (dist > 1.0f) ? (1.0f / dist) : 0.0f;
            disp_x += dx * inv_d * z * 3.0f;
            disp_y += dy * inv_d * z * 2.2f - z * 3.6f;
            z_total += z;
        }

        ID2D1Brush* br = base_brush;
        if (z_total > 0.22f && hi_brush != nullptr) {
            br = hi_brush;
        } else if (z_total < -0.22f && lo_brush != nullptr) {
            br = lo_brush;
        }
        draw_glyph(target,
                   br,
                   cp,
                   screen_x + static_cast<float>(col) * adv_w + disp_x,
                   screen_y + disp_y,
                   cell_w,
                   row_h,
                   use_bitmap);
    }
}

void ShellDocumentView::draw_glyph(ID2D1RenderTarget* target,
                                   ID2D1Brush* brush,
                                   char32_t cp,
                                   float gx,
                                   float gy,
                                   float cell_w,
                                   float row_h,
                                   bool use_bitmap) {
    if (use_bitmap) {
        render_bitmap_line(target, brush, std::u32string(1, cp), gx, gy, cell_w, row_h);
        return;
    }
    if (font_lacks(cp)) {
        ++rect_glyphs_;
        if (has_builtin_glyph(cp)) {
            draw_builtin_glyph(target, brush, cp, gx, gy, row_h);
        } else {
            draw_fallback_glyph(target, brush, cp, gx, gy, row_h);
        }
        return;
    }
    if (frame_text_atlas_ != nullptr && frame_text_atlas_->draw(target, brush, cp, gx, gy)) {
        return;
    }
    ++rect_glyphs_;
    std::array<wchar_t, 2> wbuf = {};
    UINT32 wlen = 1;
    if (cp <= 0xFFFF) {
        wbuf[0] = static_cast<wchar_t>(cp);
    } else {
        const char32_t v = cp - 0x10000;
        wbuf[0] = static_cast<wchar_t>(0xD800 + (v >> 10));
        wbuf[1] = static_cast<wchar_t>(0xDC00 + (v & 0x3FF));
        wlen = 2;
    }
    const D2D1_RECT_F rect = D2D1::RectF(gx, gy, gx + cell_w * 2.0f, gy + row_h);
    target->DrawText(wbuf.data(),
                     wlen,
                     text_format_.get(),
                     &rect,
                     brush,
                     D2D1_DRAW_TEXT_OPTIONS_NONE,
                     DWRITE_MEASURING_MODE_NATURAL);
}

void ShellDocumentView::render_fx_glow_passes(ID2D1RenderTarget* target,
                                              ID2D1Brush* fill,
                                              ID2D1Brush* neon,
                                              const std::u32string& line,
                                              float x,
                                              float y,
                                              float cell_w,
                                              float row_h,
                                              bool use_bitmap,
                                              const DrawPassFn& draw_pass) {
    for (const FxGlowPass& gp : anim_fx_.glow()) {
        ID2D1Brush* brush = gp.neon ? neon : fill;
        if (brush == nullptr) {
            continue;
        }
        brush->SetOpacity(gp.opacity);
        if (displaced_glyphs()) {
            render_smooth_ripple_line(
                target, brush, line, x, y, cell_w, row_h, use_bitmap, gp.dx, gp.dy);
        } else {
            draw_pass(brush, line, gp.dx, gp.dy);
        }
        brush->SetOpacity(1.0f);
    }
    // Summer Flames: flickering glyph-shaped flames rising up to about one row above the text.
    if (ID2D1Brush* ghost = anim_fx_.flame_ghost_brush()) {
        for (std::size_t k = 0; k < flame_ghosts.size(); ++k) {
            ghost->SetOpacity(flame_ghosts[k].opacity);
            draw_pass(
                ghost, line, flame_flicker_px(k, anim_fx_.time()), -flame_ghosts[k].rise * row_h);
        }
        ghost->SetOpacity(1.0f);
    }
}

void ShellDocumentView::render_soft_glow(ID2D1RenderTarget* target,
                                         const D2D1_RECT_F& area,
                                         int level,
                                         float opacity,
                                         ID2D1Brush* brush,
                                         float dy,
                                         float spread,
                                         const DrawLinesFn& draw_lines) {
    if (brush == nullptr || opacity <= 0.0f || level < 0 || level > 1) {
        return;
    }
    const float scale = (level == 0) ? 0.25f : 0.125f;
    GlowTarget& gt = glow_targets_[static_cast<std::size_t>(level)];
    const D2D1_SIZE_F size = D2D1::SizeF(std::ceil((area.right - area.left) * scale) + 2.0f,
                                         std::ceil((area.bottom - area.top) * scale) + 2.0f);
    if (!ensure_glow_target(gt, target, size)) {
        return;
    }
    ID2D1BitmapRenderTarget* rt = gt.rt.get();
    D2D1_RECT_F used = D2D1::RectF(0.0f, 0.0f, size.width, size.height);
    D2D1_RECT_F clip = used;
    const bool bounded =
        glow_bounds_.has_value() && bounded_glow_rect(area, scale, spread, size, used, clip);
    rt->BeginDraw();
    if (bounded) {
        // Fast path: only the texels around the text (see bounded_glow_rect).
        rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    } else {
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        rt->PushAxisAlignedClip(used, D2D1_ANTIALIAS_MODE_ALIASED);
    }
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(-area.left, -area.top) *
                     D2D1::Matrix3x2F::Scale(scale, scale));
    draw_lines(rt, brush, dy);
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->PopAxisAlignedClip();
    const HRESULT hr = rt->EndDraw();
    ComPtr<ID2D1Bitmap> bmp;
    if (SUCCEEDED(hr) && SUCCEEDED(rt->GetBitmap(bmp.put())) && bmp) {
        const D2D1_RECT_F dst = D2D1::RectF(area.left + used.left / scale,
                                            area.top + used.top / scale,
                                            area.left + used.right / scale,
                                            area.top + used.bottom / scale);
        composite_glow(target, bmp.get(), dst, used, opacity, spread);
    }
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        gt = GlowTarget{};
    }
}

bool ShellDocumentView::bounded_glow_rect(const D2D1_RECT_F& area,
                                          float scale,
                                          float spread,
                                          D2D1_SIZE_F size,
                                          D2D1_RECT_F& used,
                                          D2D1_RECT_F& clip) const noexcept {
    // The glow layer is transparent outside the text, and blending a transparent texel leaves
    // the page unchanged, so only the texels covering the padded text bounds are drawn and
    // blended. The rectangle stays on the layer's texel grid (same sampling as the full layer);
    // the clip adds two more cleared texels so linear sampling at its edge reads transparency.
    const D2D1_RECT_F& b = *glow_bounds_;
    const float pad = 2.0f * spread;
    const float x0 = std::floor((b.left - pad - area.left) * scale) - 2.0f;
    const float y0 = std::floor((b.top - pad - area.top) * scale) - 2.0f;
    const float x1 = std::ceil((b.right + pad - area.left) * scale) + 2.0f;
    const float y1 = std::ceil((b.bottom + pad - area.top) * scale) + 2.0f;
    used = D2D1::RectF(std::clamp(x0, 0.0f, size.width),
                       std::clamp(y0, 0.0f, size.height),
                       std::clamp(x1, 0.0f, size.width),
                       std::clamp(y1, 0.0f, size.height));
    if (used.right <= used.left || used.bottom <= used.top) {
        return false;
    }
    clip = D2D1::RectF(std::max(0.0f, used.left - 2.0f),
                       std::max(0.0f, used.top - 2.0f),
                       std::min(size.width, used.right + 2.0f),
                       std::min(size.height, used.bottom + 2.0f));
    return true;
}

void ShellDocumentView::render_effect_glows(ID2D1RenderTarget* target,
                                            const D2D1_RECT_F& area,
                                            float row_h,
                                            const DrawLinesFn& draw_lines) {
    const std::optional<AnimatedEffect> effect = anim_fx_.effect();
    ID2D1Brush* fill = anim_fx_.fill_brush();
    if (!effect.has_value() || fill == nullptr || !soft_glow_enabled_) {
        return;
    }
    const FxSoftGlow glow = soft_glow(*effect);
    if (glow.quarter <= 0.0f && glow.eighth <= 0.0f) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> solid;
    ID2D1Brush* brush = fill;
    if (glow.neon || glow.black) {
        const D2D1_COLOR_F c =
            glow.black ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f) : anim_fx_.neon_color();
        if (FAILED(target->CreateSolidColorBrush(c, solid.put()))) {
            return;
        }
        brush = solid.get();
    }
    const float dy = glow.dy_rows * row_h;
    render_soft_glow(target, area, 0, glow.quarter, brush, dy, glow.spread, draw_lines);
    render_soft_glow(target, area, 1, glow.eighth, brush, dy, glow.spread * 2.0f, draw_lines);
}

bool ShellDocumentView::ensure_glow_target(GlowTarget& gt,
                                           ID2D1RenderTarget* owner,
                                           D2D1_SIZE_F size) {
    // The needed size changes by a few pixels with the scroll position inside the glow grid;
    // reuse a target that is large enough (callers clip to `size`) and allocate with slack, so
    // only a window resize creates a new one.
    constexpr float slack = 16.0f;
    if (gt.rt && gt.owner == owner && gt.size.width >= size.width &&
        gt.size.height >= size.height && gt.size.width <= size.width + 3.0f * slack &&
        gt.size.height <= size.height + 3.0f * slack) {
        return true;
    }
    const D2D1_SIZE_F alloc = D2D1::SizeF(std::ceil(size.width / slack) * slack + slack,
                                          std::ceil(size.height / slack) * slack + slack);
    gt = GlowTarget{};
    ++offscreen_creations_;
    if (FAILED(owner->CreateCompatibleRenderTarget(alloc, gt.rt.put())) || !gt.rt) {
        gt = GlowTarget{};
        return false;
    }
    gt.owner = owner;
    gt.size = alloc;
    return true;
}

bool ShellDocumentView::build_bloom_pyramid(ID2D1RenderTarget* target,
                                            const D2D1_RECT_F& area,
                                            ID2D1Brush* brush,
                                            const DrawLinesFn& draw_lines) {
    // The text at full size, then four halvings: drawing a bitmap at exactly half its size with
    // linear filtering averages each 2x2 block, so the small copies are smooth (no aliased
    // blobs from thin glyph strokes). The levels stay in `bloom_targets_`.
    const float w = std::ceil((area.right - area.left) / 16.0f) * 16.0f;
    const float h = std::ceil((area.bottom - area.top) / 16.0f) * 16.0f;
    ComPtr<ID2D1Bitmap> prev;
    for (std::size_t level = 0; level < bloom_targets_.size(); ++level) {
        const float scale = 1.0f / static_cast<float>(1U << level);
        GlowTarget& gt = bloom_targets_[level];
        if (!ensure_glow_target(gt, target, D2D1::SizeF(w * scale, h * scale))) {
            return false;
        }
        ID2D1BitmapRenderTarget* rt = gt.rt.get();
        const D2D1_RECT_F used = D2D1::RectF(0.0f, 0.0f, w * scale, h * scale);
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        rt->PushAxisAlignedClip(used, D2D1_ANTIALIAS_MODE_ALIASED);
        if (level == 0) {
            rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            rt->SetTransform(D2D1::Matrix3x2F::Translation(-area.left, -area.top));
            draw_lines(rt, brush, 0.0f);
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
        } else {
            const D2D1_RECT_F src = D2D1::RectF(0.0f, 0.0f, used.right * 2.0f, used.bottom * 2.0f);
            rt->DrawBitmap(prev.get(), used, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
        }
        rt->PopAxisAlignedClip();
        prev = nullptr;
        if (FAILED(rt->EndDraw()) || FAILED(rt->GetBitmap(prev.put())) || !prev) {
            return false;
        }
    }
    return true;
}

void ShellDocumentView::render_bloom_halo(ID2D1RenderTarget* target,
                                          const D2D1_RECT_F& area,
                                          std::uint32_t rgb,
                                          float wave,
                                          const DrawLinesFn& draw_lines) {
    // Phosphor Bloom: a faint, wide halo (the 1/4 and 1/8 copies scaled back up, about 4 and
    // 8 px of blur) in the text colour, pulsing with the bloom wave; no sharp offset copies.
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(to_d2d_color(rgb, 1.0f), brush.put())) || !brush) {
        return;
    }
    if (!build_bloom_pyramid(target, area, brush.get(), draw_lines)) {
        return;
    }
    const float w = std::ceil((area.right - area.left) / 16.0f) * 16.0f;
    const float h = std::ceil((area.bottom - area.top) / 16.0f) * 16.0f;
    const D2D1_RECT_F dst = D2D1::RectF(area.left, area.top, area.left + w, area.top + h);
    // 1/4, 1/8 and 1/16 copies: about 4, 8 and 16 px of blur, the widest the faintest overall.
    for (std::size_t level = 2; level < bloom_targets_.size(); ++level) {
        ComPtr<ID2D1Bitmap> bmp;
        if (FAILED(bloom_targets_[level].rt->GetBitmap(bmp.put())) || !bmp) {
            return;
        }
        const float scale = 1.0f / static_cast<float>(1U << level);
        const D2D1_RECT_F src = D2D1::RectF(0.0f, 0.0f, w * scale, h * scale);
        target->DrawBitmap(bmp.get(),
                           dst,
                           bloom_level_opacity(level, wave),
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                           &src);
    }
}

void ShellDocumentView::render_smooth_ripple_line(ID2D1RenderTarget* target,
                                                  ID2D1Brush* brush,
                                                  const std::u32string& line,
                                                  float x,
                                                  float y,
                                                  float cell_w,
                                                  float row_h,
                                                  bool use_bitmap,
                                                  float pass_dx,
                                                  float pass_dy) {
    const float adv_w = use_bitmap ? cell_w : measured_cell_w_;
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    for (std::size_t col = 0; col < line.size(); ++col) {
        if (line[col] == U' ') {
            continue;
        }
        const float gx = x + static_cast<float>(col) * adv_w;
        // Displacement at the glyph's own position: a pass copy follows its glyph.
        const D2D1_POINT_2F off = glyph_offset(gx + adv_w * 0.5f, y + row_h * 0.5f);
        const float gy = pass_glyph_y(y, y + off.y, pass_dy, dpi_y / 96.0f, use_bitmap);
        draw_glyph(target, brush, line[col], gx + off.x + pass_dx, gy, cell_w, row_h, use_bitmap);
    }
}

float ShellDocumentView::pass_glyph_y(
    float line_y, float glyph_y, float pass_dy, float sy, bool use_bitmap) const {
    if (pass_dy == 0.0f || use_bitmap) {
        return glyph_y + pass_dy; // bitmap glyphs are not snapped
    }
    // DirectWrite snaps the baseline: the glyph keeps its own snapped baseline and moves by the
    // whole pixels its line's baseline moves at this pass offset.
    const float line_b = (line_y + text_baseline_) * sy;
    const float moved = std::floor(line_b + pass_dy * sy + 0.5f) - std::floor(line_b + 0.5f);
    const float own = std::floor((glyph_y + text_baseline_) * sy + 0.5f);
    return (own + moved) / sy - text_baseline_;
}

std::optional<D2D1_RECT_F> ShellDocumentView::text_bounds(std::size_t first,
                                                          std::size_t last,
                                                          float base_x,
                                                          float base_y,
                                                          float advance_w,
                                                          float row_h) const noexcept {
    // Non-space glyph cells of lines [first, last), widened by one cell (DirectWrite overhang),
    // the largest glyph displacement (water up to 5 px; Ocean / ripple effects up to a row) and
    // the effect's vertical glow offset.
    std::size_t min_col = std::numeric_limits<std::size_t>::max();
    std::size_t max_col = 0;
    for (std::size_t li = first; li < last && li < doc_.lines.size(); ++li) {
        const std::u32string& text = doc_.lines[li];
        const std::size_t a = text.find_first_not_of(U' ');
        if (a == std::u32string::npos) {
            continue;
        }
        min_col = std::min(min_col, a);
        max_col = std::max(max_col, text.find_last_not_of(U' '));
    }
    if (min_col > max_col) {
        return std::nullopt;
    }
    const std::optional<AnimatedEffect> effect = anim_fx_.effect();
    const float glow_dy = effect.has_value() ? std::fabs(soft_glow(*effect).dy_rows) * row_h : 0.0f;
    const float move =
        (water_active() ? 5.0f : 0.0f) + (anim_fx_.displaces_glyphs() ? row_h : 0.0f) + glow_dy;
    const float cell = cell_width();
    return D2D1::RectF(base_x + static_cast<float>(min_col) * advance_w - cell - move,
                       base_y + static_cast<float>(first) * row_h - move,
                       base_x + static_cast<float>(max_col + 1) * advance_w + 2.0f * cell + move,
                       base_y + static_cast<float>(last) * row_h + move);
}

bool ShellDocumentView::water_active() const noexcept {
    return settings_.fx_playing_with_water && water_enabled_ && water_.active();
}

bool ShellDocumentView::displaced_glyphs() const noexcept {
    return anim_fx_.displaces_glyphs() || water_active();
}

D2D1_POINT_2F ShellDocumentView::glyph_offset(float cx, float cy) const noexcept {
    D2D1_POINT_2F off = D2D1::Point2F(0.0f, 0.0f);
    if (anim_fx_.displaces_glyphs()) {
        off = anim_fx_.ripple_offset_px(cx, cy);
    }
    if (water_active()) {
        float dx = 0.0f;
        float dy = 0.0f;
        water_.sample(cx, cy - scene_top_, dx, dy);
        off.x += dx;
        off.y += dy;
    }
    return off;
}

void ShellDocumentView::water_push(float x0, float y0, float x1, float y1) {
    if (settings_.fx_playing_with_water && water_enabled_) {
        water_.push(x0, y0, x1, y1);
    }
}

void ShellDocumentView::set_water_enabled(bool enabled) noexcept {
    water_enabled_ = enabled;
    if (!enabled) {
        water_.clear();
    }
}

void ShellDocumentView::render(ID2D1RenderTarget* target,
                               IDWriteFactory* write_factory,
                               const ThemeColors& theme,
                               float width,
                               float top_offset,
                               float bottom_limit,
                               float scroll_x,
                               float scroll_y,
                               bool center_horizontally) {
    if (target == nullptr || bottom_limit <= top_offset || width <= 1.0f) {
        return;
    }
    if (settings_.fx_playing_with_water) {
        water_.resize(width, bottom_limit - top_offset);
    }
    update_px_per_dip(target);

    const bool use_bitmap_font =
        (settings_.font == FontPreset::classic_pc || settings_.font == FontPreset::amiga);
    frame_atlas_ = nullptr;
    if (fast_path_enabled_ && use_bitmap_font && glyph_atlas_supported()) {
        const BitmapFontId font_id =
            (settings_.font == FontPreset::amiga) ? BitmapFontId::topaz : BitmapFontId::vga;
        if (atlas_.prepare(target,
                           font_id,
                           static_cast<int>(cell_width()),
                           static_cast<int>(line_height()),
                           atlas_effect_key())) {
            frame_atlas_ = &atlas_;
            atlas_.begin_frame();
        }
    }
    const bool needs_smooth_bitmap = (use_bitmap_font && !settings_.pixel_perfect);

    if (needs_smooth_bitmap) {
        const float vp_h = bottom_limit - top_offset;
        const D2D1_SIZE_F sz = D2D1::SizeF(width, vp_h);
        // The offscreen target is reused across frames; it is recreated only when the window
        // size or the owning render target changes (device loss drops it in discard_resources).
        if (!compat_target_ || compat_owner_ != target || compat_size_.width != sz.width ||
            compat_size_.height != sz.height) {
            compat_target_.reset();
            ++offscreen_creations_;
            if (FAILED(target->CreateCompatibleRenderTarget(sz, compat_target_.put()))) {
                compat_target_.reset();
            }
            compat_owner_ = target;
            compat_size_ = sz;
        }
        if (compat_target_) {
            ID2D1BitmapRenderTarget* compat = compat_target_.get();
            compat->BeginDraw();
            render_scene_direct(compat,
                                write_factory,
                                theme,
                                width,
                                0.0f,
                                vp_h,
                                scroll_x,
                                scroll_y,
                                center_horizontally);
            const HRESULT hr = compat->EndDraw();

            ComPtr<ID2D1Bitmap> bmp;
            if (SUCCEEDED(hr) && SUCCEEDED(compat->GetBitmap(bmp.put())) && bmp) {
                const D2D1_RECT_F dst = D2D1::RectF(0.0f, top_offset, width, bottom_limit);
                target->DrawBitmap(bmp.get(), dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
                compat_target_.reset();
            }
            return;
        }
    }

    render_scene_direct(target,
                        write_factory,
                        theme,
                        width,
                        top_offset,
                        bottom_limit,
                        scroll_x,
                        scroll_y,
                        center_horizontally);
}

void ShellDocumentView::update_px_per_dip(ID2D1RenderTarget* target) noexcept {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    px_per_dip_ = dpi_y > 0.0f ? dpi_y / 96.0f : 1.0f;
}

// Smoothing of the ANSI shade glyphs for this frame: none (Exact), full (Always Smooth), or
// with Smooth While Scrolling from how far the view moved since the previous frame (in screen
// pixels); 0 at rest and in exports (bands are not motion).
float ShellDocumentView::ansi_shade_opacity(float scroll_x, float scroll_y) noexcept {
    if (settings_.ansi_shade_mode != AnsiShadeMode::smooth_while_scrolling) {
        shade_opacity_ = settings_.ansi_shade_mode == AnsiShadeMode::always_smooth ? 1.0f : 0.0f;
        return shade_opacity_;
    }
    const bool exporting = export_w_ > 0.0f && export_h_ > 0.0f;
    float motion = 0.0f;
    if (!exporting && shade_motion_generation_ == doc_generation_) {
        motion =
            std::max(std::abs(scroll_x - last_scroll_x_), std::abs(scroll_y - last_scroll_y_)) *
            px_per_dip_;
    }
    shade_motion_generation_ = doc_generation_;
    last_scroll_x_ = scroll_x;
    last_scroll_y_ = scroll_y;
    shade_opacity_ = shade_smoothing(motion, shade_opacity_);
    return shade_opacity_;
}

namespace {

constexpr int shade_sample_cols = 4;
constexpr int shade_sample_rows = 4;
constexpr int shade_sample_offsets = 4; // tiles at different whole-DIP origins (pixel phases)

std::uint64_t mix_key(std::uint64_t key, std::uint64_t v) noexcept {
    return (key ^ v) * 1099511628211ULL;
}

// Histogram of the green channel inside each glyph's cell tiles of the shade sample (white on
// black, so the channel is the drawn foreground intensity).
bool count_shade_pixels(IWICBitmap* bmp,
                        float px_per_dip,
                        float cw,
                        float rh,
                        float tile_w,
                        float tile_h,
                        std::array<ShadeHistogram, 3>& out) {
    UINT w = 0;
    UINT h = 0;
    ComPtr<IWICBitmapLock> lock;
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    WICRect all{0, 0, 0, 0};
    if (FAILED(bmp->GetSize(&w, &h))) {
        return false;
    }
    all.Width = static_cast<INT>(w);
    all.Height = static_cast<INT>(h);
    if (FAILED(bmp->Lock(&all, WICBitmapLockRead, lock.put())) ||
        FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data))) {
        return false;
    }
    out = {};
    const auto to_px = [&](float dip, UINT limit) {
        return std::min(limit, static_cast<UINT>(std::max(0.0f, std::round(dip * px_per_dip))));
    };
    for (int g = 0; g < 3; ++g) {
        for (int k = 0; k < shade_sample_offsets; ++k) {
            const float x0 = static_cast<float>(g) * tile_w + static_cast<float>(k);
            const float y0 = static_cast<float>(k) * tile_h;
            for (UINT y = to_px(y0, h); y < to_px(y0 + rh * shade_sample_rows, h); ++y) {
                for (UINT x = to_px(x0, w); x < to_px(x0 + cw * shade_sample_cols, w); ++x) {
                    ++out[static_cast<std::size_t>(g)]
                         [data[static_cast<std::size_t>(y) * stride + x * 4U + 1U]];
                }
            }
        }
    }
    return true;
}

std::uint64_t float_bits(float f) noexcept {
    std::uint32_t b = 0;
    static_assert(sizeof(b) == sizeof(f), "32-bit float");
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

} // namespace

void ShellDocumentView::calibrate_shades(ID2D1RenderTarget* target) {
    std::uint64_t key = 1469598103934665603ULL;
    key = mix_key(key, float_bits(cell_width()));
    key = mix_key(key, float_bits(line_height()));
    key = mix_key(key, float_bits(px_per_dip_));
    key = mix_key(key, settings_.pixel_perfect ? 1U : 2U);
    if (key == shade_sample_key_) {
        return;
    }
    shade_sample_key_ = key;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.put());
    shade_histograms_valid_ = factory && render_shade_sample(factory.get(), shade_histograms_);
}

// Draws ░ ▒ ▓ white on black (tiles of 4 x 4 cells at 4 whole-DIP origins each, like document
// cells) into a WIC bitmap at the current scale and counts the pixel intensities per glyph.
bool ShellDocumentView::render_shade_sample(ID2D1Factory* factory,
                                            std::array<ShadeHistogram, 3>& out) {
    const float cw = cell_width();
    const float rh = line_height();
    const float tile_w = std::ceil(cw * shade_sample_cols) + 2.0f;
    const float tile_h = std::ceil(rh * shade_sample_rows) + 3.0f;
    const auto px_w = static_cast<UINT>(std::ceil(3.0f * tile_w * px_per_dip_));
    const auto px_h = static_cast<UINT>(std::ceil(shade_sample_offsets * tile_h * px_per_dip_));
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> white;
    const float dpi = 96.0f * px_per_dip_;
    if (!create_wic_factory(wic) ||
        !create_wic_target(wic.get(),
                           factory,
                           px_w,
                           px_h,
                           offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, dpi),
                           bmp,
                           rt) ||
        FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), white.put()))) {
        return false;
    }
    rt->SetAntialiasMode(settings_.pixel_perfect ? D2D1_ANTIALIAS_MODE_ALIASED
                                                 : D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    GlyphAtlas* const atlas = frame_atlas_;
    frame_atlas_ = nullptr; // the atlas reproduces the rectangle path; draw that here
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
    for (int g = 0; g < 3; ++g) {
        const std::u32string line(static_cast<std::size_t>(shade_sample_cols),
                                  static_cast<char32_t>(U'\u2591' + g));
        for (int k = 0; k < shade_sample_offsets; ++k) {
            for (int r = 0; r < shade_sample_rows; ++r) {
                render_bitmap_line(rt.get(),
                                   white.get(),
                                   line,
                                   static_cast<float>(g) * tile_w + static_cast<float>(k),
                                   static_cast<float>(k) * tile_h + static_cast<float>(r) * rh,
                                   cw,
                                   rh);
            }
        }
    }
    const bool drawn = SUCCEEDED(rt->EndDraw());
    frame_atlas_ = atlas;
    return drawn && count_shade_pixels(bmp.get(), px_per_dip_, cw, rh, tile_w, tile_h, out);
}

// ANSI art: draws the cell backgrounds of the visible rows (plus a margin) and returns the brush
// that fills the glyphs with their cell colours; nullptr for plain documents.
ID2D1Brush* ShellDocumentView::prepare_ansi_colors(ID2D1RenderTarget* target,
                                                   std::size_t first_vis,
                                                   std::size_t vis_count,
                                                   float base_x,
                                                   float base_y) {
    if (!doc_.ansi) {
        return nullptr;
    }
    const std::size_t first = first_vis > 3 ? first_vis - 3 : 0;
    const std::size_t last = std::min(doc_.lines.size(), first_vis + vis_count + 3);
    calibrate_shades(target);
    AnsiColorLayer::ShadeLook look;
    if (shade_histograms_valid_) {
        look.histograms = &shade_histograms_;
        look.key = shade_sample_key_;
    }
    if (last <= first ||
        !ansi_layer_.prepare(target, doc_, doc_generation_, first, last - first, look)) {
        return nullptr;
    }
    const float advance_w = uses_bitmap_font() ? cell_width() : text_advance();
    ansi_layer_.draw_background(target, base_x, base_y, advance_w, line_height());
    return ansi_layer_.foreground(base_x, base_y, advance_w, line_height());
}

void ShellDocumentView::render_scene_direct(ID2D1RenderTarget* target,
                                            IDWriteFactory* write_factory,
                                            const ThemeColors& theme,
                                            float width,
                                            float top_offset,
                                            float bottom_limit,
                                            float scroll_x,
                                            float scroll_y,
                                            bool center_horizontally) {

    ContentColors colors = resolve_content_colors(settings_, theme);
    if (doc_.ansi) {
        colors.bg = 0x000000; // ANSI art: its own colours, not the palette
        colors.fg = CellColor{}.fg;
    }
    scene_top_ = top_offset;
    fill_page_background(target, colors, width, top_offset, bottom_limit);

    const bool use_bitmap = uses_bitmap_font();
    if (!use_bitmap && !ensure_format(write_factory)) {
        return;
    }
    prepare_text_atlas(target, write_factory);
    FrameBrushes fb;
    if (!make_frame_brushes(target, colors, fb)) {
        return;
    }

    // Color-agnostic anti-flicker: GRAYSCALE text antialiasing avoids ClearType RGB subpixel
    // fringing on high-contrast neon palettes (such as Gato Roboto Goop) during scrolling!
    const D2D1_TEXT_ANTIALIAS_MODE prev_text_aa = target->GetTextAntialiasMode();
    const D2D1_ANTIALIAS_MODE prev_aa = target->GetAntialiasMode();
    if (settings_.pixel_perfect) {
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_ALIASED);
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    } else {
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    target->PushAxisAlignedClip(D2D1::RectF(0.0f, top_offset, width, bottom_limit),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const SceneFrame f = scene_frame(target,
                                     width,
                                     top_offset,
                                     bottom_limit,
                                     scroll_x,
                                     scroll_y,
                                     center_horizontally,
                                     use_bitmap);
    ID2D1Brush* ansi_fill = prepare_scene_effects(target, f);
    const LineGeometry geo{f.cell_w, f.row_h, f.advance_w, f.max_right, f.use_bitmap};
    const std::vector<LineDraw> layer_lines =
        build_scene_layer(target, f, fb.has_active_ripple, geo);
    render_scene_glows(target, f, layer_lines, fb);
    const PassBrushes brushes = make_pass_brushes(target, fb, ansi_fill);

    if (frame_layer_) {
        std::vector<LineDraw> visible;
        for (const LineDraw& ld : layer_lines) {
            if (line_visible(ld, f.first_vis, f.row_h, top_offset, bottom_limit)) {
                visible.push_back(ld);
            }
        }
        render_lines_layered(target, theme, visible, brushes, geo);
    }
    for (std::size_t i = f.first_vis; !frame_layer_ && i < doc_.lines.size(); ++i) {
        const float y = f.base_y + static_cast<float>(i) * f.row_h;
        if (y + f.row_h < top_offset) {
            continue;
        }
        if (y > bottom_limit) {
            break;
        }
        render_line_direct(target, theme, f, fb, brushes, i, y);
    }

    if (doc_.ansi) {
        ansi_layer_.draw_shade_smoothing(target,
                                         f.base_x,
                                         f.base_y,
                                         f.advance_w,
                                         f.row_h,
                                         ansi_shade_opacity(scroll_x, scroll_y));
    }
    // Over the text (solid ANSI blocks would hide them), under the scanlines like on a tube.
    render_copper_bars(target, width, f.window_top, f.window_bottom);
    render_post_effects(target, theme, width, top_offset, bottom_limit);
    anim_fx_.draw_bad_dreams_overlay(target);

    target->PopAxisAlignedClip();
    target->SetTextAntialiasMode(prev_text_aa);
    target->SetAntialiasMode(prev_aa);
}

// Page background: the palette colour, or the colouring effect's own background.
void ShellDocumentView::fill_page_background(ID2D1RenderTarget* target,
                                             const ContentColors& colors,
                                             float width,
                                             float top_offset,
                                             float bottom_limit) {
    D2D1_COLOR_F page_bg = to_d2d_color(colors.bg, 1.0f);
    if (effect_background_) {
        if (const std::optional<FxBackground> fxbg = effect_page_background(settings_)) {
            page_bg = D2D1::ColorF(fxbg->color.r, fxbg->color.g, fxbg->color.b, 1.0f);
        }
    }
    ComPtr<ID2D1SolidColorBrush> bg_brush;
    if (SUCCEEDED(target->CreateSolidColorBrush(page_bg, bg_brush.put()))) {
        target->FillRectangle(D2D1::RectF(0.0f, top_offset, width, bottom_limit), bg_brush.get());
    }
}

// Text and effect brushes of a frame. Refined Phosphor Bloom: gentler peak (+22% white)
// and deeper calm dip (0.42..1.0). False when the text brush cannot be created.
bool ShellDocumentView::make_frame_brushes(ID2D1RenderTarget* target,
                                           const ContentColors& colors,
                                           FrameBrushes& fb) {
    float bloom_wave = 0.0f;
    float fg_alpha = 1.0f;
    std::uint32_t main_fg_rgb = colors.fg;
    if (settings_.fx_bloom) {
        bloom_wave = 0.5f + 0.5f * std::sin(fx_.time_sec * 1.15f);
        fg_alpha = 0.42f + 0.58f * bloom_wave;
        main_fg_rgb = blend_rgb(colors.fg, 0xFFFFFF, bloom_wave * 0.22f);
    }

    ComPtr<ID2D1SolidColorBrush> text_brush;
    if (FAILED(
            target->CreateSolidColorBrush(to_d2d_color(main_fg_rgb, fg_alpha), text_brush.put())) ||
        !text_brush) {
        return false;
    }

    bool has_active_ripple = false;
    ComPtr<ID2D1SolidColorBrush> ripple_hi_brush;
    ComPtr<ID2D1SolidColorBrush> ripple_lo_brush;
    if (settings_.fx_audio_pulse) {
        for (const auto& rp : fx_.ripples) {
            if (rp.active) {
                has_active_ripple = true;
                break;
            }
        }
        if (has_active_ripple) {
            target->CreateSolidColorBrush(
                to_d2d_color(blend_rgb(main_fg_rgb, 0xFFFFFF, 0.34f), fg_alpha),
                ripple_hi_brush.put());
            target->CreateSolidColorBrush(
                to_d2d_color(blend_rgb(main_fg_rgb, colors.bg, 0.32f), fg_alpha),
                ripple_lo_brush.put());
        }
    }

    ComPtr<ID2D1SolidColorBrush> shadow_brush;
    if (settings_.fx_drop_shadow) {
        const std::uint32_t sh_rgb = compute_shadow_rgb(colors.fg, colors.bg);
        target->CreateSolidColorBrush(to_d2d_color(sh_rgb, 0.85f), shadow_brush.put());
    }

    ComPtr<ID2D1SolidColorBrush> matrix_brush;
    if (fx_.reveal_progress < 1.0f) {
        const std::uint32_t reveal_head_rgb = blend_rgb(colors.fg, 0xFFFFFF, 0.72f);
        target->CreateSolidColorBrush(to_d2d_color(reveal_head_rgb, 1.0f), matrix_brush.put());
    }

    ComPtr<ID2D1SolidColorBrush> glitch_red;
    ComPtr<ID2D1SolidColorBrush> glitch_cyan;
    if (fx_.glitch_active) {
        target->CreateSolidColorBrush(to_d2d_color(0xFF2050, 0.70f), glitch_red.put());
        target->CreateSolidColorBrush(to_d2d_color(0x00FFFF, 0.70f), glitch_cyan.put());
    }
    fb.bloom_wave = bloom_wave;
    fb.fg_alpha = fg_alpha;
    fb.main_fg_rgb = main_fg_rgb;
    fb.has_active_ripple = has_active_ripple;
    fb.text_brush = std::move(text_brush);
    fb.ripple_hi_brush = std::move(ripple_hi_brush);
    fb.ripple_lo_brush = std::move(ripple_lo_brush);
    fb.shadow_brush = std::move(shadow_brush);
    fb.matrix_brush = std::move(matrix_brush);
    fb.glitch_red = std::move(glitch_red);
    fb.glitch_cyan = std::move(glitch_cyan);
    return true;
}

// Line and scroll geometry of a frame: visible rows, text origin and the window of
// window-anchored effects (the viewport, or the whole image when exporting).
ShellDocumentView::SceneFrame ShellDocumentView::scene_frame(ID2D1RenderTarget* target,
                                                             float width,
                                                             float top_offset,
                                                             float bottom_limit,
                                                             float scroll_x,
                                                             float scroll_y,
                                                             bool center_horizontally,
                                                             bool use_bitmap) const {
    const float row_h = line_height();
    const float cell_w = cell_width();
    const float advance_w = use_bitmap ? cell_w : text_advance();
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    // CRT Scanlines: scroll in whole scanline periods so the text never shimmers on the raster.
    const float snapped_scroll_y =
        settings_.fx_scanlines ? crt_snap_scroll(scroll_y, dpi_y / 96.0f) : std::round(scroll_y);
    const float snapped_scroll_x = std::round(scroll_x);
    // Window of window-anchored effects: the viewport, or the whole image when exporting.
    const bool exporting = export_w_ > 0.0f && export_h_ > 0.0f;
    const float window_top = exporting ? top_offset - snapped_scroll_y : top_offset;
    const float window_bottom = exporting ? window_top + export_h_ : bottom_limit;

    const float first_visible_f = std::max(0.0f, (snapped_scroll_y - content_padding) / row_h);
    const std::size_t first_vis = static_cast<std::size_t>(first_visible_f);
    const std::size_t vis_count =
        static_cast<std::size_t>(std::ceil((bottom_limit - top_offset) / row_h)) + 4;
    const float reveal_span = static_cast<float>(vis_count) + 14.0f;
    const float base_y = top_offset + content_padding - snapped_scroll_y;

    float base_x = content_padding - snapped_scroll_x;
    if (center_horizontally) {
        const float doc_w = static_cast<float>(max_line_chars_) * advance_w;
        base_x = std::floor(std::max(content_padding, (width - doc_w) * 0.5f));
    }
    const float max_right = std::max(width + 4000.0f, base_x + content_width() + 500.0f);
    SceneFrame f;
    f.width = width;
    f.top_offset = top_offset;
    f.bottom_limit = bottom_limit;
    f.row_h = row_h;
    f.cell_w = cell_w;
    f.advance_w = advance_w;
    f.dpi_y = dpi_y;
    f.first_vis = first_vis;
    f.vis_count = vis_count;
    f.reveal_span = reveal_span;
    f.base_x = base_x;
    f.base_y = base_y;
    f.max_right = max_right;
    f.use_bitmap = use_bitmap;
    f.window_top = window_top;
    f.window_bottom = window_bottom;
    f.exporting = exporting;
    return f;
}

// Prepares the animated effects of the frame, draws their background and returns the
// ANSI colour fill (null for plain text).
ID2D1Brush* ShellDocumentView::prepare_scene_effects(ID2D1RenderTarget* target,
                                                     const SceneFrame& f) {
    const auto& width = f.width;
    const auto& top_offset = f.top_offset;
    const auto& bottom_limit = f.bottom_limit;
    const auto& row_h = f.row_h;
    const auto& advance_w = f.advance_w;
    const auto& first_vis = f.first_vis;
    const auto& vis_count = f.vis_count;
    const auto& base_x = f.base_x;
    const auto& base_y = f.base_y;
    const auto& window_top = f.window_top;
    const auto& window_bottom = f.window_bottom;
    const auto& exporting = f.exporting;
    FxTextGrid fx_grid;
    fx_grid.base_x = base_x;
    fx_grid.base_y = base_y;
    fx_grid.advance_w = advance_w;
    fx_grid.row_h = row_h;
    fx_grid.viewport_x = 0.0f;
    fx_grid.viewport_y = top_offset;
    fx_grid.viewport_w = width;
    fx_grid.viewport_h = bottom_limit - top_offset;
    fx_grid.window_x = 0.0f;
    fx_grid.window_y = window_top;
    fx_grid.window_w = exporting ? export_w_ : width;
    fx_grid.window_h = window_bottom - window_top;
    const auto prepare_start = std::chrono::steady_clock::now();
    anim_fx_.prepare(target, settings_, doc_, fx_grid, fx_.time_sec);
    prepare_ms_ +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepare_start)
            .count();
    anim_fx_.draw_background(target);
    ID2D1Brush* ansi_fill = prepare_ansi_colors(target, first_vis, vis_count, base_x, base_y);
    return ansi_fill;
}

// Lines around the viewport for the glow layers, and the frame's text layer when the
// fast path can use one (frame_layer_).
std::vector<ShellDocumentView::LineDraw>
ShellDocumentView::build_scene_layer(ID2D1RenderTarget* target,
                                     const SceneFrame& f,
                                     bool has_active_ripple,
                                     const LineGeometry& geo) {
    const auto& width = f.width;
    const auto& top_offset = f.top_offset;
    const auto& bottom_limit = f.bottom_limit;
    const auto& row_h = f.row_h;
    const auto& first_vis = f.first_vis;
    const auto& vis_count = f.vis_count;
    const auto& reveal_span = f.reveal_span;
    const auto& base_x = f.base_x;
    const auto& base_y = f.base_y;
    // The frame's text layer: every line the glow layers and passes draw, drawn once.
    std::vector<LineDraw> layer_lines;
    frame_layer_ = false;
    if (text_layer_enabled_ && fast_path_enabled_ && !has_active_ripple &&
        glyph_atlas_supported() && text_layer_useful()) {
        const std::size_t first = first_vis > 3 ? first_vis - 3 : 0;
        const std::size_t last = std::min(doc_.lines.size(), first_vis + vis_count + 3);
        for (std::size_t li = first; li < last; ++li) {
            layer_lines.push_back(
                make_line_draw(li, base_x, base_y, row_h, first_vis, reveal_span));
        }
        const float margin_y = 3.0f * row_h + 16.0f;
        const D2D1_RECT_F layer_area =
            D2D1::RectF(-64.0f, top_offset - margin_y, width + 64.0f, bottom_limit + margin_y);
        // Only the lines the passes draw (as the per-line path does); the glow layers add the
        // margin lines glyph by glyph.
        std::vector<LineDraw> visible_lines;
        for (const LineDraw& ld : layer_lines) {
            if (line_visible(ld, first_vis, row_h, top_offset, bottom_limit)) {
                visible_lines.push_back(ld);
            }
        }
        frame_layer_ = build_text_layer(target, visible_lines, layer_area, geo);
    }
    return layer_lines;
}

// Glow layers of the colouring effects and the Phosphor Bloom halo, both drawn from the
// text layer where it holds the line.
void ShellDocumentView::render_scene_glows(ID2D1RenderTarget* target,
                                           const SceneFrame& f,
                                           const std::vector<LineDraw>& layer_lines,
                                           const FrameBrushes& fb) {
    const auto& width = f.width;
    const auto& top_offset = f.top_offset;
    const auto& bottom_limit = f.bottom_limit;
    const auto& row_h = f.row_h;
    const auto& cell_w = f.cell_w;
    const auto& advance_w = f.advance_w;
    const auto& dpi_y = f.dpi_y;
    const auto& first_vis = f.first_vis;
    const auto& vis_count = f.vis_count;
    const auto& base_x = f.base_x;
    const auto& base_y = f.base_y;
    const auto& max_right = f.max_right;
    const auto& use_bitmap = f.use_bitmap;
    const auto& bloom_wave = fb.bloom_wave;
    const auto& main_fg_rgb = fb.main_fg_rgb;
    const std::size_t glow_first = first_vis > 3 ? first_vis - 3 : 0;
    const std::size_t glow_last = std::min(doc_.lines.size(), first_vis + vis_count + 3);
    const bool ripple = displaced_glyphs();
    const DrawLinesFn draw_lines = [&](ID2D1RenderTarget* rt, ID2D1Brush* br, float dy) {
        int ox = 0;
        int oy = 0;
        const bool from_layer =
            frame_layer_ && layer_offset(0.0f, dy * dpi_y / 96.0f, true, ox, oy);
        if (from_layer) {
            text_layer_.fill(rt, br, 0, oy);
        }
        for (std::size_t li = glow_first; li < glow_last; ++li) {
            if (from_layer &&
                line_visible(
                    layer_lines[li - glow_first], first_vis, row_h, top_offset, bottom_limit)) {
                continue; // in the layer
            }
            const float ly = base_y + static_cast<float>(li) * row_h + dy;
            const std::u32string& text = doc_.lines[li];
            if (ripple) {
                render_smooth_ripple_line(rt, br, text, base_x, ly, cell_w, row_h, use_bitmap);
            } else if (use_bitmap) {
                render_bitmap_line(rt, br, text, base_x, ly, cell_w, row_h);
            } else {
                render_system_line(rt, br, text, base_x, ly, max_right, row_h);
            }
        }
    };
    // The downsampled glow grid (8 px for the 1/8 copy) is aligned to the document origin so
    // the glow resamples identically after scrolling.
    const float gx0 = base_x + std::floor((0.0f - base_x) / 8.0f) * 8.0f;
    const float gy0 = base_y + std::floor((top_offset - base_y) / 8.0f) * 8.0f;
    const D2D1_RECT_F glow_area = D2D1::RectF(gx0, gy0, width, bottom_limit);
    glow_bounds_.reset();
    if (fast_path_enabled_) {
        glow_bounds_ = text_bounds(glow_first, glow_last, base_x, base_y, advance_w, row_h);
    }
    render_effect_glows(target, glow_area, row_h, draw_lines);
    glow_bounds_.reset();
    if (settings_.fx_bloom && fx_.reveal_progress >= 1.0f) {
        // Its smallest copy averages 16x16 blocks, so it needs a 16 px document grid.
        const D2D1_RECT_F bloom_area =
            D2D1::RectF(base_x + std::floor((0.0f - base_x) / 16.0f) * 16.0f,
                        base_y + std::floor((top_offset - base_y) / 16.0f) * 16.0f,
                        width,
                        bottom_limit);
        render_bloom_halo(target, bloom_area, main_fg_rgb, bloom_wave, draw_lines);
    }
}

// Brushes of the text passes: the main fill (ANSI colours, effect fill or text colour),
// the Bad Dreams split, the neon glow and the effect brushes of the frame.
ShellDocumentView::PassBrushes ShellDocumentView::make_pass_brushes(ID2D1RenderTarget* target,
                                                                    FrameBrushes& fb,
                                                                    ID2D1Brush* ansi_fill) {
    ComPtr<ID2D1SolidColorBrush>& split_red = fb.split_red;
    ComPtr<ID2D1SolidColorBrush>& split_blue = fb.split_blue;
    ComPtr<ID2D1SolidColorBrush>& neon_brush = fb.neon_brush;
    const auto& text_brush = fb.text_brush;
    const auto& shadow_brush = fb.shadow_brush;
    const auto& glitch_red = fb.glitch_red;
    const auto& glitch_cyan = fb.glitch_cyan;
    const auto& matrix_brush = fb.matrix_brush;
    ID2D1Brush* fx_fill = anim_fx_.fill_brush();
    ID2D1Brush* main_brush =
        (ansi_fill != nullptr) ? ansi_fill : ((fx_fill != nullptr) ? fx_fill : text_brush.get());
    if (anim_fx_.bad_dreams()) {
        target->CreateSolidColorBrush(to_d2d_color(0xFF2040, 0.35f), split_red.put());
        target->CreateSolidColorBrush(to_d2d_color(0x2080FF, 0.35f), split_blue.put());
    }
    if (std::any_of(anim_fx_.glow().begin(), anim_fx_.glow().end(), [](const FxGlowPass& gp) {
            return gp.neon;
        })) {
        target->CreateSolidColorBrush(anim_fx_.neon_color(), neon_brush.put());
    }

    PassBrushes brushes;
    brushes.shadow = shadow_brush.get();
    brushes.split_red = split_red.get();
    brushes.split_blue = split_blue.get();
    brushes.main = main_brush;
    brushes.fx_fill = fx_fill;
    brushes.neon = neon_brush.get();
    brushes.glitch_red = glitch_red.get();
    brushes.glitch_cyan = glitch_cyan.get();
    brushes.matrix = matrix_brush.get();
    return brushes;
}

// Whether line `i` lies within reach of an active audio ripple (Audio-Reactive Ripple).
bool ShellDocumentView::line_in_ripple(std::size_t i, float row_h) const {
    const float line_doc_y = content_padding + static_cast<float>(i) * row_h + row_h * 0.5f;
    for (const auto& rp : fx_.ripples) {
        if (rp.active && std::fabs(line_doc_y - rp.doc_y) <= rp.radius + 115.0f) {
            return true;
        }
    }
    return false;
}

// Line `i` at `y` on the per-line path: highlights, shadow, Bad Dreams split, effect glow
// passes, glitch copies, ripple or plain text, Matrix reveal heads and sparkles.
void ShellDocumentView::render_line_direct(ID2D1RenderTarget* target,
                                           const ThemeColors& theme,
                                           const SceneFrame& f,
                                           const FrameBrushes& fb,
                                           const PassBrushes& brushes,
                                           std::size_t i,
                                           float y) {
    const auto& row_h = f.row_h;
    const auto& cell_w = f.cell_w;
    const auto& advance_w = f.advance_w;
    const auto& first_vis = f.first_vis;
    const auto& reveal_span = f.reveal_span;
    const auto& base_x = f.base_x;
    const auto& base_y = f.base_y;
    const auto& max_right = f.max_right;
    const auto& use_bitmap = f.use_bitmap;
    const auto& has_active_ripple = fb.has_active_ripple;
    const auto& ripple_hi_brush = fb.ripple_hi_brush;
    const auto& ripple_lo_brush = fb.ripple_lo_brush;
    const auto& shadow_brush = fb.shadow_brush;
    const auto& matrix_brush = fb.matrix_brush;
    const auto& glitch_red = fb.glitch_red;
    const auto& glitch_cyan = fb.glitch_cyan;
    const auto& split_red = fb.split_red;
    const auto& split_blue = fb.split_blue;
    const auto& neon_brush = fb.neon_brush;
    ID2D1Brush* main_brush = brushes.main;
    ID2D1Brush* fx_fill = brushes.fx_fill;
    const LineDraw ld = make_line_draw(i, base_x, base_y, row_h, first_vis, reveal_span);
    const float line_x = ld.x;
    const bool line_glitched = ld.glitched;
    render_highlights(target, theme, i, line_x, y, advance_w, row_h);
    const std::u32string& display_line = ld.display;
    const std::u32string& head_line = ld.head;
    const bool has_head_chars = ld.has_head;

    if (!display_line.empty() || has_head_chars) {
        auto draw_pass = [&](ID2D1Brush* br, const std::u32string& txt, float dx, float dy) {
            if (use_bitmap) {
                render_bitmap_line(target, br, txt, line_x + dx, y + dy, cell_w, row_h);
            } else {
                render_system_line(target, br, txt, line_x + dx, y + dy, max_right, row_h);
            }
        };

        if (shadow_brush) {
            draw_pass(shadow_brush.get(), display_line, 2.0f, 2.0f);
            draw_pass(shadow_brush.get(), display_line, 3.0f, 3.0f);
        }
        if (split_red && split_blue && anim_fx_.glitch_burst()) {
            // Burst only: fast red/blue split plus two soft blurred copies.
            const float split = anim_fx_.glitch_split_px();
            draw_pass(split_red.get(), display_line, split, 0.0f);
            draw_pass(split_blue.get(), display_line, -split, 0.0f);
            main_brush->SetOpacity(0.25f);
            draw_pass(main_brush, display_line, 1.5f, 0.0f);
            draw_pass(main_brush, display_line, -1.5f, 0.0f);
            main_brush->SetOpacity(1.0f);
        }
        if (fx_fill != nullptr) {
            render_fx_glow_passes(target,
                                  fx_fill,
                                  neon_brush.get(),
                                  display_line,
                                  line_x,
                                  y,
                                  cell_w,
                                  row_h,
                                  use_bitmap,
                                  draw_pass);
        }
        if (line_glitched && glitch_red && glitch_cyan) {
            draw_pass(glitch_red.get(), display_line, -4.0f, 0.0f);
            draw_pass(glitch_cyan.get(), display_line, 4.0f, 0.0f);
        }
        if (has_active_ripple && line_in_ripple(i, row_h)) {
            render_ripple_line(target,
                               main_brush,
                               fx_fill != nullptr ? nullptr : ripple_hi_brush.get(),
                               fx_fill != nullptr ? nullptr : ripple_lo_brush.get(),
                               display_line,
                               i,
                               line_x,
                               y,
                               cell_w,
                               row_h,
                               use_bitmap);
        } else if (displaced_glyphs()) {
            render_smooth_ripple_line(
                target, main_brush, display_line, line_x, y, cell_w, row_h, use_bitmap);
        } else {
            draw_pass(main_brush, display_line, 0.0f, 0.0f);
        }
        if (has_head_chars && matrix_brush) {
            draw_pass(matrix_brush.get(), head_line, 0.0f, 0.0f);
        }
        render_sparkles_on_line(target, i, display_line, line_x, y, advance_w, row_h);
    }
}

// Whether the per-line path draws `ld` (the same test as its loop over the visible lines).
bool ShellDocumentView::line_visible(
    const LineDraw& ld, std::size_t first_vis, float row_h, float top, float bottom) noexcept {
    return ld.index >= first_vis && ld.y + row_h >= top && ld.y <= bottom;
}

// Whether this frame has a pass that can come from the text layer. With Summer Flames ghosts
// the main text goes line by line, so without a shadow or glow layer nothing would use it.
bool ShellDocumentView::text_layer_useful() const {
    if (anim_fx_.flame_ghost_brush() == nullptr || settings_.fx_drop_shadow || settings_.fx_bloom) {
        return true;
    }
    const std::optional<AnimatedEffect> effect = anim_fx_.effect();
    if (!effect.has_value() || !soft_glow_enabled_) {
        return false;
    }
    const FxSoftGlow glow = soft_glow(*effect);
    return glow.quarter > 0.0f || glow.eighth > 0.0f || !anim_fx_.glow().empty();
}

ShellDocumentView::LineDraw ShellDocumentView::make_line_draw(std::size_t i,
                                                              float base_x,
                                                              float base_y,
                                                              float row_h,
                                                              std::size_t first_vis,
                                                              float reveal_span) const {
    LineDraw ld;
    ld.index = i;
    ld.y = base_y + static_cast<float>(i) * row_h;
    ld.x = base_x;
    if (fx_.glitch_active) {
        for (const auto& sl : fx_.glitch_slices) {
            if (i >= sl.start_line && i < sl.start_line + sl.line_count) {
                ld.x += sl.offset_x;
                ld.glitched = true;
                break;
            }
        }
        if (!ld.glitched && (i % 5 == 0)) {
            ld.x += ((i % 2 == 0) ? 10.0f : -10.0f);
            ld.glitched = true;
        }
    }
    ld.x += anim_fx_.glitch_line_shift_px(i);
    ld.display = doc_.lines[i];
    if (fx_.reveal_progress < 1.0f) {
        apply_reveal(ld, static_cast<float>(i) - static_cast<float>(first_vis), reveal_span);
    }
    return ld;
}

// Matrix reveal: characters behind the front are hidden, the ones at the front become falling
// head glyphs.
void ShellDocumentView::apply_reveal(LineDraw& ld, float rel_line, float reveal_span) const {
    ld.head.assign(ld.display.size(), U' ');
    constexpr std::array<char32_t, 8> glyph_pool = {U'▓', U'▒', U'░', U'█', U'╬', U'╫', U'╪', U'■'};
    for (std::size_t c = 0; c < ld.display.size(); ++c) {
        const float wave_delay = 5.5f * (0.5f + 0.5f * std::sin(static_cast<float>(c) * 0.28f)) +
                                 2.5f * (0.5f + 0.5f * std::cos(static_cast<float>(c) * 0.73f));
        const float hash_delay = static_cast<float>((c * 17U + 5U) % 5U);
        const float col_front = fx_.reveal_progress * reveal_span - (wave_delay + hash_delay);
        if (rel_line > col_front) {
            ld.display[c] = U' ';
        } else if (rel_line > col_front - 2.6f && ld.display[c] != U' ') {
            ld.head[c] = glyph_pool[(ld.index * 7 + c * 13 +
                                     static_cast<std::size_t>(fx_.time_sec * 24.0f)) %
                                    glyph_pool.size()];
            ld.display[c] = U' ';
            ld.has_head = true;
        }
    }
}

void ShellDocumentView::draw_line_text(ID2D1RenderTarget* target,
                                       ID2D1Brush* brush,
                                       const LineDraw& line,
                                       const LineGeometry& g) {
    if (displaced_glyphs()) {
        render_smooth_ripple_line(
            target, brush, line.display, line.x, line.y, g.cell_w, g.row_h, g.use_bitmap);
    } else if (g.use_bitmap) {
        render_bitmap_line(target, brush, line.display, line.x, line.y, g.cell_w, g.row_h);
    } else {
        render_system_line(target, brush, line.display, line.x, line.y, g.max_right, g.row_h);
    }
}

bool ShellDocumentView::build_text_layer(ID2D1RenderTarget* target,
                                         const std::vector<LineDraw>& lines,
                                         const D2D1_RECT_F& area,
                                         const LineGeometry& g) {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    const float sx = dpi_x / 96.0f;
    const float sy = dpi_y / 96.0f;
    TextLayerKey key;
    key.content = layer_hash_seed;
    for (const LineDraw& ld : lines) {
        key.content = hash_layer_line(key.content, ld.display, ld.x);
        key.content = hash_layer_line(key.content, std::u32string(), ld.y);
    }
    key.motion = displaced_glyphs() ? ++layer_motion_ : 0U;
    key.origin_x = static_cast<int>(std::floor(area.left * sx));
    key.origin_y = static_cast<int>(std::floor(area.top * sy));
    key.width_px = static_cast<int>(std::ceil(area.right * sx)) - key.origin_x;
    key.height_px = static_cast<int>(std::ceil(area.bottom * sy)) - key.origin_y;
    key.font = static_cast<int>(settings_.font);
    key.zoom = settings_.zoom_percent;
    key.pixel_perfect = settings_.pixel_perfect;
    return text_layer_.update(target, key, [&](ID2D1RenderTarget* rt, ID2D1Brush* white) {
        for (const LineDraw& ld : lines) {
            draw_line_text(rt, white, ld, g);
        }
    });
}

bool ShellDocumentView::exact_layer_offset(ID2D1RenderTarget* target,
                                           float dx,
                                           float dy,
                                           const std::vector<LineDraw>& lines,
                                           const LineGeometry& g,
                                           int& ox,
                                           int& oy) const {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    const float sx = dpi_x / 96.0f;
    const float sy = dpi_y / 96.0f;
    if (!layer_offset(dx * sx, dy * sy, settings_.pixel_perfect, ox, oy)) {
        return false;
    }
    // Ligature fonts draw undisplaced lines with one coloured DrawText each, which blends
    // differently from a white mask filled with the colour: their passes stay per line.
    if (!g.use_bitmap && !displaced_glyphs() &&
        (frame_text_atlas_ == nullptr || frame_text_atlas_->ligatures())) {
        return false;
    }
    if (g.use_bitmap) {
        // Bitmap glyphs are drawn at fractional positions: only whole-pixel copies are exact.
        return whole_pixel(dx * sx, ox) && whole_pixel(dy * sy, oy);
    }
    std::vector<float> baselines;
    baselines.reserve(lines.size());
    for (const LineDraw& ld : lines) {
        baselines.push_back((ld.y + text_baseline_) * sy);
    }
    return baseline_layer_offset(baselines, dy * sy, oy);
}

void ShellDocumentView::layer_pass(ID2D1RenderTarget* target,
                                   ID2D1Brush* brush,
                                   float dx,
                                   float dy,
                                   const std::vector<LineDraw>& lines,
                                   const LineGeometry& g,
                                   const std::function<void(const LineDraw&)>& per_line) {
    if (brush == nullptr) {
        return;
    }
    int ox = 0;
    int oy = 0;
    if (frame_layer_ && exact_layer_offset(target, dx, dy, lines, g, ox, oy)) {
        text_layer_.fill(target, brush, ox, oy);
        return;
    }
    for (const LineDraw& ld : lines) {
        per_line(ld);
    }
}

void ShellDocumentView::render_layered_fx_passes(
    ID2D1RenderTarget* target,
    const std::vector<LineDraw>& lines,
    const PassBrushes& b,
    const LineGeometry& g,
    bool ghosts_per_line,
    const std::function<void(const LineDraw&, ID2D1Brush*, float, float)>& draw_at) {
    for (const FxGlowPass& gp : anim_fx_.glow()) {
        ID2D1Brush* brush = gp.neon ? b.neon : b.fx_fill;
        if (brush == nullptr) {
            continue;
        }
        brush->SetOpacity(gp.opacity);
        layer_pass(target, brush, gp.dx, gp.dy, lines, g, [&](const LineDraw& ld) {
            if (displaced_glyphs()) {
                render_smooth_ripple_line(target,
                                          brush,
                                          ld.display,
                                          ld.x,
                                          ld.y,
                                          g.cell_w,
                                          g.row_h,
                                          g.use_bitmap,
                                          gp.dx,
                                          gp.dy);
            } else {
                draw_at(ld, brush, gp.dx, gp.dy);
            }
        });
        brush->SetOpacity(1.0f);
    }
    ID2D1Brush* ghost = anim_fx_.flame_ghost_brush();
    if (ghost == nullptr || ghosts_per_line) {
        return; // ghosts reaching the line above are drawn line by line with the main pass
    }
    for (std::size_t k = 0; k < flame_ghosts.size(); ++k) {
        ghost->SetOpacity(flame_ghosts[k].opacity);
        const float dx = flame_flicker_px(k, anim_fx_.time());
        const float dy = -flame_ghosts[k].rise * g.row_h;
        layer_pass(target, ghost, dx, dy, lines, g, [&](const LineDraw& ld) {
            draw_at(ld, ghost, dx, dy);
        });
    }
    ghost->SetOpacity(1.0f);
}

// Summer Flames: each line's ghosts, glitch copies and main text in the old per-line order, so a
// line's ghosts rising into the line above are drawn over that line's text as before.
void ShellDocumentView::render_lines_with_ghosts(ID2D1RenderTarget* target,
                                                 const std::vector<LineDraw>& lines,
                                                 const PassBrushes& b,
                                                 const LineGeometry& g,
                                                 const LineDrawAt& draw_at) {
    ID2D1Brush* ghost = anim_fx_.flame_ghost_brush();
    for (const LineDraw& ld : lines) {
        for (std::size_t k = 0; k < flame_ghosts.size(); ++k) {
            ghost->SetOpacity(flame_ghosts[k].opacity);
            draw_at(
                ld, ghost, flame_flicker_px(k, anim_fx_.time()), -flame_ghosts[k].rise * g.row_h);
        }
        ghost->SetOpacity(1.0f);
        if (ld.glitched && b.glitch_red != nullptr && b.glitch_cyan != nullptr) {
            draw_at(ld, b.glitch_red, -4.0f, 0.0f);
            draw_at(ld, b.glitch_cyan, 4.0f, 0.0f);
        }
        if (displaced_glyphs()) {
            render_smooth_ripple_line(
                target, b.main, ld.display, ld.x, ld.y, g.cell_w, g.row_h, g.use_bitmap);
        } else {
            draw_at(ld, b.main, 0.0f, 0.0f);
        }
    }
}

void ShellDocumentView::render_lines_layered(ID2D1RenderTarget* target,
                                             const ThemeColors& theme,
                                             const std::vector<LineDraw>& lines,
                                             const PassBrushes& b,
                                             const LineGeometry& g) {
    // A pass at an offset that cannot come from the layer: the line's undisplaced glyphs.
    const LineDrawAt draw_at = [&](const LineDraw& ld, ID2D1Brush* br, float dx, float dy) {
        if (g.use_bitmap) {
            render_bitmap_line(target, br, ld.display, ld.x + dx, ld.y + dy, g.cell_w, g.row_h);
        } else {
            render_system_line(target, br, ld.display, ld.x + dx, ld.y + dy, g.max_right, g.row_h);
        }
    };
    const auto pass = [&](ID2D1Brush* br, float dx, float dy) {
        layer_pass(
            target, br, dx, dy, lines, g, [&](const LineDraw& ld) { draw_at(ld, br, dx, dy); });
    };
    for (const LineDraw& ld : lines) {
        render_highlights(target, theme, ld.index, ld.x, ld.y, g.advance_w, g.row_h);
    }
    pass(b.shadow, 2.0f, 2.0f);
    pass(b.shadow, 3.0f, 3.0f);
    if (b.split_red != nullptr && b.split_blue != nullptr && anim_fx_.glitch_burst()) {
        const float split = anim_fx_.glitch_split_px();
        pass(b.split_red, split, 0.0f);
        pass(b.split_blue, -split, 0.0f);
        b.main->SetOpacity(0.25f);
        pass(b.main, 1.5f, 0.0f);
        pass(b.main, -1.5f, 0.0f);
        b.main->SetOpacity(1.0f);
    }
    const bool ghosts = b.fx_fill != nullptr && anim_fx_.flame_ghost_brush() != nullptr;
    if (b.fx_fill != nullptr) {
        render_layered_fx_passes(target, lines, b, g, ghosts, draw_at);
    }
    if (ghosts) {
        render_lines_with_ghosts(target, lines, b, g, draw_at);
    } else {
        for (const LineDraw& ld : lines) {
            if (ld.glitched && b.glitch_red != nullptr && b.glitch_cyan != nullptr) {
                draw_at(ld, b.glitch_red, -4.0f, 0.0f);
                draw_at(ld, b.glitch_cyan, 4.0f, 0.0f);
            }
        }
        pass(b.main, 0.0f, 0.0f);
    }
    render_line_overlays(target, lines, b, g, draw_at);
}

// Matrix reveal heads and sparkles, per line after the text.
void ShellDocumentView::render_line_overlays(ID2D1RenderTarget* target,
                                             const std::vector<LineDraw>& lines,
                                             const PassBrushes& b,
                                             const LineGeometry& g,
                                             const LineDrawAt& draw_at) {
    for (const LineDraw& ld : lines) {
        if (ld.has_head && b.matrix != nullptr) {
            const LineDraw heads{ld.index, ld.x, ld.y, ld.head, std::u32string(), false, false};
            draw_at(heads, b.matrix, 0.0f, 0.0f);
        }
        render_sparkles_on_line(target, ld.index, ld.display, ld.x, ld.y, g.advance_w, g.row_h);
    }
}

} // namespace pmnfo
