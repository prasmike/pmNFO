#pragma once

#include "pmnfo/document.h"
#include "pmnfo/search.h"

namespace pmnfo {

struct SelectionRange {
    TextPosition start;
    TextPosition end;
};

SelectionRange normalize_selection(SelectionRange range) noexcept;
std::u32string selected_text(const Document& document, SelectionRange range);

} // namespace pmnfo
