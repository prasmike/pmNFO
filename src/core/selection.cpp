#include "pmnfo/selection.h"

#include <algorithm>
#include <string>

namespace pmnfo {

SelectionRange normalize_selection(SelectionRange range) noexcept {
    if (range.end.line < range.start.line ||
        (range.end.line == range.start.line && range.end.column < range.start.column)) {
        std::swap(range.start, range.end);
    }
    return range;
}

std::u32string selected_text(const Document& document, SelectionRange range) {
    range = normalize_selection(range);
    std::u32string result;
    if (range.start.line >= document.lines.size()) {
        return result;
    }
    for (std::size_t line_index = range.start.line;
         line_index <= range.end.line && line_index < document.lines.size();
         ++line_index) {
        const auto& line = document.lines[line_index];
        std::size_t start_column = (line_index == range.start.line) ? range.start.column : 0;
        std::size_t end_column = (line_index == range.end.line) ? range.end.column : line.size();
        start_column = std::min(start_column, line.size());
        end_column = std::min(end_column, line.size());
        if (end_column > start_column) {
            result.append(line.substr(start_column, end_column - start_column));
        }
        if (line_index != range.end.line) {
            result.push_back(U'\n');
        }
    }
    return result;
}

} // namespace pmnfo
