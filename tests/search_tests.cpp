#include "pmnfo/document.h"
#include "pmnfo/search.h"
#include "test_support.h"

using pmnfo::decode_document;
using pmnfo::Document;
using pmnfo::find_matches;
using pmnfo::TextEncoding;

namespace {

Document make_doc(const std::vector<std::u32string>& lines) {
    Document doc;
    doc.encoding = TextEncoding::cp437;
    doc.lines = lines;
    return doc;
}

} // namespace

void run_search_tests() {
    {
        auto doc = make_doc({});
        auto matches = find_matches(doc, U"test");
        TEST_ASSERT_EQ(matches.size(), 0u);
    }

    {
        auto doc = make_doc({U"Hello world"});
        auto matches = find_matches(doc, U"");
        TEST_ASSERT_EQ(matches.size(), 0u);
    }

    {
        auto doc = make_doc({U"Hello world"});
        auto matches = find_matches(doc, U"world");
        TEST_ASSERT_EQ(matches.size(), 1u);
        TEST_ASSERT_EQ(matches[0].begin.line, 0u);
        TEST_ASSERT_EQ(matches[0].begin.column, 6u);
        TEST_ASSERT_EQ(matches[0].end.column, 11u);
    }

    {
        auto doc = make_doc({U"HELLO World"});
        auto matches = find_matches(doc, U"hello");
        TEST_ASSERT_EQ(matches.size(), 1u);
        TEST_ASSERT_EQ(matches[0].begin.column, 0u);
        TEST_ASSERT_EQ(matches[0].end.column, 5u);
    }

    {
        // Non-ASCII characters are compared exactly.
        auto doc = make_doc({U"café"});
        auto matches_lower = find_matches(doc, U"café");
        auto matches_upper = find_matches(doc, U"CAFÉ");
        TEST_ASSERT_EQ(matches_lower.size(), 1u);
        TEST_ASSERT_EQ(matches_upper.size(), 0u);
    }

    {
        auto doc = make_doc({U"aaaa"});
        auto matches = find_matches(doc, U"aa");
        TEST_ASSERT_EQ(matches.size(), 2u);
        TEST_ASSERT_EQ(matches[0].begin.column, 0u);
        TEST_ASSERT_EQ(matches[0].end.column, 2u);
        TEST_ASSERT_EQ(matches[1].begin.column, 2u);
        TEST_ASSERT_EQ(matches[1].end.column, 4u);
    }

    {
        auto doc = make_doc({U"first line", U"second line", U"third"});
        auto matches = find_matches(doc, U"line");
        TEST_ASSERT_EQ(matches.size(), 2u);
        TEST_ASSERT_EQ(matches[0].begin.line, 0u);
        TEST_ASSERT_EQ(matches[1].begin.line, 1u);
    }

    {
        Document doc;
        doc.encoding = TextEncoding::cp437;
        doc.lines.emplace_back(200, U'a');
        auto matches = find_matches(doc, U"aa", 5);
        TEST_ASSERT_EQ(matches.size(), 5u);
    }
}
