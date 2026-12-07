#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace pmnfo {

// Downloads a complete HTTP/HTTPS body (redirects, retries and the 32 MiB limit included).
// The download aborts when *cancel_gen stops matching expected_gen. Returns false with a
// human-readable reason in `error`.
bool http_download(const std::wstring& url,
                   std::vector<std::uint8_t>& out,
                   std::wstring& error,
                   const std::atomic<std::uint64_t>* cancel_gen = nullptr,
                   std::uint64_t expected_gen = 0);

} // namespace pmnfo
