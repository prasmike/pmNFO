#pragma once

#include "pmnfo/settings.h"
#include "pmnfo/shell/document_view.h"
#include "pmnfo/shell/overlay_ui.h"

#include <string>
#include <string_view>

namespace pmnfo {

// Named, deterministic window states for --test-render, --test-export, the frame benchmarks and
// the atlas checks (no audio, no network). See test_scenes.cpp for the scene names.

// Sets up `s`, `ui` and the search query for `scene`; false for an unknown scene name.
bool apply_test_scene(const wchar_t* scene,
                      Settings& s,
                      OverlayUiState& ui,
                      std::wstring& search_query);

// Fixed animation time of a scene, so screenshots are reproducible.
float fx_scene_time(std::wstring_view scene_name, const Settings& s);

// Initial scroll offset of a scene ("-scrolled", "-scrolled-<px>" and ANSI scroll scenes).
float fx_scene_scroll(const wchar_t* scene, float line_h) noexcept;

// Applies the scene's rendering switches ("-rects", "-glyphs", "-clip", phase counts) to `view`.
void apply_scene_view_hooks(ShellDocumentView& view, std::wstring_view scene) noexcept;

// True for a "-rects" reference scene.
bool fx_scene_uses_rects(std::wstring_view scene) noexcept;

} // namespace pmnfo
