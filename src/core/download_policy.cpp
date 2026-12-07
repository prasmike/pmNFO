#include "pmnfo/download_policy.h"

#include <algorithm>
#include <array>
#include <cwctype>
#include <string_view>

namespace pmnfo {
namespace {

constexpr std::array<std::wstring_view, 4> scene_org_mirrors = {
    L"de-https", L"se-https", L"no-http", L"hu-http"};
constexpr std::uint32_t mirror_switch_delay_ms = 250;
constexpr std::uint32_t max_retry_after_wait_ms = 5000;
constexpr int min_attempts = 3;

bool starts_with_ci(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(static_cast<wint_t>(text[i])) !=
            std::towlower(static_cast<wint_t>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

// Splits a files.scene.org download URL into its "<scheme>://files.scene.org/get" prefix, the
// mirror selector (empty for plain /get/) and the file path. False for any other URL.
bool split_scene_org_url(std::wstring_view url,
                         std::wstring_view& prefix,
                         std::wstring_view& selector,
                         std::wstring_view& path) noexcept {
    std::size_t base = 0;
    if (starts_with_ci(url, L"https://files.scene.org/get")) {
        base = std::wstring_view(L"https://files.scene.org/get").size();
    } else if (starts_with_ci(url, L"http://files.scene.org/get")) {
        base = std::wstring_view(L"http://files.scene.org/get").size();
    } else {
        return false;
    }
    if (base >= url.size()) {
        return false;
    }
    prefix = url.substr(0, base);
    std::wstring_view rest = url.substr(base);
    if (rest.front() == L':') {
        const std::size_t slash = rest.find(L'/');
        if (slash == std::wstring_view::npos || slash == 1) {
            return false;
        }
        selector = rest.substr(1, slash - 1);
        rest = rest.substr(slash);
    } else {
        selector = {};
    }
    if (rest.size() < 2 || rest.front() != L'/') {
        return false;
    }
    path = rest.substr(1);
    return true;
}

} // namespace

std::vector<std::wstring> download_candidates(const std::wstring& url) {
    std::vector<std::wstring> out{url};
    std::wstring_view prefix;
    std::wstring_view selector;
    std::wstring_view path;
    if (!split_scene_org_url(url, prefix, selector, path)) {
        return out;
    }
    for (const std::wstring_view mirror : scene_org_mirrors) {
        if (out.size() >= static_cast<std::size_t>(max_download_attempts_total)) {
            break;
        }
        if (mirror == selector) {
            continue;
        }
        std::wstring candidate(prefix);
        candidate += L':';
        candidate += mirror;
        candidate += L'/';
        candidate += path;
        out.push_back(std::move(candidate));
    }
    return out;
}

int download_attempt_count(std::size_t candidate_count) noexcept {
    const std::size_t capped =
        std::min(candidate_count, static_cast<std::size_t>(max_download_attempts_total));
    return std::max(min_attempts, static_cast<int>(capped));
}

const std::wstring& download_candidate_for_attempt(const std::vector<std::wstring>& candidates,
                                                   int attempt) {
    static const std::wstring empty;
    if (candidates.empty()) {
        return empty;
    }
    const std::size_t index =
        static_cast<std::size_t>(std::max(attempt, 1) - 1) % candidates.size();
    return candidates[index];
}

std::uint32_t
download_retry_delay_ms(int attempt, std::uint32_t retry_after_ms, bool same_url) noexcept {
    if (!same_url) {
        return mirror_switch_delay_ms;
    }
    if (retry_after_ms > 0) {
        return std::min(retry_after_ms, max_retry_after_wait_ms);
    }
    return 1000U * static_cast<std::uint32_t>(std::max(attempt, 1));
}

} // namespace pmnfo
