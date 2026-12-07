#include "pmnfo/playback_policy.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace pmnfo {
namespace {

std::wstring to_upper_ascii(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) {
        if (c >= L'a' && c <= L'z') {
            c = static_cast<wchar_t>(c - L'a' + L'A');
        }
    }
    return out;
}

std::wstring_view base_name(std::wstring_view path) noexcept {
    const std::size_t q = path.find(L'?');
    if (q != std::wstring_view::npos) {
        path = path.substr(0, q);
    }
    const std::size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring_view::npos) ? path : path.substr(slash + 1);
}

bool contains_ext(const wchar_t* const* list, std::size_t count, std::wstring_view ext) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        if (ext == list[i]) {
            return true;
        }
    }
    return false;
}

constexpr std::array<const wchar_t*, 34> openmpt_exts = {
    L"MOD", L"XM",   L"S3M", L"IT",  L"MPTM", L"MTM",  L"STM",   L"669", L"FAR",
    L"ULT", L"MED",  L"OKT", L"DBM", L"DMF",  L"MO3",  L"PTM",   L"PSM", L"MDL",
    L"IMF", L"AMF",  L"AMS", L"GDM", L"MT2",  L"DIGI", L"DTM",   L"ICE", L"SFX",
    L"STK", L"KRIS", L"STP", L"J2B", L"UMX",  L"PLM",  L"SYMMOD"};
constexpr std::array<const wchar_t*, 11> gme_exts = {
    L"SPC", L"NSF", L"NSFE", L"GBS", L"VGZ", L"VGM", L"GYM", L"SAP", L"AY", L"HES", L"KSS"};
constexpr std::array<const wchar_t*, 4> miniaudio_exts = {L"MP3", L"OGG", L"WAV", L"FLAC"};
constexpr std::array<const wchar_t*, 18> non_audio_exts = {L"TXT",
                                                           L"NFO",
                                                           L"DIZ",
                                                           L"ME",
                                                           L"1ST",
                                                           L"DOC",
                                                           L"PDF",
                                                           L"HTM",
                                                           L"HTML",
                                                           L"URL",
                                                           L"JPG",
                                                           L"JPEG",
                                                           L"PNG",
                                                           L"GIF",
                                                           L"BMP",
                                                           L"EXE",
                                                           L"COM",
                                                           L"MD"};

bool is_macos_metadata(std::wstring_view name) noexcept {
    if (name.rfind(L"__MACOSX/", 0) == 0 || name.find(L"/__MACOSX/") != std::wstring_view::npos) {
        return true;
    }
    const std::wstring_view base = base_name(name);
    return base.rfind(L"._", 0) == 0 || base == L".DS_Store";
}

// Suffixes that name a playlist, an archive or a non-audio file: the Amiga-style prefix rule does
// not override them ("sid.m3u" is a playlist, "mod.nfo" is a document).
bool blocks_prefix_rule(std::wstring_view upper_suffix) noexcept {
    constexpr std::array<const wchar_t*, 5> container_exts = {
        L"M3U", L"M3U8", L"PLS", L"ZIP", L"GZ"};
    return contains_ext(container_exts.data(), container_exts.size(), upper_suffix) ||
           contains_ext(non_audio_exts.data(), non_audio_exts.size(), upper_suffix);
}

} // namespace

std::wstring upper_suffix_ext(std::wstring_view path_or_name) {
    const std::wstring_view base = base_name(path_or_name);
    const std::size_t dot = base.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot + 1 >= base.size()) {
        return {};
    }
    return to_upper_ascii(base.substr(dot + 1));
}

bool is_playlist_file_name(std::wstring_view path_or_name) {
    const std::wstring ext = upper_suffix_ext(path_or_name);
    return ext == L"M3U" || ext == L"M3U8" || ext == L"PLS";
}

AudioFormatFamily audio_format_family(std::wstring_view upper_ext) noexcept {
    if (upper_ext.empty()) {
        return AudioFormatFamily::unknown;
    }
    if (contains_ext(openmpt_exts.data(), openmpt_exts.size(), upper_ext)) {
        return AudioFormatFamily::openmpt;
    }
    if (upper_ext == L"SID") {
        return AudioFormatFamily::sid;
    }
    if (contains_ext(gme_exts.data(), gme_exts.size(), upper_ext)) {
        return AudioFormatFamily::gme;
    }
    if (contains_ext(miniaudio_exts.data(), miniaudio_exts.size(), upper_ext)) {
        return AudioFormatFamily::miniaudio;
    }
    return AudioFormatFamily::unknown;
}

std::wstring detect_audio_ext(std::wstring_view path_or_name) {
    std::wstring suffix = upper_suffix_ext(path_or_name);
    if (audio_format_family(suffix) != AudioFormatFamily::unknown) {
        return suffix;
    }
    if (blocks_prefix_rule(suffix)) {
        return suffix;
    }
    const std::wstring_view base = base_name(path_or_name);
    const std::size_t dot = base.find(L'.');
    if (dot != std::wstring_view::npos && dot > 0) {
        std::wstring prefix = to_upper_ascii(base.substr(0, dot));
        if (audio_format_family(prefix) != AudioFormatFamily::unknown) {
            return prefix;
        }
    }
    return suffix;
}

bool is_remote_source(std::wstring_view path) noexcept {
    return path.rfind(L"http://", 0) == 0 || path.rfind(L"https://", 0) == 0;
}

bool accept_online_playlist_entry(std::wstring_view entry) noexcept {
    return is_remote_source(entry);
}

std::vector<std::size_t> rank_zip_candidates(const std::vector<ZipEntryInfo>& entries) {
    std::vector<std::size_t> known;
    std::vector<std::size_t> unknown;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const ZipEntryInfo& e = entries[i];
        if (e.is_directory || e.name.empty() || e.name.back() == L'/' || e.name.back() == L'\\' ||
            e.uncompressed_size == 0 || e.uncompressed_size > max_track_bytes ||
            is_macos_metadata(e.name)) {
            continue;
        }
        const std::wstring ext = detect_audio_ext(e.name);
        if (audio_format_family(ext) != AudioFormatFamily::unknown) {
            known.push_back(i);
        } else if (!contains_ext(non_audio_exts.data(), non_audio_exts.size(), ext)) {
            unknown.push_back(i);
        }
    }
    known.insert(known.end(), unknown.begin(), unknown.end());
    return known;
}

std::optional<std::size_t> next_playable_index(const std::vector<EntryBlockReason>& states,
                                               std::size_t current,
                                               bool forward) {
    const std::size_t n = states.size();
    if (n == 0) {
        return std::nullopt;
    }
    const std::size_t cur = current % n;
    for (std::size_t step = 1; step <= n; ++step) {
        const std::size_t idx = forward ? (cur + step) % n : (cur + n - (step % n)) % n;
        if (states[idx] == EntryBlockReason::none) {
            return idx;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> pick_random_playable(const std::vector<EntryBlockReason>& states,
                                                std::size_t current,
                                                std::uint32_t random_value) {
    std::vector<std::size_t> others;
    bool current_playable = false;
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (states[i] != EntryBlockReason::none) {
            continue;
        }
        if (i == current) {
            current_playable = true;
        } else {
            others.push_back(i);
        }
    }
    if (!others.empty()) {
        return others[static_cast<std::size_t>(random_value) % others.size()];
    }
    if (current_playable) {
        return current;
    }
    return std::nullopt;
}

RemoteDecision decide_remote(OnlineMusicConsent mode) noexcept {
    switch (mode) {
    case OnlineMusicConsent::always_allow:
        return RemoteDecision::play;
    case OnlineMusicConsent::disabled_skip:
        return RemoteDecision::skip;
    case OnlineMusicConsent::allow_once:
    default:
        return RemoteDecision::prompt;
    }
}

std::optional<std::string> parse_playlist_line(std::string_view line) {
    const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!line.empty() && is_space(line.front())) {
        line.remove_prefix(1);
    }
    while (!line.empty() && is_space(line.back())) {
        line.remove_suffix(1);
    }
    if (line.empty() || line.front() == '#' || line.front() == '[') {
        return std::nullopt;
    }
    const std::size_t eq = line.find('=');
    if (eq != std::string_view::npos) {
        std::string key;
        for (const char c : line.substr(0, eq)) {
            key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        std::size_t digits = key.size();
        while (digits > 0 && std::isdigit(static_cast<unsigned char>(key[digits - 1])) != 0) {
            --digits;
        }
        const std::string stem = key.substr(0, digits);
        const bool numbered = digits < key.size();
        if (numbered && stem == "file") {
            std::string_view value = line.substr(eq + 1);
            while (!value.empty() && is_space(value.front())) {
                value.remove_prefix(1);
            }
            return value.empty() ? std::nullopt : std::optional<std::string>(value);
        }
        if ((numbered && (stem == "title" || stem == "length")) || key == "numberofentries" ||
            key == "version") {
            return std::nullopt;
        }
    }
    return std::string(line);
}

std::wstring http_status_text(unsigned int status_code) {
    struct StatusName {
        unsigned int code;
        const wchar_t* text;
    };
    static constexpr std::array<StatusName, 20> names = {{
        {400, L"Bad Request"},
        {401, L"Unauthorized"},
        {403, L"Forbidden"},
        {404, L"Not Found"},
        {405, L"Method Not Allowed"},
        {406, L"Not Acceptable"},
        {408, L"Request Timeout"},
        {410, L"Gone"},
        {413, L"Payload Too Large"},
        {414, L"URI Too Long"},
        {416, L"Range Not Satisfiable"},
        {429, L"Too Many Requests"},
        {451, L"Unavailable For Legal Reasons"},
        {500, L"Internal Server Error"},
        {501, L"Not Implemented"},
        {502, L"Bad Gateway"},
        {503, L"Service Unavailable"},
        {504, L"Gateway Timeout"},
        {505, L"HTTP Version Not Supported"},
        {511, L"Network Authentication Required"},
    }};
    std::wstring out = L"HTTP " + std::to_wstring(status_code);
    for (const StatusName& entry : names) {
        if (entry.code == status_code) {
            out += L" ";
            out += entry.text;
            break;
        }
    }
    return out;
}

bool is_retryable_http_status(unsigned int status_code) noexcept {
    return status_code == 408 || status_code == 429 || status_code == 500 || status_code == 502 ||
           status_code == 503 || status_code == 504;
}

bool is_body_complete(std::uint64_t received, std::optional<std::uint64_t> declared) noexcept {
    return !declared.has_value() || *declared == received;
}

std::wstring resolve_redirect(std::wstring_view base_url, std::wstring_view location) {
    if (location.empty()) {
        return {};
    }
    if (is_remote_source(location)) {
        return std::wstring(location);
    }
    const std::size_t scheme_end = base_url.find(L"://");
    if (!is_remote_source(base_url) || scheme_end == std::wstring_view::npos) {
        return {};
    }
    const std::wstring_view scheme = base_url.substr(0, scheme_end); // "http" or "https"
    if (location.rfind(L"//", 0) == 0) {
        return std::wstring(scheme) + L":" + std::wstring(location);
    }
    const std::size_t authority_begin = scheme_end + 3;
    const std::size_t authority_end = base_url.find_first_of(L"/?#", authority_begin);
    const std::wstring_view origin = base_url.substr(0, authority_end);
    if (location.front() == L'/') {
        return std::wstring(origin) + std::wstring(location);
    }
    std::wstring_view path = (authority_end == std::wstring_view::npos)
                                 ? std::wstring_view(L"/")
                                 : base_url.substr(authority_end);
    const std::size_t query = path.find_first_of(L"?#");
    if (query != std::wstring_view::npos) {
        path = path.substr(0, query);
    }
    const std::size_t last_slash = path.find_last_of(L'/');
    const std::wstring_view dir = (last_slash == std::wstring_view::npos)
                                      ? std::wstring_view(L"/")
                                      : path.substr(0, last_slash + 1);
    return std::wstring(origin) + std::wstring(dir) + std::wstring(location);
}

std::optional<SidHeaderInfo> parse_sid_header(const std::uint8_t* data, std::size_t size) noexcept {
    // Magic "PSID"/"RSID"; big-endian song count at 0x0E and start song at 0x10.
    if (data == nullptr || size < 0x12 || (data[0] != 'P' && data[0] != 'R') || data[1] != 'S' ||
        data[2] != 'I' || data[3] != 'D') {
        return std::nullopt;
    }
    const int songs = (static_cast<int>(data[0x0E]) << 8) | static_cast<int>(data[0x0F]);
    const int start = (static_cast<int>(data[0x10]) << 8) | static_cast<int>(data[0x11]);
    SidHeaderInfo info;
    info.songs = std::clamp(songs, 1, 256);
    info.start_song = (start >= 1 && start <= info.songs) ? start : 1;
    return info;
}

std::vector<MediaItem> build_media_items(const std::vector<int>& subtune_counts) {
    std::vector<MediaItem> items;
    for (std::size_t member = 0; member < subtune_counts.size(); ++member) {
        const int count = std::max(1, subtune_counts[member]);
        for (int subtune = 1; subtune <= count; ++subtune) {
            items.push_back({member, subtune});
        }
    }
    return items;
}

namespace {

int hex_digit_value(wchar_t c) noexcept {
    if (c >= L'0' && c <= L'9') {
        return c - L'0';
    }
    if (c >= L'a' && c <= L'f') {
        return c - L'a' + 10;
    }
    if (c >= L'A' && c <= L'F') {
        return c - L'A' + 10;
    }
    return -1;
}

void append_code_point(std::wstring& out, std::uint32_t cp) {
    if constexpr (sizeof(wchar_t) == 2) {
        if (cp >= 0x10000U) {
            cp -= 0x10000U;
            out.push_back(static_cast<wchar_t>(0xD800U + (cp >> 10U)));
            out.push_back(static_cast<wchar_t>(0xDC00U + (cp & 0x3FFU)));
            return;
        }
    }
    out.push_back(static_cast<wchar_t>(cp));
}

// Strict UTF-8 decode of a byte run; false on any malformed or overlong sequence.
bool decode_utf8_run(const std::vector<std::uint8_t>& bytes, std::wstring& out) {
    std::wstring tmp;
    for (std::size_t i = 0; i < bytes.size();) {
        const std::uint8_t b = bytes[i];
        const std::size_t len = b < 0x80U            ? 1U
                                : (b >> 5U) == 0x6U  ? 2U
                                : (b >> 4U) == 0xEU  ? 3U
                                : (b >> 3U) == 0x1EU ? 4U
                                                     : 0U;
        if (len == 0U || i + len > bytes.size()) {
            return false;
        }
        std::uint32_t cp = len == 1U ? b : (b & (0x7FU >> len));
        for (std::size_t k = 1; k < len; ++k) {
            if ((bytes[i + k] & 0xC0U) != 0x80U) {
                return false;
            }
            cp = (cp << 6U) | (bytes[i + k] & 0x3FU);
        }
        static constexpr std::array<std::uint32_t, 5> min_cp = {0U, 0U, 0x80U, 0x800U, 0x10000U};
        if (cp < min_cp[len] || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return false;
        }
        append_code_point(tmp, cp);
        i += len;
    }
    out += tmp;
    return true;
}

} // namespace

std::wstring display_name_from_url(std::wstring_view url) {
    const std::size_t cut = url.find_first_of(L"?#");
    std::wstring_view path = url.substr(0, cut);
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::wstring_view name = slash == std::wstring_view::npos ? path : path.substr(slash + 1);
    std::wstring out;
    std::size_t i = 0;
    while (i < name.size()) {
        if (name[i] != L'%') {
            out.push_back(name[i++]);
            continue;
        }
        const std::size_t run_start = i;
        std::vector<std::uint8_t> bytes;
        while (i + 2 < name.size() && name[i] == L'%' && hex_digit_value(name[i + 1]) >= 0 &&
               hex_digit_value(name[i + 2]) >= 0) {
            bytes.push_back(static_cast<std::uint8_t>(hex_digit_value(name[i + 1]) * 16 +
                                                      hex_digit_value(name[i + 2])));
            i += 3;
        }
        if (bytes.empty()) {
            out.push_back(name[i++]);
        } else if (!decode_utf8_run(bytes, out)) {
            out.append(name.substr(run_start, i - run_start));
        }
    }
    return out;
}

std::optional<std::size_t> next_linear_item(const std::vector<MediaItem>& items,
                                            std::size_t current) noexcept {
    if (current >= items.size() || current + 1 >= items.size()) {
        return std::nullopt;
    }
    return current + 1;
}

std::wstring
item_title(const std::wstring& base, const std::wstring& subtrack, int subtune, int subtune_count) {
    if (!subtrack.empty()) {
        return subtrack;
    }
    if (subtune_count > 1) {
        return base + L" #" + std::to_wstring(subtune);
    }
    return base;
}

bool is_music_name(std::wstring_view path_or_name) {
    return audio_format_family(detect_audio_ext(path_or_name)) != AudioFormatFamily::unknown;
}

bool zip_has_music(const std::vector<ZipEntryInfo>& entries) {
    for (const std::size_t idx : rank_zip_candidates(entries)) {
        if (is_music_name(entries[idx].name)) {
            return true;
        }
    }
    return false;
}

bool has_zip_signature(const std::uint8_t* data, std::size_t size) noexcept {
    return data != nullptr && size >= 4 && data[0] == 'P' && data[1] == 'K' &&
           ((data[2] == 0x03 && data[3] == 0x04) || (data[2] == 0x05 && data[3] == 0x06));
}

std::wstring
content_audio_ext(std::wstring_view path_or_name, const std::uint8_t* head, std::size_t size) {
    return has_zip_signature(head, size) ? std::wstring(L"ZIP") : detect_audio_ext(path_or_name);
}

} // namespace pmnfo
