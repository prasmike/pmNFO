#pragma once

#include "pmnfo/document.h"
#include "pmnfo/settings.h"
#include "pmnfo/shell/overlay_ui.h"

#include <string>

namespace pmnfo {

// Helpers shared by window.cpp, window_diagnostics.cpp and test_scenes.cpp; not part of the
// window's interface.

// Text of the Unsupported File message.
inline constexpr const wchar_t* unsupported_file_text =
    L"This is not a text file. pmNFO opens NFO, DIZ, ANSI and other text files (CP437 or "
    L"UTF-8); drop music files on the window to play them.";

// Overlay state that follows the shown document: ANSI art disables colouring effects, palette,
// invert and fonts, and the status bar shows its size instead of the palette name.
void set_ansi_ui(OverlayUiState& ui, const Document& doc);

// The document shown at start: the Welcome Screen, or an empty page when it is turned off.
Document make_start_document(const Settings& settings);

// Window title for a document path: "pmNFO | <file name>", or "pmNFO" without a path.
std::wstring extract_filename(const wchar_t* path);

} // namespace pmnfo
