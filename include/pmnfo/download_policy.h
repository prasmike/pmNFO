#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pmnfo {

// Retry policy of the remote audio downloader (platform independent, unit tested).

// Upper bound on the attempts of one download.
constexpr int max_download_attempts_total = 4;

// URLs one download tries, in order: the original URL first. A files.scene.org/get/<path> or
// files.scene.org/get:<mirror>/<path> URL adds the same path through the alternative mirror
// selectors de-https, se-https, no-http and hu-http (skipping the one it names), so a
// regional mirror that is down or has no DNS record does not fail the track. At most
// max_download_attempts_total entries.
std::vector<std::wstring> download_candidates(const std::wstring& url);

// Attempts for a download with `candidate_count` URLs: 3, or one per candidate when there are
// more (at most max_download_attempts_total).
int download_attempt_count(std::size_t candidate_count) noexcept;

// URL of attempt `attempt` (1-based); a single candidate is retried, more are cycled.
const std::wstring& download_candidate_for_attempt(const std::vector<std::wstring>& candidates,
                                                   int attempt);

// Wait in milliseconds after failed attempt `attempt` (1-based) before the next one. A switch to
// another URL waits 250 ms; the same URL waits the server's Retry-After (capped to 5 s) or
// 1 s per failed attempt.
std::uint32_t
download_retry_delay_ms(int attempt, std::uint32_t retry_after_ms, bool same_url) noexcept;

} // namespace pmnfo
