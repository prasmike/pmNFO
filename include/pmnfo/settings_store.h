#pragma once

#include "pmnfo/settings.h"

#include <optional>
#include <string>
#include <string_view>

namespace pmnfo {

bool load_settings(Settings& out, const std::wstring& path);
bool save_settings(const Settings& settings, const std::wstring& path);

// settings.ini text of `settings`, and the settings of such a text (defaults for missing keys,
// sanitised). load_settings / save_settings read and write exactly this text.
std::string settings_to_text(const Settings& settings);
void settings_from_text(std::string_view text, Settings& out);

// Merges the settings a window changed onto the file on disk, so settings saved meanwhile by
// another window are kept: for every key of `current`, the value from `current` when it differs
// from `baseline` (what the window loaded or last saved), otherwise the value in `disk` (or
// `current` when the disk text lacks the key). The recent_N keys are one group: all of them
// come from `current` when the list changed, otherwise from `disk`.
std::string
merge_settings_text(std::string_view disk, std::string_view baseline, std::string_view current);

// Diagnostics only: makes default_settings_path() return `path` (empty restores the default).
void set_settings_path_override(const std::wstring& path);

std::wstring default_settings_path();
bool load_default_settings(Settings& out);
bool save_default_settings(const Settings& settings);

// The settings.ini key of a font preset (such as "modern" or "cascadia_mono"), and the preset of an
// exact key (no value for anything else).
std::string font_key(FontPreset font);
std::optional<FontPreset> parse_font_key(std::string_view key);

} // namespace pmnfo
