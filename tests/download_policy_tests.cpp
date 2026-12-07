#include "pmnfo/download_policy.h"
#include "test_support.h"

#include <string>
#include <vector>

using pmnfo::download_attempt_count;
using pmnfo::download_candidate_for_attempt;
using pmnfo::download_candidates;
using pmnfo::download_retry_delay_ms;

void run_download_policy_tests() {
    // Other hosts: only the URL itself, retried 3 times.
    {
        const std::wstring url = L"https://dl.emu-land.net/roms/nsf/Batman.zip";
        const std::vector<std::wstring> c = download_candidates(url);
        TEST_ASSERT_EQ(c.size(), 1u);
        TEST_ASSERT(c[0] == url);
        TEST_ASSERT_EQ(download_attempt_count(c.size()), 3);
        TEST_ASSERT(download_candidate_for_attempt(c, 1) == url);
        TEST_ASSERT(download_candidate_for_attempt(c, 3) == url);
    }
    // scene.org /get/: original first, then the mirrors, capped to 4 URLs in total.
    {
        const std::wstring url = L"https://files.scene.org/get/music/artists/b/x.mp3.zip";
        const std::vector<std::wstring> c = download_candidates(url);
        TEST_ASSERT_EQ(c.size(), 4u);
        TEST_ASSERT(c[0] == url);
        TEST_ASSERT(c[1] == L"https://files.scene.org/get:de-https/music/artists/b/x.mp3.zip");
        TEST_ASSERT(c[2] == L"https://files.scene.org/get:se-https/music/artists/b/x.mp3.zip");
        TEST_ASSERT(c[3] == L"https://files.scene.org/get:no-http/music/artists/b/x.mp3.zip");
        TEST_ASSERT_EQ(download_attempt_count(c.size()), 4);
        TEST_ASSERT(download_candidate_for_attempt(c, 2) == c[1]);
        TEST_ASSERT(download_candidate_for_attempt(c, 4) == c[3]);
    }
    // A URL that already names a mirror skips it; http scheme and host case are kept.
    {
        const std::wstring url = L"http://Files.Scene.org/get:de-https/demos/a.zip";
        const std::vector<std::wstring> c = download_candidates(url);
        TEST_ASSERT_EQ(c.size(), 4u);
        TEST_ASSERT(c[1] == L"http://Files.Scene.org/get:se-https/demos/a.zip");
        TEST_ASSERT(c[2] == L"http://Files.Scene.org/get:no-http/demos/a.zip");
        TEST_ASSERT(c[3] == L"http://Files.Scene.org/get:hu-http/demos/a.zip");
    }
    // Not a download URL: view pages, an empty path or a broken selector stay single.
    TEST_ASSERT_EQ(download_candidates(L"https://files.scene.org/view/music/x.zip").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"https://files.scene.org/get/").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"https://files.scene.org/get").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"https://files.scene.org/get:/x.zip").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"https://files.scene.org/getaway/x.zip").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"https://evil.example/files.scene.org/get/x").size(), 1u);
    TEST_ASSERT_EQ(download_candidates(L"").size(), 1u);
    TEST_ASSERT(download_candidate_for_attempt({}, 1).empty());

    // Attempt counts.
    TEST_ASSERT_EQ(download_attempt_count(0), 3);
    TEST_ASSERT_EQ(download_attempt_count(2), 3);
    TEST_ASSERT_EQ(download_attempt_count(9), 4);

    // Delays: mirror switch 250 ms, same URL 1 s / 2 s or Retry-After capped to 5 s.
    TEST_ASSERT_EQ(download_retry_delay_ms(1, 0, false), 250u);
    TEST_ASSERT_EQ(download_retry_delay_ms(1, 3000, false), 250u);
    TEST_ASSERT_EQ(download_retry_delay_ms(1, 0, true), 1000u);
    TEST_ASSERT_EQ(download_retry_delay_ms(2, 0, true), 2000u);
    TEST_ASSERT_EQ(download_retry_delay_ms(1, 3000, true), 3000u);
    TEST_ASSERT_EQ(download_retry_delay_ms(1, 60000, true), 5000u);
}
