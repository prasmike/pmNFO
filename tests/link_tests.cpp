#include "pmnfo/search.h"
#include "test_support.h"

using pmnfo::find_links;

void run_link_tests() {
    {
        auto links = find_links(U"");
        TEST_ASSERT_EQ(links.size(), 0u);
    }

    {
        auto links = find_links(U"Visit https://example.com for details.");
        TEST_ASSERT_EQ(links.size(), 1u);
        TEST_ASSERT_EQ(links[0].url, U"https://example.com");
        TEST_ASSERT_EQ(links[0].start, 6u);
        TEST_ASSERT_EQ(links[0].end, 25u);
    }

    {
        auto links = find_links(U"http://test.org/path.");
        TEST_ASSERT_EQ(links.size(), 1u);
        TEST_ASSERT_EQ(links[0].url, U"http://test.org/path");
    }

    {
        auto links = find_links(U"ftp://invalid.com and https://valid.com");
        TEST_ASSERT_EQ(links.size(), 1u);
        TEST_ASSERT_EQ(links[0].url, U"https://valid.com");
    }

    {
        auto links = find_links(U"See (https://example.com) and [https://another.org]!");
        TEST_ASSERT_EQ(links.size(), 2u);
        TEST_ASSERT_EQ(links[0].url, U"https://example.com");
        TEST_ASSERT_EQ(links[1].url, U"https://another.org");
    }

    {
        auto links = find_links(U"https://a.com https://b.com");
        TEST_ASSERT_EQ(links.size(), 2u);
        TEST_ASSERT_EQ(links[0].url, U"https://a.com");
        TEST_ASSERT_EQ(links[1].url, U"https://b.com");
    }
}
