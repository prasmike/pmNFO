#include "pmnfo/document.h"
#include "pmnfo/selection.h"
#include "test_support.h"

using pmnfo::Document;
using pmnfo::normalize_selection;
using pmnfo::selected_text;
using pmnfo::SelectionRange;
using pmnfo::TextEncoding;
using pmnfo::TextPosition;

namespace {

Document make_doc(const std::vector<std::u32string>& lines) {
    Document doc;
    doc.encoding = TextEncoding::cp437;
    doc.lines = lines;
    return doc;
}

} // namespace

void run_selection_tests() {
    {
        SelectionRange range{TextPosition{0, 5}, TextPosition{0, 2}};
        auto normalized = normalize_selection(range);
        TEST_ASSERT_EQ(normalized.start.line, 0u);
        TEST_ASSERT_EQ(normalized.start.column, 2u);
        TEST_ASSERT_EQ(normalized.end.line, 0u);
        TEST_ASSERT_EQ(normalized.end.column, 5u);
    }

    {
        SelectionRange range{TextPosition{1, 0}, TextPosition{0, 3}};
        auto normalized = normalize_selection(range);
        TEST_ASSERT_EQ(normalized.start.line, 0u);
        TEST_ASSERT_EQ(normalized.start.column, 3u);
        TEST_ASSERT_EQ(normalized.end.line, 1u);
        TEST_ASSERT_EQ(normalized.end.column, 0u);
    }

    {
        auto doc = make_doc({U"hello world"});
        SelectionRange range{TextPosition{0, 0}, TextPosition{0, 5}};
        auto text = selected_text(doc, range);
        TEST_ASSERT_EQ(text, U"hello");
    }

    {
        auto doc = make_doc({U"hello", U"world"});
        SelectionRange range{TextPosition{0, 3}, TextPosition{1, 2}};
        auto text = selected_text(doc, range);
        TEST_ASSERT_EQ(text, U"lo\nwo");
    }

    {
        auto doc = make_doc({U"reversed"});
        SelectionRange range{TextPosition{0, 6}, TextPosition{0, 2}};
        auto text = selected_text(doc, range);
        TEST_ASSERT_EQ(text, U"vers");
    }
}
