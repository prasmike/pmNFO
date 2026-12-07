#include "pmnfo/shell/audio_engine.h"

#include "pmnfo/audio_tags.h"
#include "pmnfo/download_policy.h"
#include "pmnfo/file_io.h"
#include "pmnfo/md5.h"
#include "pmnfo/shell/http_download.h"
#include "pmnfo/sid_loop_probe.h"
#include "pmnfo/text_convert.h"
#include "version.h"

// clang-format off
#include <windows.h>
#include <mmsystem.h>
#include <winhttp.h>
// clang-format on

#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_GENERATION
#define MA_NO_ENCODING
#include "gme/gme.h"
#include "libopenmpt/libopenmpt.h"
#include "miniaudio.h"
#include "miniz.h"

extern "C" {
#include "crsid/libcRSID.h"
}

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace pmnfo {

struct ShellAudioEngine::DecoderHandles {
    struct OpenMptDeleter {
        void operator()(openmpt_module* p) const noexcept {
            if (p != nullptr) {
                openmpt_module_destroy(p);
            }
        }
    };
    struct GmeDeleter {
        void operator()(Music_Emu* p) const noexcept {
            if (p != nullptr) {
                gme_delete(p);
            }
        }
    };
    struct MaDeleter {
        void operator()(ma_decoder* p) const noexcept {
            if (p != nullptr) {
                ma_decoder_uninit(p);
                delete p;
            }
        }
    };

    std::unique_ptr<openmpt_module, OpenMptDeleter> openmpt_mod;
    std::unique_ptr<Music_Emu, GmeDeleter> gme_ctx;
    std::unique_ptr<ma_decoder, MaDeleter> ma_dec;
};

namespace {

constexpr std::uint32_t sample_rate = 44100;
constexpr std::size_t block_frames = 1024;
constexpr std::size_t num_buffers = 4;
constexpr std::size_t max_download_bytes = static_cast<std::size_t>(max_track_bytes);

// Text from playlists and module tags: UTF-8 when it is valid UTF-8, otherwise the ANSI code
// page (older playlists and tags), otherwise each byte as one character.
std::wstring utf8_to_wide_str(std::string_view text) {
    if (is_valid_utf8(text)) {
        return utf8_to_wide(text);
    }
    const int needed =
        MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) {
        return std::wstring(text.begin(), text.end());
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), out.data(), needed);
    return out;
}

std::wstring openmpt_meta_wide(openmpt_module* mod, const char* key) {
    if (mod == nullptr || key == nullptr) {
        return {};
    }
    const char* val = openmpt_module_get_metadata(mod, key);
    if (val == nullptr) {
        return {};
    }
    std::wstring out = utf8_to_wide_str(val);
    openmpt_free_string(val);
    return out;
}

std::wstring to_upper_ext(const std::wstring& path_or_name) {
    return detect_audio_ext(path_or_name);
}

bool is_openmpt_ext(const std::wstring& ext) {
    return audio_format_family(ext) == AudioFormatFamily::openmpt;
}

bool is_miniaudio_ext(const std::wstring& ext) {
    return audio_format_family(ext) == AudioFormatFamily::miniaudio;
}

bool is_gme_ext(const std::wstring& ext) {
    return audio_format_family(ext) == AudioFormatFamily::gme;
}

bool is_supported_audio_ext(const std::wstring& ext) {
    return audio_format_family(ext) != AudioFormatFamily::unknown;
}

bool is_remote_url(const std::wstring& path) {
    return is_remote_source(path);
}

std::wstring extract_track_name(const std::wstring& url) {
    std::wstring decoded;
    if (is_remote_source(url)) {
        decoded = display_name_from_url(url);
    } else {
        const std::size_t slash = url.find_last_of(L"\\/");
        decoded = (slash == std::wstring::npos) ? url : url.substr(slash + 1);
    }
    return decoded.empty() ? L"Audio Track" : decoded;
}

std::wstring detect_format_label(const std::wstring& ext) {
    if (is_openmpt_ext(ext)) {
        return L"Tracker Module (." + ext + L")";
    }
    if (ext == L"SID") {
        return L"Commodore 64 SID (.SID)";
    }
    if (is_gme_ext(ext)) {
        return L"Console Chiptune (." + ext + L")";
    }
    if (is_miniaudio_ext(ext)) {
        return L"Digital Audio (." + ext + L")";
    }
    return L"Demoscene Audio";
}

struct WinHttpHandleDeleter {
    void operator()(void* handle) const noexcept {
        if (handle != nullptr) {
            WinHttpCloseHandle(handle);
        }
    }
};
using WinHttpHandle = std::unique_ptr<void, WinHttpHandleDeleter>;

constexpr const wchar_t* remote_disabled_detail = L"Online playback disabled in Settings";
constexpr int max_redirects = 5;
constexpr const wchar_t* download_user_agent =
    PMNFO_WIDE(PMNFO_PRODUCT_NAME) L"/" PMNFO_WIDE(PMNFO_VERSION_STRING);
constexpr DWORD max_retry_after_ms = 5000;

struct DownloadResult {
    bool ok = false;
    bool cancelled = false;
    bool retryable = false;
    DWORD retry_after_ms = 0;
    std::wstring redirect;
    std::wstring error;
};

class CancelCheck {
  public:
    CancelCheck(const std::atomic<std::uint64_t>* gen, std::uint64_t expected) noexcept
        : gen_(gen), expected_(expected) {}
    bool cancelled() const noexcept {
        return gen_ != nullptr && gen_->load() != expected_;
    }

  private:
    const std::atomic<std::uint64_t>* gen_;
    std::uint64_t expected_;
};

std::wstring winhttp_error_text(DWORD err) {
    switch (err) {
    case ERROR_WINHTTP_TIMEOUT:
        return L"Download timeout";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return L"Host name could not be resolved";
    case ERROR_WINHTTP_CANNOT_CONNECT:
        return L"Could not connect to the server";
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return L"Connection reset by the server";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return L"Secure connection (TLS) failed";
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
        return L"Invalid server response (WinHTTP 12152)";
    default:
        return L"Network error (WinHTTP " + std::to_wstring(err) + L")";
    }
}

bool is_retryable_winhttp_error(DWORD err) noexcept {
    return err == ERROR_WINHTTP_TIMEOUT || err == ERROR_WINHTTP_CANNOT_CONNECT ||
           err == ERROR_WINHTTP_CONNECTION_ERROR || err == ERROR_WINHTTP_NAME_NOT_RESOLVED ||
           err == ERROR_WINHTTP_RESEND_REQUEST || err == ERROR_WINHTTP_INVALID_SERVER_RESPONSE;
}

DownloadResult network_failure(const wchar_t* context) {
    const DWORD err = GetLastError();
    DownloadResult r;
    r.retryable = is_retryable_winhttp_error(err);
    r.error = (context != nullptr) ? (std::wstring(context) + L": " + winhttp_error_text(err))
                                   : winhttp_error_text(err);
    return r;
}

std::wstring mib_text(std::uint64_t bytes) {
    return std::to_wstring((bytes + (1024ULL * 1024ULL) - 1ULL) / (1024ULL * 1024ULL)) + L" MiB";
}

std::optional<std::uint64_t> query_content_length(HINTERNET request) {
    std::uint64_t length = 0;
    DWORD size = sizeof(length);
    if (WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &length,
                            &size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE) {
        return std::nullopt;
    }
    return length;
}

std::wstring query_location(HINTERNET request) {
    DWORD bytes = 0;
    WinHttpQueryHeaders(request,
                        WINHTTP_QUERY_LOCATION,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        WINHTTP_NO_OUTPUT_BUFFER,
                        &bytes,
                        WINHTTP_NO_HEADER_INDEX);
    if (bytes <= sizeof(wchar_t)) {
        return {};
    }
    std::wstring loc(bytes / sizeof(wchar_t), L'\0');
    if (WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_LOCATION,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            loc.data(),
                            &bytes,
                            WINHTTP_NO_HEADER_INDEX) == FALSE) {
        return {};
    }
    while (!loc.empty() && loc.back() == L'\0') {
        loc.pop_back();
    }
    return loc;
}

DWORD query_retry_after_ms(HINTERNET request) {
    DWORD seconds = 0;
    DWORD size = sizeof(seconds);
    if (WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &seconds,
                            &size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE) {
        return 0;
    }
    return std::min<DWORD>(seconds * 1000U, max_retry_after_ms);
}

// Reads the response body to its end. Any transport error is a failure: a partial body is
// never reported as success (a truncated ZIP would lose its central directory).
DownloadResult read_body(HINTERNET request,
                         std::optional<std::uint64_t> declared,
                         std::vector<std::uint8_t>& out_bytes,
                         const CancelCheck& cancel) {
    DownloadResult r;
    if (declared.has_value() && *declared > max_download_bytes) {
        r.error = L"File exceeds the 32 MiB limit (" + mib_text(*declared) + L")";
        return r;
    }
    out_bytes.reserve(declared.has_value() ? static_cast<std::size_t>(*declared) : 0U);
    while (true) {
        if (cancel.cancelled()) {
            r.cancelled = true;
            return r;
        }
        DWORD avail = 0;
        if (WinHttpQueryDataAvailable(request, &avail) == FALSE) {
            return network_failure(L"Download interrupted");
        }
        if (avail == 0) {
            break; // end of the response body
        }
        if (out_bytes.size() + avail > max_download_bytes) {
            r.error = L"File exceeds the 32 MiB limit";
            return r;
        }
        const std::size_t old_size = out_bytes.size();
        out_bytes.resize(old_size + avail);
        DWORD read_now = 0;
        if (WinHttpReadData(request, out_bytes.data() + old_size, avail, &read_now) == FALSE) {
            out_bytes.resize(old_size);
            return network_failure(L"Download interrupted");
        }
        out_bytes.resize(old_size + read_now);
        if (read_now == 0) {
            break;
        }
    }
    if (!is_body_complete(out_bytes.size(), declared)) {
        r.retryable = true;
        r.error = L"Incomplete download (" + std::to_wstring(out_bytes.size()) + L" of " +
                  std::to_wstring(declared.value_or(0)) + L" bytes)";
        return r;
    }
    if (out_bytes.empty()) {
        r.error = L"Server returned an empty file";
        return r;
    }
    r.ok = true;
    return r;
}

DownloadResult evaluate_response(HINTERNET request,
                                 const std::wstring& url,
                                 std::vector<std::uint8_t>& out_bytes,
                                 const CancelCheck& cancel) {
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &status,
                            &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE) {
        return network_failure(L"Invalid server response");
    }
    DownloadResult r;
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        r.redirect = resolve_redirect(url, query_location(request));
        if (r.redirect.empty()) {
            r.error = http_status_text(status) + L" without a usable redirect target";
        }
        return r;
    }
    if (status != 200) {
        r.error = http_status_text(status);
        r.retryable = is_retryable_http_status(status);
        r.retry_after_ms = query_retry_after_ms(request);
        return r;
    }
    return read_body(request, query_content_length(request), out_bytes, cancel);
}

// fresh_connection: used for retries; keep-alive is disabled so a stale pooled socket that
// the server already closed (a common cause of WinHTTP 12152) is not reused.
DownloadResult download_once(HINTERNET session,
                             const std::wstring& url,
                             bool fresh_connection,
                             std::vector<std::uint8_t>& out_bytes,
                             const CancelCheck& cancel) {
    out_bytes.clear();
    DownloadResult r;
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    std::array<wchar_t, 512> host = {};
    std::array<wchar_t, 2048> path = {};
    uc.lpszHostName = host.data();
    uc.dwHostNameLength = static_cast<DWORD>(host.size());
    uc.lpszUrlPath = path.data();
    uc.dwUrlPathLength = static_cast<DWORD>(path.size());
    if (WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc) == FALSE) {
        r.error = L"Invalid URL";
        return r;
    }
    const WinHttpHandle connect(WinHttpConnect(session, host.data(), uc.nPort, 0));
    if (!connect) {
        return network_failure(nullptr);
    }
    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const WinHttpHandle request(WinHttpOpenRequest(connect.get(),
                                                   L"GET",
                                                   path.data(),
                                                   nullptr,
                                                   WINHTTP_NO_REFERER,
                                                   WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   flags));
    if (!request) {
        return network_failure(nullptr);
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(
        request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));
    if (fresh_connection) {
        DWORD disabled = WINHTTP_DISABLE_KEEP_ALIVE;
        WinHttpSetOption(
            request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled));
    }
    if (cancel.cancelled()) {
        r.cancelled = true;
        return r;
    }
    if (WinHttpSendRequest(
            request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ==
            FALSE ||
        WinHttpReceiveResponse(request.get(), nullptr) == FALSE) {
        return network_failure(nullptr);
    }
    return evaluate_response(request.get(), url, out_bytes, cancel);
}

WinHttpHandle open_download_session() {
    WinHttpHandle session(WinHttpOpen(download_user_agent,
                                      WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME,
                                      WINHTTP_NO_PROXY_BYPASS,
                                      0));
    if (session) {
        // resolve / connect / send / per-read receive timeouts
        WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    }
    return session;
}

// Sleeps in short slices so a superseded track request aborts the wait promptly.
bool sleep_unless_cancelled(DWORD total_ms, const CancelCheck& cancel) {
    constexpr DWORD slice_ms = 50;
    for (DWORD waited = 0; waited < total_ms; waited += slice_ms) {
        if (cancel.cancelled()) {
            return false;
        }
        Sleep(slice_ms);
    }
    return !cancel.cancelled();
}

// Tries the candidate URLs of `url` (download_policy.h). Every attempt starts again from its
// candidate URL, so a redirect to a regional mirror that is down is resolved anew instead of
// being retried.
bool download_url_to_memory(const std::wstring& url,
                            std::vector<std::uint8_t>& out_bytes,
                            std::wstring& error,
                            const std::atomic<std::uint64_t>* cancel_gen = nullptr,
                            std::uint64_t expected_gen = 0) {
    out_bytes.clear();
    const CancelCheck cancel(cancel_gen, expected_gen);
    WinHttpHandle session = open_download_session();
    if (!session) {
        error = network_failure(L"Could not initialize networking").error;
        return false;
    }

    const std::vector<std::wstring> candidates = download_candidates(url);
    const int attempts = download_attempt_count(candidates.size());
    int attempt = 1;
    std::wstring current = download_candidate_for_attempt(candidates, attempt);
    int redirects = 0;
    while (true) {
        const DownloadResult r =
            download_once(session.get(), current, attempt > 1, out_bytes, cancel);
        if (r.ok) {
            return true;
        }
        out_bytes.clear();
        if (r.cancelled || cancel.cancelled()) {
            error = L"Download cancelled";
            return false;
        }
        if (!r.redirect.empty()) {
            if (++redirects > max_redirects) {
                error = L"Too many redirects";
                return false;
            }
            current = r.redirect;
            continue;
        }
        if (r.retryable && attempt < attempts) {
            const std::wstring& next = download_candidate_for_attempt(candidates, attempt + 1);
            const bool same_url = next == download_candidate_for_attempt(candidates, attempt);
            const DWORD delay = download_retry_delay_ms(attempt, r.retry_after_ms, same_url);
            ++attempt;
            if (!sleep_unless_cancelled(delay, cancel)) {
                error = L"Download cancelled";
                return false;
            }
            // A new session drops the connection pool, so the retry opens a new socket.
            session = open_download_session();
            if (!session) {
                error = network_failure(L"Could not initialize networking").error;
                return false;
            }
            current = next;
            redirects = 0;
            continue;
        }
        error = r.error;
        if (r.retryable) {
            error += L" (after " + std::to_wstring(attempt) + L" attempts)";
        }
        return false;
    }
}

bool load_source_bytes(const std::wstring& path_or_url,
                       std::vector<std::uint8_t>& out_bytes,
                       std::wstring& error,
                       const std::atomic<std::uint64_t>* cancel_gen = nullptr,
                       std::uint64_t expected_gen = 0) {
    if (is_remote_url(path_or_url)) {
        return download_url_to_memory(path_or_url, out_bytes, error, cancel_gen, expected_gen);
    }
    FileReadResult res = read_file(path_or_url, max_download_bytes);
    if (!res.ok || res.bytes.empty()) {
        error = file_exists(path_or_url) ? L"File is empty, unreadable or larger than 32 MiB"
                                         : L"File not found";
        return false;
    }
    out_bytes = std::move(res.bytes);
    return true;
}

bool has_gzip_magic(const std::vector<std::uint8_t>& data) noexcept {
    return data.size() > 18 && data[0] == 0x1F && data[1] == 0x8B && data[2] == 0x08;
}

// Local file header or end-of-central-directory (empty archive) signature.
bool has_zip_magic(const std::vector<std::uint8_t>& data) noexcept {
    return has_zip_signature(data.data(), data.size());
}

// Audio extension of a playlist path: for a local file the ZIP header comes before the name
// rules (a ZIP named "mp3.zip" is not an MP3); web sources go by their name.
std::wstring local_audio_ext(const std::wstring& path) {
    if (is_remote_source(path)) {
        return detect_audio_ext(path);
    }
    std::array<std::uint8_t, 4> head{};
    std::size_t got = 0;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(_wfopen(path.c_str(), L"rb"),
                                                               &std::fclose);
    if (file) {
        got = std::fread(head.data(), 1, head.size(), file.get());
    }
    return content_audio_ext(path, head.data(), got);
}

// Offset of the raw deflate payload of a gzip member (RFC 1952), or 0 when malformed.
std::size_t gzip_payload_offset(const std::vector<std::uint8_t>& in) noexcept {
    std::size_t pos = 10;
    const std::uint8_t flags = in[3];
    if ((flags & 0x04) != 0) {
        if (pos + 2 > in.size()) {
            return 0;
        }
        pos += 2 + static_cast<std::size_t>(in[pos] | (in[pos + 1] << 8));
    }
    for (const std::uint8_t zero_terminated_flag : {std::uint8_t{0x08}, std::uint8_t{0x10}}) {
        if ((flags & zero_terminated_flag) != 0) {
            while (pos < in.size() && in[pos] != 0) {
                ++pos;
            }
            ++pos;
        }
    }
    if ((flags & 0x02) != 0) {
        pos += 2;
    }
    return (pos + 8 < in.size()) ? pos : 0;
}

struct InflateStreamDeleter {
    void operator()(mz_stream* stream) const noexcept {
        mz_inflateEnd(stream);
    }
};

// Inflates a gzip member with a hard output cap so a hostile file cannot exhaust memory.
bool gunzip_bounded(const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out) {
    if (!has_gzip_magic(in) || in.size() > max_download_bytes) {
        return false;
    }
    const std::size_t pos = gzip_payload_offset(in);
    if (pos == 0) {
        return false;
    }
    mz_stream stream = {};
    if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
        return false;
    }
    const std::unique_ptr<mz_stream, InflateStreamDeleter> guard(&stream);
    stream.next_in = in.data() + pos;
    stream.avail_in = static_cast<unsigned int>(in.size() - pos - 8);

    std::vector<std::uint8_t> result;
    std::vector<std::uint8_t> chunk(64U * 1024U);
    while (true) {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<unsigned int>(chunk.size());
        const int rc = mz_inflate(&stream, MZ_NO_FLUSH);
        const std::size_t produced = chunk.size() - stream.avail_out;
        if (result.size() + produced > max_download_bytes) {
            return false;
        }
        result.insert(
            result.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
        if (rc == MZ_STREAM_END) {
            break;
        }
        if (rc != MZ_OK || (produced == 0 && stream.avail_in == 0)) {
            return false;
        }
    }
    if (result.empty()) {
        return false;
    }
    out = std::move(result);
    return true;
}

struct ZipReader {
    mz_zip_archive archive = {};
    bool open = false;

    ZipReader() = default;
    ZipReader(const ZipReader&) = delete;
    ZipReader& operator=(const ZipReader&) = delete;
    ~ZipReader() {
        if (open) {
            mz_zip_reader_end(&archive);
        }
    }
};

std::vector<ZipEntryInfo> list_zip_entries(mz_zip_archive& zip) {
    std::vector<ZipEntryInfo> entries;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    entries.reserve(count);
    for (mz_uint i = 0; i < count; ++i) {
        ZipEntryInfo info;
        mz_zip_archive_file_stat st = {};
        if (mz_zip_reader_file_stat(&zip, i, &st) != MZ_FALSE) {
            info.name = utf8_to_wide_str(st.m_filename);
            info.uncompressed_size = static_cast<std::uint64_t>(st.m_uncomp_size);
            info.is_directory = (mz_zip_reader_is_file_a_directory(&zip, i) != MZ_FALSE);
        } else {
            info.is_directory = true; // unreadable entry: rank_zip_candidates drops it
        }
        entries.push_back(std::move(info));
    }
    return entries;
}

bool extract_zip_entry(mz_zip_archive& zip,
                       std::size_t index,
                       std::uint64_t size,
                       std::vector<std::uint8_t>& out) {
    if (size == 0 || size > max_track_bytes) {
        return false;
    }
    out.assign(static_cast<std::size_t>(size), 0);
    if (mz_zip_reader_extract_to_mem(
            &zip, static_cast<mz_uint>(index), out.data(), out.size(), 0) == MZ_FALSE) {
        out.clear();
        return false;
    }
    return true;
}

// Content sniffing for archive members whose name carries no known extension.
std::wstring sniff_audio_ext(const std::vector<std::uint8_t>& bytes, const std::wstring& ext) {
    if (is_supported_audio_ext(ext) || bytes.size() < 4) {
        return ext;
    }
    if ((bytes[0] == 'P' || bytes[0] == 'R') && bytes[1] == 'S' && bytes[2] == 'I' &&
        bytes[3] == 'D') {
        return L"SID";
    }
    const char* gme_type = gme_identify_header(bytes.data());
    if (gme_type != nullptr && gme_type[0] != '\0') {
        return utf8_to_wide_str(gme_type);
    }
    return ext;
}

std::wstring extract_parent_dir(const std::wstring& path) {
    if (is_remote_url(path)) {
        return {};
    }
    const std::size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"" : path.substr(0, pos + 1);
}

} // namespace

bool http_download(const std::wstring& url,
                   std::vector<std::uint8_t>& out,
                   std::wstring& error,
                   const std::atomic<std::uint64_t>* cancel_gen,
                   std::uint64_t expected_gen) {
    return download_url_to_memory(url, out, error, cancel_gen, expected_gen);
}

namespace {

// MinGW's std::random_device may be deterministic, so the performance counter is mixed in.
std::uint32_t shuffle_seed() {
    LARGE_INTEGER counter = {};
    QueryPerformanceCounter(&counter);
    std::random_device device;
    return device() ^ static_cast<std::uint32_t>(counter.QuadPart) ^
           static_cast<std::uint32_t>(static_cast<std::uint64_t>(counter.QuadPart) >> 32U);
}

} // namespace

ShellAudioEngine::ShellAudioEngine() : decoders_(std::make_unique<DecoderHandles>()) {
    shuffle_rng_.seed(shuffle_seed());
}

ShellAudioEngine::~ShellAudioEngine() {
    load_gen_.fetch_add(1);
    stop_probe_thread();
    stop_playlist_thread();
    stop_loader_thread();
    stop_waveout_thread();
    std::lock_guard<std::mutex> lock(mutex_);
    free_active_decoder();
}

void ShellAudioEngine::free_active_decoder() noexcept {
    if (decoders_) {
        decoders_->openmpt_mod.reset();
        decoders_->gme_ctx.reset();
        decoders_->ma_dec.reset();
    }
    active_decoder_ = ActiveDecoder::none;
    track_bytes_.clear();
    track_bytes_.shrink_to_fit();
    played_frames_.store(0);
    duration_sec_.store(0);
    track_finished_.store(false);
}

void ShellAudioEngine::reload_playlist(const Settings& settings, bool allow_remote_fetch) {
    load_gen_.fetch_add(1);
    loading_.store(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        playlist_.clear();
        loaded_playlist_key_.clear();
        pending_playlist_key_.clear();
        current_track_idx_ = 0;
    }
    playlist_gen_.fetch_add(1); // discard the result of a load that is still running
    playlist_loading_.store(false);
    request_playlist(settings, allow_remote_fetch);
}

void ShellAudioEngine::probe_sid_db_duration(PlaylistEntryInfo& entry,
                                             const std::vector<std::uint8_t>& bytes) const {
    const std::shared_ptr<const SidLengthDb> db = sid_length_db();
    const std::optional<SidHeaderInfo> hdr = parse_sid_header(bytes.data(), bytes.size());
    if (!db || !hdr.has_value()) {
        return;
    }
    const std::optional<std::uint32_t> ms =
        db->lookup(md5(bytes.data(), bytes.size()), static_cast<std::size_t>(hdr->start_song));
    if (ms.has_value()) {
        entry.duration_sec = static_cast<int>((*ms + 999U) / 1000U);
    }
}

namespace {

// A ByteSource over a local file, read in the parts the tag parsers ask for.
class FileSource final : public ByteSource {
  public:
    explicit FileSource(const std::wstring& path) : file_(_wfopen(path.c_str(), L"rb")) {
        if (file_ && _fseeki64(file_.get(), 0, SEEK_END) == 0) {
            const __int64 end = _ftelli64(file_.get());
            size_ = end > 0 ? static_cast<std::uint64_t>(end) : 0;
        }
    }
    std::uint64_t size() const noexcept override {
        return size_;
    }
    bool read(std::uint64_t offset, std::size_t n, std::vector<std::uint8_t>& out) const override {
        if (!file_ || offset > size_ || n > size_ - offset ||
            _fseeki64(file_.get(), static_cast<__int64>(offset), SEEK_SET) != 0) {
            return false;
        }
        out.resize(n);
        return n == 0 || std::fread(out.data(), 1, n, file_.get()) == n;
    }

  private:
    struct FileCloser {
        void operator()(std::FILE* f) const noexcept {
            std::fclose(f);
        }
    };
    std::unique_ptr<std::FILE, FileCloser> file_;
    std::uint64_t size_ = 0;
};

// Track fields from the tags of a digital audio file: the tag title or else `fallback_title`,
// the tag artist (empty without one), the album and the stream line.
void apply_audio_tags(TrackMetadata& track,
                      const AudioTags& tags,
                      const std::wstring& fallback_title,
                      const std::wstring& ext) {
    track.title = tags.title.empty() ? fallback_title : tags.title;
    track.artist = tags.artist;
    track.album = tags.album;
    const std::wstring line = format_line(tags.stream);
    track.format = line.empty() ? detect_format_label(ext) : line;
}

} // namespace

// MP3, OGG, FLAC and WAV: tags and, when the header states it, the length without decoding;
// only files whose header gives no length are measured by a decoder.
void ShellAudioEngine::probe_digital_entry(PlaylistEntryInfo& entry,
                                           const std::wstring& ext) const {
    const AudioTags tags = read_audio_tags(FileSource(entry.path), ext);
    if (!tags.title.empty()) {
        entry.display_title = tags.title;
    }
    if (!tags.artist.empty()) {
        entry.artist = tags.artist;
    }
    if (tags.stream.duration_ms > 0) {
        // Whole seconds, cut like the decoder's length, so the list and playback agree.
        entry.duration_sec = static_cast<int>(tags.stream.duration_ms / 1000U);
        entry.metadata_loaded = true;
        return;
    }
    ma_decoder dec = {};
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, 2, sample_rate);
    FileReadResult res; // OGG: memory init, so stb_vorbis reports the exact length
    const bool ok =
        ext == L"OGG"
            ? ((res = read_file(entry.path, max_download_bytes)).ok && !res.bytes.empty() &&
               ma_decoder_init_memory(res.bytes.data(), res.bytes.size(), &cfg, &dec) == MA_SUCCESS)
            : ma_decoder_init_file_w(entry.path.c_str(), &cfg, &dec) == MA_SUCCESS;
    if (!ok) {
        return;
    }
    ma_uint64 frames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &frames) == MA_SUCCESS) {
        entry.duration_sec = static_cast<int>(frames / sample_rate);
    }
    ma_decoder_uninit(&dec);
    entry.metadata_loaded = true;
}

void ShellAudioEngine::probe_local_entry_metadata(PlaylistEntryInfo& entry) const {
    if (entry.is_remote || entry.metadata_loaded) {
        return;
    }
    const std::wstring ext = local_audio_ext(entry.path);
    if (is_miniaudio_ext(ext)) {
        probe_digital_entry(entry, ext);
    } else if (is_openmpt_ext(ext)) {
        FileReadResult res = read_file(entry.path, max_download_bytes);
        if (res.ok && !res.bytes.empty()) {
            openmpt_module* mod = openmpt_module_create_from_memory2(res.bytes.data(),
                                                                     res.bytes.size(),
                                                                     openmpt_log_func_silent,
                                                                     nullptr,
                                                                     nullptr,
                                                                     nullptr,
                                                                     nullptr,
                                                                     nullptr,
                                                                     nullptr);
            if (mod != nullptr) {
                const std::wstring t = openmpt_meta_wide(mod, "title");
                const std::wstring a = openmpt_meta_wide(mod, "artist");
                const std::wstring tl = openmpt_meta_wide(mod, "type_long");
                if (!t.empty()) {
                    entry.display_title = t;
                }
                if (!a.empty()) {
                    entry.artist = a;
                } else if (!tl.empty()) {
                    entry.artist = tl;
                }
                const double dur = openmpt_module_get_duration_seconds(mod);
                if (dur > 0.0) {
                    entry.duration_sec = static_cast<int>(std::round(dur));
                }
                openmpt_module_destroy(mod);
                entry.metadata_loaded = true;
            }
        }
    } else if (ext == L"SID") {
        // Whole file: read_file rejects files above the limit, and the MD5 needs every byte.
        constexpr std::size_t max_sid_file_bytes = 1024U * 1024U; // real SIDs stay below 64 KiB
        const FileReadResult res = read_file(entry.path, max_sid_file_bytes);
        if (res.ok && res.bytes.size() >= 0x76 && (res.bytes[0] == 'P' || res.bytes[0] == 'R') &&
            res.bytes[1] == 'S' && res.bytes[2] == 'I' && res.bytes[3] == 'D') {
            // PSID header fields are 32-byte, NUL-padded (not necessarily NUL-terminated).
            const auto* title_ptr = reinterpret_cast<const char*>(res.bytes.data() + 0x16);
            const auto* author_ptr = reinterpret_cast<const char*>(res.bytes.data() + 0x36);
            // PSID texts are ISO-8859-1 (UTF-8 in some newer files), never the system code page.
            const std::wstring title = decode_legacy_text(
                reinterpret_cast<const std::uint8_t*>(title_ptr), strnlen(title_ptr, 32));
            const std::wstring author = decode_legacy_text(
                reinterpret_cast<const std::uint8_t*>(author_ptr), strnlen(author_ptr, 32));
            if (!title.empty()) {
                entry.display_title = title;
            }
            if (!author.empty()) {
                entry.artist = author;
            }
            entry.duration_sec = 180;
            probe_sid_db_duration(entry, res.bytes);
            entry.metadata_loaded = true;
        }
    } else if (is_gme_ext(ext)) {
        FileReadResult res = read_file(entry.path, max_download_bytes);
        if (res.ok && !res.bytes.empty()) {
            Music_Emu* emu = nullptr;
            if (gme_open_data(
                    res.bytes.data(), static_cast<long>(res.bytes.size()), &emu, gme_info_only) ==
                    nullptr &&
                emu != nullptr) {
                gme_info_t* info = nullptr;
                if (gme_track_info(emu, &info, 0) == nullptr && info != nullptr) {
                    if (info->song != nullptr && info->song[0] != '\0') {
                        entry.display_title = utf8_to_wide_str(info->song);
                    } else if (info->game != nullptr && info->game[0] != '\0') {
                        entry.display_title = utf8_to_wide_str(info->game);
                    }
                    if (info->author != nullptr && info->author[0] != '\0') {
                        entry.artist = utf8_to_wide_str(info->author);
                    }
                    entry.duration_sec = (info->play_length > 0) ? (info->play_length / 1000) : 150;
                    gme_free_info(info);
                    entry.metadata_loaded = true;
                }
                gme_delete(emu);
            }
        }
    }
}

void ShellAudioEngine::ensure_playlist_loaded(const Settings& settings) {
    request_playlist(settings, false);
}

void ShellAudioEngine::request_playlist(const Settings& settings, bool allow_remote_fetch) {
    const std::wstring target = (settings.playlist_source == PlaylistSource::online_url)
                                    ? settings.online_playlist_url
                                    : settings.local_playlist_path;
    const std::wstring key =
        std::to_wstring(static_cast<int>(settings.playlist_source)) + L":" + target;

    std::lock_guard<std::mutex> lock(mutex_);
    if (loaded_playlist_key_ == key || pending_playlist_key_ == key) {
        return;
    }
    if (is_remote_url(target) && !allow_remote_fetch && !remote_fetch_allowed_.load()) {
        // No consent for this network fetch yet: keep the playlist empty and retry later.
        playlist_.clear();
        loaded_playlist_key_.clear();
        return;
    }
    // A track of the previous playlist that is still loading must not write into this one.
    load_gen_.fetch_add(1);
    loading_.store(false);
    playlist_.clear();
    playlist_error_.clear();
    pending_playlist_key_ = key;
    playlist_loading_.store(true);
    const std::uint64_t gen = playlist_gen_.fetch_add(1) + 1;
    {
        std::lock_guard<std::mutex> job_lock(playlist_job_mutex_);
        start_playlist_thread();
        playlist_job_ = {gen, key, target, true};
    }
    playlist_cv_.notify_one();
}

void ShellAudioEngine::add_playlist_entry(std::vector<PlaylistEntryInfo>& entries,
                                          const std::wstring& path) const {
    PlaylistEntryInfo info;
    info.path = path;
    info.display_title = extract_track_name(path);
    info.is_remote = is_remote_url(path);
    // Tags and lengths are probed after the playlist is shown (probe_playlist_metadata).
    info.source_title = info.display_title;
    entries.push_back(std::move(info));
}

// Runs on the playlist thread and never touches shared engine state.
ShellAudioEngine::PlaylistBuild ShellAudioEngine::build_playlist(const std::wstring& target,
                                                                 std::uint64_t generation) const {
    PlaylistBuild out;
    if (target.empty()) {
        return out;
    }
    const std::wstring ext = to_upper_ext(target);
    if (is_supported_audio_ext(ext) || ext == L"ZIP") {
        add_playlist_entry(out.entries, target);
        return out;
    }
    std::vector<std::uint8_t> raw;
    if (!load_source_bytes(target, raw, out.error, &playlist_gen_, generation)) {
        return out;
    }
    const std::wstring base_dir = extract_parent_dir(target);
    const bool online_list = is_remote_url(target);
    std::size_t start_off = 0;
    if (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        start_off = 3; // Strip UTF-8 BOM
    }
    std::istringstream iss(
        std::string(raw.begin() + static_cast<std::ptrdiff_t>(start_off), raw.end()));
    std::string line;
    while (std::getline(iss, line) && playlist_gen_.load() == generation) {
        const std::optional<std::string> item = parse_playlist_line(line);
        if (!item.has_value()) {
            continue;
        }
        std::wstring wline = utf8_to_wide_str(*item);
        if (online_list && !accept_online_playlist_entry(wline)) {
            continue; // a web playlist may never open local files or network shares
        }
        if (!base_dir.empty() && !is_remote_url(wline) && wline.find(L':') == std::wstring::npos &&
            wline.front() != L'\\' && file_exists(base_dir + wline)) {
            wline = base_dir + wline;
        }
        add_playlist_entry(out.entries, wline);
    }
    return out;
}

void ShellAudioEngine::start_playlist_thread() {
    if (!playlist_thread_.joinable()) {
        playlist_shutdown_ = false;
        playlist_thread_ = std::thread(&ShellAudioEngine::playlist_loop, this);
    }
}

void ShellAudioEngine::stop_playlist_thread() {
    if (!playlist_thread_.joinable()) {
        return;
    }
    playlist_gen_.fetch_add(1); // aborts a running download
    {
        std::lock_guard<std::mutex> lock(playlist_job_mutex_);
        playlist_shutdown_ = true;
        playlist_job_.valid = false;
    }
    playlist_cv_.notify_all();
    playlist_thread_.join();
}

void ShellAudioEngine::playlist_loop() {
    while (true) {
        PlaylistJob job;
        {
            std::unique_lock<std::mutex> lock(playlist_job_mutex_);
            playlist_cv_.wait(lock, [&]() { return playlist_shutdown_ || playlist_job_.valid; });
            if (playlist_shutdown_) {
                return;
            }
            job = playlist_job_;
            playlist_job_.valid = false;
        }
        if (job.refresh_sid_only) {
            refresh_sid_durations(job.generation);
            continue;
        }
        PlaylistBuild built = build_playlist(job.target, job.generation);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (job.generation != playlist_gen_.load()) {
                continue; // superseded by a newer request
            }
            playlist_ = std::move(built.entries);
            playlist_error_ = std::move(built.error);
            loaded_playlist_key_ = job.key;
            pending_playlist_key_.clear();
            if (current_track_idx_ >= playlist_.size()) {
                current_track_idx_ = 0;
            }
        }
        playlist_probing_.store(true); // before "ready", so no one sees a finished probe
        playlist_loading_.store(false);
        playlist_ready_.store(true);
        probe_playlist_metadata(job.generation);
    }
}

// Path of entry `index` when it still needs probing (local, not loaded yet); empty otherwise.
// `done` is set when the playlist was replaced or has no entry `index`.
std::wstring
ShellAudioEngine::entry_to_probe(std::size_t index, std::uint64_t generation, bool& done) const {
    std::lock_guard<std::mutex> lock(mutex_);
    done = playlist_gen_.load() != generation || index >= playlist_.size();
    if (done || playlist_[index].is_remote || playlist_[index].metadata_loaded) {
        return {};
    }
    return playlist_[index].path;
}

bool ShellAudioEngine::playlist_job_waiting() {
    std::lock_guard<std::mutex> lock(playlist_job_mutex_);
    return playlist_shutdown_ || playlist_job_.valid;
}

// Runs on the playlist thread after the playlist is published: probes tags and lengths entry by
// entry without holding the engine lock, and applies each result only if the playlist is still
// the same and the entry has not been loaded for playback meanwhile (its metadata is newer).
void ShellAudioEngine::probe_playlist_metadata(std::uint64_t generation) {
    auto last_notice = std::chrono::steady_clock::now();
    for (std::size_t i = 0;; ++i) {
        bool done = false;
        const std::wstring path = entry_to_probe(i, generation, done);
        if (done || playlist_job_waiting()) {
            break;
        }
        if (path.empty()) {
            continue;
        }
        PlaylistEntryInfo probed;
        probed.path = path;
        probed.display_title = extract_track_name(path);
        probe_local_entry_metadata(probed);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (playlist_gen_.load() != generation) {
                break;
            }
            if (i < playlist_.size() && playlist_[i].path == path &&
                !playlist_[i].metadata_loaded) {
                PlaylistEntryInfo& e = playlist_[i];
                e.display_title = probed.display_title;
                e.source_title = probed.display_title;
                e.artist = probed.artist;
                e.duration_sec = probed.duration_sec;
                e.metadata_loaded = probed.metadata_loaded;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_notice > std::chrono::milliseconds(100)) { // refresh the list in batches
            metadata_dirty_.store(true);
            last_notice = now;
        }
    }
    metadata_dirty_.store(true);
    playlist_probing_.store(false);
}

// A local MP3/WAV/FLAC stream opened and measured without the engine lock.
struct ShellAudioEngine::PreparedStream {
    std::unique_ptr<ma_decoder, DecoderHandles::MaDeleter> decoder;
    AudioTags tags;
    int duration_sec = 0;
};

// Opens the decoder and reads the tags and the length. Runs without the engine lock: the length
// of an MP3 without a Xing header is otherwise found by reading the whole file. The header's
// length is used when it states one.
std::unique_ptr<ShellAudioEngine::PreparedStream>
ShellAudioEngine::prepare_local_stream(const std::wstring& local_path, const std::wstring& ext) {
    // Plain ownership until ma_decoder_init succeeds; only then does uninit apply.
    auto raw = std::make_unique<ma_decoder>();
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, 2, sample_rate);
    if (ma_decoder_init_file_w(local_path.c_str(), &cfg, raw.get()) != MA_SUCCESS) {
        return nullptr;
    }
    auto prepared = std::make_unique<PreparedStream>();
    prepared->decoder.reset(raw.release());
    prepared->tags = read_audio_tags(FileSource(local_path), ext);
    if (prepared->tags.stream.duration_ms > 0) {
        prepared->duration_sec = static_cast<int>(prepared->tags.stream.duration_ms / 1000U);
    } else {
        ma_uint64 total_frames = 0;
        ma_decoder_get_length_in_pcm_frames(prepared->decoder.get(), &total_frames);
        prepared->duration_sec = static_cast<int>(total_frames / sample_rate);
    }
    return prepared;
}

// Installs a prepared stream as the active decoder; the caller holds the engine lock.
void ShellAudioEngine::install_local_stream_locked(PreparedStream& prepared,
                                                   const std::wstring& local_path,
                                                   const std::wstring& ext) {
    free_active_decoder();
    decoders_->ma_dec = std::move(prepared.decoder);
    active_decoder_ = ActiveDecoder::miniaudio;
    apply_audio_tags(track_, prepared.tags, extract_track_name(local_path), ext);
    track_.source_url = local_path;
    track_.archive_member.clear();
    track_.duration_sec = prepared.duration_sec;
    duration_sec_.store(track_.duration_sec);
}

// subtune: 1-based SID subtune / GME track; 0 selects the file's default.
namespace {

// The file stores a length for this track (play_length is otherwise GME's 150 s default).
bool gme_info_has_length(const gme_info_t& info) noexcept {
    return info.length > 0 || info.intro_length > 0 || info.loop_length > 0;
}

} // namespace

bool ShellAudioEngine::init_decoder_from_memory(const std::vector<std::uint8_t>& bytes,
                                                const std::wstring& ext,
                                                const std::wstring& display_source,
                                                const std::wstring& title_hint,
                                                int subtune) {
    free_active_decoder();
    subtrack_title_.clear();
    track_.album.clear();
    sid_fade_start_ms_ = 0;
    if (bytes.empty() || !decoders_) {
        return false;
    }

    bool opened = false;
    if (is_openmpt_ext(ext)) {
        opened = open_openmpt_decoder(bytes, ext, display_source, title_hint);
    } else if (ext == L"SID") {
        opened = open_sid_decoder(bytes, display_source, title_hint, subtune);
    } else if (is_gme_ext(ext)) {
        opened = open_gme_decoder(bytes, ext, display_source, title_hint, subtune);
    } else if (is_miniaudio_ext(ext)) {
        opened = open_miniaudio_decoder(bytes, ext, display_source, title_hint);
    } else {
        // Unknown extension: libopenmpt probes the data.
        opened = open_openmpt_decoder(bytes, ext, display_source, title_hint);
    }
    if (opened) {
        return true;
    }

    track_bytes_.clear();
    track_bytes_.shrink_to_fit();
    return false;
}

// Tracker modules through libopenmpt (also the probe for unknown extensions).
bool ShellAudioEngine::open_openmpt_decoder(const std::vector<std::uint8_t>& bytes,
                                            const std::wstring& ext,
                                            const std::wstring& display_source,
                                            const std::wstring& title_hint) {
    openmpt_module* mod = openmpt_module_create_from_memory2(bytes.data(),
                                                             bytes.size(),
                                                             openmpt_log_func_silent,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr);
    if (mod == nullptr) {
        return false;
    }
    openmpt_module_set_repeat_count(mod, 0);
    decoders_->openmpt_mod.reset(mod);
    active_decoder_ = ActiveDecoder::openmpt;
    const std::wstring m_title = openmpt_meta_wide(mod, "title");
    const std::wstring m_artist = openmpt_meta_wide(mod, "artist");
    const std::wstring m_type = openmpt_meta_wide(mod, "type_long");
    track_.title = !m_title.empty() ? m_title : title_hint;
    track_.artist = !m_artist.empty() ? m_artist : (!m_type.empty() ? m_type : L"OpenMPT");
    track_.format = !m_type.empty() ? m_type : detect_format_label(ext);
    track_.source_url = display_source;
    track_.archive_member.clear();
    const double dur = openmpt_module_get_duration_seconds(mod);
    track_.duration_sec = (dur > 0.0) ? static_cast<int>(std::round(dur)) : 180;
    duration_sec_.store(track_.duration_sec);
    return true;
}

// C64 SID tunes through cRSID; `subtune` 0 starts the default subtune.
bool ShellAudioEngine::open_sid_decoder(const std::vector<std::uint8_t>& bytes,
                                        const std::wstring& display_source,
                                        const std::wstring& title_hint,
                                        int subtune) {
    if (!crsid_ready_) {
        cRSID_init(static_cast<unsigned short>(sample_rate),
                   static_cast<unsigned short>(block_frames));
        crsid_ready_ = true;
    }
    track_bytes_ = bytes;
    cRSID_SIDheader* hdr =
        cRSID_processSIDfileData(track_bytes_.data(), static_cast<int>(track_bytes_.size()));
    if (hdr != nullptr) {
        const int tune =
            (subtune > 0) ? subtune : (hdr->DefaultSubtune > 0 ? hdr->DefaultSubtune : 1);
        cRSID_initSIDtune(hdr, static_cast<char>(tune));
        current_subtune_ = tune;
        active_decoder_ = ActiveDecoder::sid;
        track_.title = (hdr->Title[0] != '\0') ? utf8_to_wide_str(hdr->Title) : title_hint;
        track_.artist = (hdr->Author[0] != '\0') ? utf8_to_wide_str(hdr->Author) : L"C64 Artist";
        track_.format = L"Commodore 64 SID (.SID)";
        track_.source_url = display_source;
        track_.archive_member.clear();
        track_.duration_sec = 180;
        duration_sec_.store(track_.duration_sec);
        return true;
    }
    return false;
}

// Console chiptunes through Game Music Emu, with the track information of the subtrack.
bool ShellAudioEngine::open_gme_decoder(const std::vector<std::uint8_t>& bytes,
                                        const std::wstring& ext,
                                        const std::wstring& display_source,
                                        const std::wstring& title_hint,
                                        int subtune) {
    Music_Emu* emu = nullptr;
    if (gme_open_data(
            bytes.data(), static_cast<long>(bytes.size()), &emu, static_cast<int>(sample_rate)) ==
            nullptr &&
        emu != nullptr) {
        const int track = (subtune > 0 && subtune <= gme_track_count(emu)) ? subtune - 1 : 0;
        gme_start_track(emu, track);
        decoders_->gme_ctx.reset(emu);
        active_decoder_ = ActiveDecoder::gme;
        gme_info_t* info = nullptr;
        track_.duration_sec = 150;
        if (gme_track_info(emu, &info, track) == nullptr && info != nullptr) {
            track_.title = (info->game != nullptr && info->game[0] != '\0')
                               ? utf8_to_wide_str(info->game)
                               : title_hint;
            if (info->song != nullptr && info->song[0] != '\0') {
                subtrack_title_ = utf8_to_wide_str(info->song);
            }
            track_.artist = (info->author != nullptr && info->author[0] != '\0')
                                ? utf8_to_wide_str(info->author)
                                : L"Console Chiptune";
            if (info->play_length > 0) {
                track_.duration_sec = info->play_length / 1000;
            }
            gme_length_known_ = gme_info_has_length(*info);
            gme_free_info(info);
        } else {
            track_.title = title_hint;
            track_.artist = L"Console Chiptune";
        }
        track_.format = detect_format_label(ext);
        track_.source_url = display_source;
        track_.archive_member.clear();
        duration_sec_.store(track_.duration_sec);
        return true;
    }
    return false;
}

// MP3, Ogg Vorbis, FLAC and WAV through miniaudio, with their tags.
bool ShellAudioEngine::open_miniaudio_decoder(const std::vector<std::uint8_t>& bytes,
                                              const std::wstring& ext,
                                              const std::wstring& display_source,
                                              const std::wstring& title_hint) {
    track_bytes_ = bytes;
    auto dec = std::unique_ptr<ma_decoder, DecoderHandles::MaDeleter>(new ma_decoder{});
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, 2, sample_rate);
    if (ma_decoder_init_memory(track_bytes_.data(), track_bytes_.size(), &cfg, dec.get()) ==
        MA_SUCCESS) {
        ma_uint64 total_frames = 0;
        ma_decoder_get_length_in_pcm_frames(dec.get(), &total_frames);
        decoders_->ma_dec = std::move(dec);
        active_decoder_ = ActiveDecoder::miniaudio;
        apply_audio_tags(track_, read_audio_tags(MemorySource(track_bytes_), ext), title_hint, ext);
        track_.source_url = display_source;
        track_.archive_member.clear();
        track_.duration_sec = static_cast<int>(total_frames / sample_rate);
        duration_sec_.store(track_.duration_sec);
        return true;
    }
    return false;
}

namespace {

// Checks that openmpt or miniaudio accepts the data (SID and GME are probed via headers).
bool probe_decodable(const std::vector<std::uint8_t>& bytes, const std::wstring& ext) {
    if (is_miniaudio_ext(ext)) {
        ma_decoder dec = {};
        ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, 2, sample_rate);
        if (ma_decoder_init_memory(bytes.data(), bytes.size(), &cfg, &dec) != MA_SUCCESS) {
            return false;
        }
        ma_decoder_uninit(&dec);
        return true;
    }
    openmpt_module* mod = openmpt_module_create_from_memory2(bytes.data(),
                                                             bytes.size(),
                                                             openmpt_log_func_silent,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr,
                                                             nullptr);
    if (mod == nullptr) {
        return false;
    }
    openmpt_module_destroy(mod);
    return true;
}

// Track count and per-track lengths of a GME file (0 = not stored); nothing when GME rejects it.
bool probe_gme_tracks(const std::vector<std::uint8_t>& bytes, std::vector<std::uint32_t>& lengths) {
    Music_Emu* emu = nullptr;
    if (gme_open_data(bytes.data(), static_cast<long>(bytes.size()), &emu, gme_info_only) !=
            nullptr ||
        emu == nullptr) {
        return false;
    }
    const int count = std::clamp(gme_track_count(emu), 1, static_cast<int>(max_sid_subtunes));
    lengths.assign(static_cast<std::size_t>(count), 0);
    for (int t = 0; t < count; ++t) {
        gme_info_t* info = nullptr;
        if (gme_track_info(emu, &info, t) == nullptr && info != nullptr) {
            // play_length falls back to 150 s when the file stores nothing; only a stored
            // length (or intro/loop) counts as known, so unknown ones get measured.
            if (gme_info_has_length(*info)) {
                lengths[static_cast<std::size_t>(t)] =
                    static_cast<std::uint32_t>(info->play_length);
            }
            gme_free_info(info);
        }
    }
    gme_delete(emu);
    return true;
}

} // namespace

std::shared_ptr<const SidLengthDb> ShellAudioEngine::sid_length_db() const {
    std::lock_guard<std::mutex> lock(sid_db_mutex_);
    return sid_db_;
}

void ShellAudioEngine::set_sid_length_db(std::shared_ptr<const SidLengthDb> db) {
    {
        std::lock_guard<std::mutex> lock(sid_db_mutex_);
        sid_db_ = std::move(db);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (playlist_.empty()) {
        return; // a later load reads the new database anyway
    }
    std::lock_guard<std::mutex> job_lock(playlist_job_mutex_);
    if (playlist_job_.valid) {
        return; // a pending load will use the new database
    }
    start_playlist_thread();
    playlist_job_ = {playlist_gen_.load(), loaded_playlist_key_, {}, true, true};
    playlist_cv_.notify_one();
}

void ShellAudioEngine::refresh_sid_durations(std::uint64_t generation) {
    std::vector<std::pair<std::size_t, std::wstring>> sids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::size_t i = 0; i < playlist_.size(); ++i) {
            if (!playlist_[i].is_remote && to_upper_ext(playlist_[i].path) == L"SID") {
                sids.emplace_back(i, playlist_[i].path);
            }
        }
    }
    std::vector<int> durations;
    durations.reserve(sids.size());
    for (const auto& [index, path] : sids) {
        PlaylistEntryInfo probe;
        probe.path = path;
        probe.duration_sec = 180; // fallback when the tune is not in the database
        const FileReadResult res = read_file(path, 1024U * 1024U);
        if (res.ok) {
            probe_sid_db_duration(probe, res.bytes);
        }
        durations.push_back(probe.duration_sec);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != playlist_gen_.load()) {
        return; // the playlist was replaced meanwhile
    }
    for (std::size_t k = 0; k < sids.size(); ++k) {
        const std::size_t index = sids[k].first;
        if (index < playlist_.size() && playlist_[index].path == sids[k].second) {
            playlist_[index].duration_sec = durations[k];
        }
    }
    playlist_ready_.store(true);
}

std::optional<ShellAudioEngine::MediaMember> ShellAudioEngine::probe_member(
    std::vector<std::uint8_t> bytes, const std::wstring& ext_hint, const std::wstring& name) const {
    MediaMember m;
    m.name = name;
    m.ext = sniff_audio_ext(bytes, ext_hint);
    if (m.ext == L"SID") {
        const std::optional<SidHeaderInfo> hdr = parse_sid_header(bytes.data(), bytes.size());
        if (!hdr.has_value()) {
            return std::nullopt;
        }
        // cRSID takes the subtune as a signed char, so at most 127 subtunes are addressable.
        m.subtunes = std::min(hdr->songs, 127);
        m.lengths_ms.assign(static_cast<std::size_t>(m.subtunes), 0);
        if (const std::shared_ptr<const SidLengthDb> db = sid_length_db()) {
            const Md5Digest digest = md5(bytes.data(), bytes.size());
            for (int t = 1; t <= m.subtunes; ++t) {
                m.lengths_ms[static_cast<std::size_t>(t - 1)] = db->lookup(digest, t).value_or(0U);
            }
        }
    } else if (is_gme_ext(m.ext)) {
        if (!probe_gme_tracks(bytes, m.lengths_ms)) {
            return std::nullopt;
        }
        m.subtunes = static_cast<int>(m.lengths_ms.size());
    } else if (!probe_decodable(bytes, m.ext)) {
        return std::nullopt;
    }
    m.bytes = std::move(bytes);
    return m;
}

// Every playable member of an archive, in ranked order; macOS metadata entries, corrupt members
// and oddly named Amiga modules are skipped instead of failing the whole archive.
bool ShellAudioEngine::collect_zip_members(const std::vector<std::uint8_t>& zip_bytes,
                                           std::uint64_t expected_gen,
                                           bool check_cancel,
                                           std::vector<MediaMember>& out,
                                           std::wstring& error) const {
    ZipReader reader;
    if (mz_zip_reader_init_mem(&reader.archive, zip_bytes.data(), zip_bytes.size(), 0) ==
        MZ_FALSE) {
        error = L"ZIP invalid / truncated";
        return false;
    }
    reader.open = true;
    const std::vector<ZipEntryInfo> entries = list_zip_entries(reader.archive);
    const std::vector<std::size_t> candidates = rank_zip_candidates(entries);
    if (candidates.empty()) {
        error = L"No playable audio in ZIP";
        return false;
    }
    for (const std::size_t idx : candidates) {
        if (check_cancel && load_gen_.load() != expected_gen) {
            error = L"Download cancelled";
            return false;
        }
        std::vector<std::uint8_t> bytes;
        if (!extract_zip_entry(reader.archive, idx, entries[idx].uncompressed_size, bytes)) {
            continue;
        }
        std::wstring ext = detect_audio_ext(entries[idx].name);
        if (has_gzip_magic(bytes)) {
            std::vector<std::uint8_t> inflated;
            if (!gunzip_bounded(bytes, inflated)) {
                continue;
            }
            bytes = std::move(inflated);
            ext = (ext == L"VGZ") ? L"VGM" : ext;
        }
        std::optional<MediaMember> m =
            probe_member(std::move(bytes), ext, extract_track_name(entries[idx].name));
        if (m.has_value()) {
            out.push_back(std::move(*m));
        }
    }
    if (out.empty()) {
        error = L"No playable audio in ZIP (" + std::to_wstring(candidates.size()) +
                L" candidate file(s) could not be decoded)";
        return false;
    }
    return true;
}

bool ShellAudioEngine::collect_members(std::vector<std::uint8_t>& raw,
                                       std::wstring ext,
                                       std::uint64_t expected_gen,
                                       bool check_cancel,
                                       std::vector<MediaMember>& out,
                                       bool& is_archive,
                                       std::wstring& error) const {
    is_archive = has_zip_magic(raw);
    if (is_archive) {
        return collect_zip_members(raw, expected_gen, check_cancel, out, error);
    }
    if (has_gzip_magic(raw)) {
        std::vector<std::uint8_t> inflated;
        if (!gunzip_bounded(raw, inflated)) {
            error = L"Corrupt or oversized gzip data";
            return false;
        }
        raw = std::move(inflated);
        ext = (ext == L"VGZ") ? L"VGM" : ext;
    }
    std::optional<MediaMember> m = probe_member(std::move(raw), ext, L"");
    if (!m.has_value()) {
        error = L"Unsupported or corrupt audio data";
        return false;
    }
    out.push_back(std::move(*m));
    return true;
}

void ShellAudioEngine::install_members_locked(std::vector<MediaMember> members,
                                              bool is_archive,
                                              const std::wstring& entry_path) {
    members_ = std::move(members);
    probe_token_.fetch_add(1); // queued length probes belong to the previous entry
    std::vector<int> counts;
    counts.reserve(members_.size());
    for (const MediaMember& m : members_) {
        counts.push_back(m.subtunes);
    }
    items_ = build_media_items(counts);
    current_item_ = 0;
    entry_is_archive_ = is_archive;
    entry_path_ = entry_path;
}

bool ShellAudioEngine::decode_item_locked(std::size_t item) {
    if (item >= items_.size()) {
        return false;
    }
    const MediaItem it = items_[item];
    const MediaMember& m = members_[it.member];
    const std::wstring entry_name = extract_track_name(entry_path_);
    const std::wstring hint = m.name.empty() ? entry_name : m.name;
    if (!init_decoder_from_memory(m.bytes, m.ext, entry_path_, hint, it.subtune)) {
        return false;
    }
    track_.archive_member = entry_is_archive_ ? m.name : std::wstring();
    current_item_ = item;
    current_subtune_ = it.subtune;
    hold_at_end_ = false;
    seek_before_length_known_ = false;
    length_probe_pending_ = false;
    const auto sub_idx = static_cast<std::size_t>(it.subtune - 1);
    const std::uint32_t ms = (sub_idx < m.lengths_ms.size()) ? m.lengths_ms[sub_idx] : 0U;
    if (ms > 0) {
        track_.duration_sec = static_cast<int>((ms + 999U) / 1000U);
        duration_sec_.store(track_.duration_sec);
        apply_fade_locked();
    } else if ((active_decoder_ == ActiveDecoder::gme && !gme_length_known_) ||
               active_decoder_ == ActiveDecoder::sid) {
        // No stored length (SID: not in the HVSC database): measure it in the background.
        request_length_probe_locked(it.member, it.subtune);
    }
    track_.title = item_title(track_.title, subtrack_title_, it.subtune, m.subtunes);
    return true;
}

bool ShellAudioEngine::load_and_decode_entry(const std::wstring& entry_path,
                                             std::wstring& error,
                                             std::uint64_t expected_gen,
                                             bool check_cancel) {
    error.clear();
    std::wstring ext = local_audio_ext(entry_path);
    const bool is_remote = is_remote_url(entry_path);

    // Stream local MP3/WAV/FLAC directly from disk; load OGG into memory for pull-mode seek &
    // length
    if (!is_remote && is_miniaudio_ext(ext) && ext != L"OGG") {
        // Prepared without the engine lock, so the window never waits for the file.
        std::unique_ptr<PreparedStream> prepared = prepare_local_stream(entry_path, ext);
        std::lock_guard<std::mutex> lock(mutex_);
        if (check_cancel && load_gen_.load() != expected_gen) {
            return false; // superseded: the prepared decoder is dropped here
        }
        if (prepared && decoders_) {
            install_local_stream_locked(*prepared, entry_path, ext);
            members_.clear();
            probe_token_.fetch_add(1);
            items_.clear();
            current_item_ = 0;
            return true;
        }
        error = file_exists(entry_path) ? L"Unsupported or corrupt audio data" : L"File not found";
        return false;
    }

    std::vector<std::uint8_t> raw;
    const std::atomic<std::uint64_t>* cancel_ptr = check_cancel ? &load_gen_ : nullptr;
    if (!load_source_bytes(entry_path, raw, error, cancel_ptr, expected_gen)) {
        return false;
    }
    if (check_cancel && load_gen_.load() != expected_gen) {
        return false;
    }

    std::vector<MediaMember> members;
    bool is_archive = false;
    if (!collect_members(raw, ext, expected_gen, check_cancel, members, is_archive, error)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (check_cancel && load_gen_.load() != expected_gen) {
        return false;
    }
    install_members_locked(std::move(members), is_archive, entry_path);
    // Every entry starts at item 1 / N; auto-advance then walks the items linearly.
    if (decode_item_locked(0)) {
        return true;
    }
    error = L"Unsupported or corrupt audio data";
    return false;
}

bool ShellAudioEngine::has_active_decoder() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_decoder_ != ActiveDecoder::none;
}

float ShellAudioEngine::progress_ratio() const noexcept {
    const int dur = duration_sec_.load();
    if (dur <= 0) {
        return 0.0f;
    }
    const double elapsed =
        static_cast<double>(played_frames_.load()) / static_cast<double>(sample_rate);
    return std::clamp(static_cast<float>(elapsed / static_cast<double>(dur)), 0.0f, 1.0f);
}

bool ShellAudioEngine::seek_ratio(float ratio) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int dur = track_.duration_sec;
    if (active_decoder_ == ActiveDecoder::none || dur <= 0) {
        return false;
    }
    const double clamped = std::clamp(static_cast<double>(ratio), 0.0, 0.995);
    const double target_sec = clamped * static_cast<double>(dur);
    const std::uint64_t target_frames =
        static_cast<std::uint64_t>(std::round(target_sec * static_cast<double>(sample_rate)));

    bool ok = false;
    switch (active_decoder_) {
    case ActiveDecoder::openmpt:
        if (decoders_ && decoders_->openmpt_mod) {
            const double actual =
                openmpt_module_set_position_seconds(decoders_->openmpt_mod.get(), target_sec);
            played_frames_.store(static_cast<std::uint64_t>(std::max(0.0, actual) *
                                                            static_cast<double>(sample_rate)));
            ok = true;
        }
        break;
    case ActiveDecoder::miniaudio:
        if (decoders_ && decoders_->ma_dec) {
            if (ma_decoder_seek_to_pcm_frame(decoders_->ma_dec.get(), target_frames) ==
                MA_SUCCESS) {
                played_frames_.store(target_frames);
                ok = true;
            }
        }
        break;
    case ActiveDecoder::gme:
        if (decoders_ && decoders_->gme_ctx) {
            hold_at_end_ = false;
            if (gme_seek(decoders_->gme_ctx.get(), static_cast<int>(target_sec * 1000.0)) ==
                nullptr) {
                played_frames_.store(target_frames);
                apply_fade_locked(); // a backward seek restarts the track and clears the fade
                seek_before_length_known_ = seek_before_length_known_ || length_probe_pending_;
                ok = true;
            }
        }
        break;
    case ActiveDecoder::sid:
        if (!track_bytes_.empty() && crsid_ready_) {
            cRSID_SIDheader* hdr = cRSID_processSIDfileData(track_bytes_.data(),
                                                            static_cast<int>(track_bytes_.size()));
            if (hdr != nullptr) {
                cRSID_initSIDtune(hdr, static_cast<char>(current_subtune_));
                std::array<std::int16_t, block_frames * 2> discard = {};
                const std::uint64_t capped = std::min<std::uint64_t>(
                    target_frames, static_cast<std::uint64_t>(sample_rate) * 300ULL);
                std::uint64_t done = 0;
                while (done < capped) {
                    const std::size_t chunk = static_cast<std::size_t>(
                        std::min<std::uint64_t>(block_frames, capped - done));
                    cRSID_generateSound(reinterpret_cast<unsigned char*>(discard.data()),
                                        static_cast<unsigned short>(chunk * 4));
                    done += chunk;
                }
                played_frames_.store(done);
                ok = true;
            }
        }
        break;
    default:
        break;
    }

    if (ok) {
        track_finished_.store(false);
    }
    return ok;
}

bool ShellAudioEngine::play(const Settings& settings) {
    ensure_playlist_loaded(settings);
    if (has_active_decoder()) {
        playing_.store(true);
        start_waveout_thread();
        return true;
    }
    const std::optional<std::size_t> idx = next_playable(settings, current_track_index(), true);
    return idx.has_value() && play_index(settings, *idx);
}

void ShellAudioEngine::pause() {
    playing_.store(false);
    current_rms_.store(0.0f);
}

void ShellAudioEngine::stop() {
    load_gen_.fetch_add(1);
    loading_.store(false);
    playing_.store(false);
    current_rms_.store(0.0f);
    std::lock_guard<std::mutex> lock(mutex_);
    free_active_decoder();
}

void ShellAudioEngine::start_loader_thread() {
    if (!loader_thread_.joinable()) {
        loader_shutdown_ = false;
        loader_thread_ = std::thread(&ShellAudioEngine::loader_loop, this);
    }
}

void ShellAudioEngine::stop_loader_thread() {
    if (!loader_thread_.joinable()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(loader_mutex_);
        loader_shutdown_ = true;
        pending_load_.valid = false;
    }
    loader_cv_.notify_all();
    loader_thread_.join();
}

void ShellAudioEngine::loader_loop() {
    while (true) {
        LoadRequest req;
        {
            std::unique_lock<std::mutex> lock(loader_mutex_);
            loader_cv_.wait(lock, [&]() { return loader_shutdown_ || pending_load_.valid; });
            if (loader_shutdown_) {
                return;
            }
            req = pending_load_;
            pending_load_.valid = false;
        }

        if (load_gen_.load() != req.generation) {
            continue;
        }

        std::wstring load_error;
        const bool ok = load_and_decode_entry(req.path, load_error, req.generation, true);
        if (load_gen_.load() != req.generation) {
            continue;
        }

        if (ok) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (load_gen_.load() != req.generation) {
                    continue;
                }
                current_track_idx_ = req.index;
                if (req.index < playlist_.size()) {
                    playlist_[req.index].display_title = track_.title;
                    playlist_[req.index].artist = track_.artist;
                    playlist_[req.index].duration_sec = track_.duration_sec;
                    playlist_[req.index].metadata_loaded = true;
                    playlist_[req.index].block_reason = EntryBlockReason::none;
                    playlist_[req.index].block_detail.clear();
                }
            }
            playing_.store(true);
            loading_.store(false);
            start_waveout_thread();
            metadata_dirty_.store(true);
        } else {
            playing_.store(false);
            current_rms_.store(0.0f);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (load_gen_.load() != req.generation) {
                    continue;
                }
                free_active_decoder();
                current_track_idx_ = req.index;
                std::wstring failed_name = extract_track_name(req.path);
                if (req.index < playlist_.size()) {
                    PlaylistEntryInfo& entry = playlist_[req.index];
                    entry.display_title = entry.source_title;
                    entry.block_reason = EntryBlockReason::load_failed;
                    entry.block_detail = load_error.empty() ? L"Load failed" : load_error;
                    failed_name = entry.source_title;
                }
                track_.source_url = req.path;
                track_.archive_member.clear();
                track_.title = L"Failed to load: " + failed_name;
                track_.format = detect_format_label(to_upper_ext(req.path));
                track_.artist = load_error.empty() ? L"Load failed" : load_error;
                track_.duration_sec = 0;
            }
            loading_.store(false);
            load_failed_.store(true);
            metadata_dirty_.store(true);
        }
    }
}

bool ShellAudioEngine::play_index(const Settings& settings, std::size_t index) {
    ensure_playlist_loaded(settings);

    std::wstring entry_path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (playlist_.empty()) {
            return false;
        }
        index %= playlist_.size();
        entry_path = playlist_[index].path;
        const std::wstring disp_title = playlist_[index].display_title;
        playing_.store(false);
        current_rms_.store(0.0f);
        free_active_decoder();
        current_track_idx_ = index;
        track_.title = L"Loading: " + disp_title + L"\u2026";
        track_.artist = L"";
        track_.format = detect_format_label(to_upper_ext(entry_path));
        track_.source_url = entry_path;
        track_.archive_member.clear();
        track_.duration_sec = 0;
    }

    const std::uint64_t gen = load_gen_.fetch_add(1) + 1;
    loading_.store(true);
    {
        std::lock_guard<std::mutex> lock(loader_mutex_);
        start_loader_thread();
        pending_load_ = {gen, index, std::move(entry_path), true};
    }
    loader_cv_.notify_one();
    return true;
}

std::optional<std::size_t>
ShellAudioEngine::next_playable(const Settings& settings, std::size_t from, bool forward) {
    ensure_playlist_loaded(settings);
    std::vector<EntryBlockReason> states;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        states.reserve(playlist_.size());
        for (const PlaylistEntryInfo& entry : playlist_) {
            states.push_back(entry.block_reason);
        }
    }
    if (forward && settings.shuffle_mode) {
        return pick_random_playable(states, from, static_cast<std::uint32_t>(shuffle_rng_()));
    }
    return next_playable_index(states, from, forward);
}

void ShellAudioEngine::block_entry(std::size_t index,
                                   EntryBlockReason reason,
                                   const std::wstring& detail) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index < playlist_.size()) {
        playlist_[index].block_reason = reason;
        playlist_[index].block_detail = (reason == EntryBlockReason::none) ? L"" : detail;
        if (reason != EntryBlockReason::none) {
            playlist_[index].display_title = playlist_[index].source_title;
        }
    }
}

ItemState ShellAudioEngine::item_state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    ItemState st;
    st.count = items_.size();
    st.current = current_item_;
    st.label = track_.title;
    return st;
}

// Keeps the playlist row in step with the selected item (title and duration).
void ShellAudioEngine::sync_entry_after_item_locked() {
    if (current_track_idx_ < playlist_.size()) {
        playlist_[current_track_idx_].display_title = track_.title;
        playlist_[current_track_idx_].duration_sec = track_.duration_sec;
    }
    metadata_dirty_.store(true);
}

bool ShellAudioEngine::select_item(std::size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= items_.size() || !decode_item_locked(index)) {
        return false;
    }
    sync_entry_after_item_locked();
    return true;
}

bool ShellAudioEngine::step_item(int delta) {
    std::size_t target = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto count = static_cast<long long>(items_.size());
        if (count < 2) {
            return false;
        }
        const long long next = (static_cast<long long>(current_item_) + delta) % count;
        target = static_cast<std::size_t>(next < 0 ? next + count : next);
    }
    return select_item(target);
}

bool ShellAudioEngine::advance_within_entry() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::optional<std::size_t> next = next_linear_item(items_, current_item_);
    if (!next.has_value() || !decode_item_locked(*next)) {
        return false;
    }
    sync_entry_after_item_locked();
    return true;
}

std::wstring ShellAudioEngine::playlist_error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return playlist_error_;
}

void ShellAudioEngine::clear_blocks(EntryBlockReason reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (PlaylistEntryInfo& entry : playlist_) {
        if (entry.block_reason == reason) {
            entry.block_reason = EntryBlockReason::none;
            entry.block_detail.clear();
        }
    }
}

std::size_t ShellAudioEngine::block_remote_entries(const Settings& settings) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t marked = 0;
    for (PlaylistEntryInfo& entry : playlist_) {
        if (entry.is_remote && entry.block_reason == EntryBlockReason::none) {
            entry.block_reason = EntryBlockReason::remote_disabled;
            entry.block_detail = remote_disabled_detail;
            ++marked;
        }
    }
    return marked;
}

std::size_t ShellAudioEngine::playlist_size(const Settings& settings) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    return playlist_.size();
}

bool ShellAudioEngine::is_entry_remote(const Settings& settings, std::size_t index) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    if (playlist_.empty()) {
        return false;
    }
    return playlist_[index % playlist_.size()].is_remote;
}

EntryBlockReason ShellAudioEngine::entry_block_reason(const Settings& settings, std::size_t index) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    if (playlist_.empty()) {
        return EntryBlockReason::none;
    }
    return playlist_[index % playlist_.size()].block_reason;
}

std::wstring ShellAudioEngine::entry_display_name(const Settings& settings, std::size_t index) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    if (playlist_.empty()) {
        return (settings.playlist_source == PlaylistSource::online_url)
                   ? settings.online_playlist_url
                   : settings.local_playlist_path;
    }
    return playlist_[index % playlist_.size()].display_title;
}

std::vector<PlaylistEntryInfo> ShellAudioEngine::playlist_snapshot(const Settings& settings) {
    ensure_playlist_loaded(settings);
    std::lock_guard<std::mutex> lock(mutex_);
    return playlist_;
}

std::size_t ShellAudioEngine::current_track_index() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_track_idx_;
}

void ShellAudioEngine::set_volume(int percent) noexcept {
    volume_percent_.store(std::clamp(percent, 0, 100));
}

TrackMetadata ShellAudioEngine::track_info() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return track_;
}

void ShellAudioEngine::render_pcm_block(std::int16_t* stereo_out,
                                        std::size_t frame_count) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (track_finished_.load() || active_decoder_ == ActiveDecoder::none) {
        std::memset(stereo_out, 0, frame_count * 2 * sizeof(std::int16_t));
        current_rms_.store(0.0f);
        return;
    }

    const bool ended = decode_block(stereo_out, frame_count);

    if (!(active_decoder_ == ActiveDecoder::gme && hold_at_end_)) {
        played_frames_.fetch_add(frame_count); // a held subtrack end keeps its position
    }
    if (ended) {
        track_finished_.store(true);
    }

    apply_volume_and_measure(stereo_out, frame_count);
}

// Fills the block from the active decoder (silence past the end); true when the track ended.
bool ShellAudioEngine::decode_block(std::int16_t* stereo_out, std::size_t frame_count) noexcept {
    bool ended = false;
    switch (active_decoder_) {
    case ActiveDecoder::openmpt:
        if (decoders_ && decoders_->openmpt_mod) {
            const std::size_t frames_read =
                openmpt_module_read_interleaved_stereo(decoders_->openmpt_mod.get(),
                                                       static_cast<std::int32_t>(sample_rate),
                                                       frame_count,
                                                       stereo_out);
            if (frames_read < frame_count) {
                std::memset(stereo_out + frames_read * 2,
                            0,
                            (frame_count - frames_read) * 2 * sizeof(std::int16_t));
                ended = true;
            }
        }
        break;
    case ActiveDecoder::sid:
        cRSID_generateSound(reinterpret_cast<unsigned char*>(stereo_out),
                            static_cast<unsigned short>(frame_count * 4));
        apply_sid_fade(stereo_out, frame_count);
        if (track_.duration_sec > 0 &&
            static_cast<int>(played_frames_.load() / sample_rate) >= track_.duration_sec) {
            ended = true;
        }
        break;
    case ActiveDecoder::gme:
        ended = decode_gme_block(stereo_out, frame_count);
        break;
    case ActiveDecoder::miniaudio:
        if (decoders_ && decoders_->ma_dec) {
            ma_decoder* dec = decoders_->ma_dec.get();
            ma_uint64 frames_read = 0;
            ma_decoder_read_pcm_frames(dec, stereo_out, frame_count, &frames_read);
            if (frames_read < frame_count) {
                std::memset(stereo_out + frames_read * 2,
                            0,
                            (frame_count - static_cast<std::size_t>(frames_read)) * 2 *
                                sizeof(std::int16_t));
                ended = true;
            }
        }
        break;
    default:
        std::memset(stereo_out, 0, frame_count * 2 * sizeof(std::int16_t));
        break;
    }
    return ended;
}

// Game Music Emu block. A seek before the subtrack length was measured can land past its end;
// the position is then held (silence) until the length is known, instead of switching items.
bool ShellAudioEngine::decode_gme_block(std::int16_t* stereo_out,
                                        std::size_t frame_count) noexcept {
    bool ended = false;
    if (hold_at_end_) {
        std::memset(stereo_out, 0, frame_count * 2 * sizeof(std::int16_t));
        if (!length_probe_pending_) {
            // The length is known now: the held subtrack ends like any other item.
            hold_at_end_ = false;
            ended = true;
        }
        return ended;
    }
    if (decoders_ && decoders_->gme_ctx) {
        gme_play(decoders_->gme_ctx.get(), static_cast<int>(frame_count * 2), stereo_out);
        if (gme_track_ended(decoders_->gme_ctx.get()) != 0 ||
            (track_.duration_sec > 0 &&
             static_cast<int>(played_frames_.load() / sample_rate) >= track_.duration_sec)) {
            // A seek before the length was measured can land past the subtrack's end; the
            // emulator then reports silence. Hold there instead of switching items.
            hold_at_end_ = seek_before_length_known_;
            ended = !hold_at_end_;
            if (hold_at_end_ && !length_probe_pending_ && track_.duration_sec > 0) {
                played_frames_.store(std::min<std::uint64_t>(
                    played_frames_.load(),
                    static_cast<std::uint64_t>(track_.duration_sec) * sample_rate));
            }
        }
    }
    return ended;
}

// Applies the volume curve and stores the block's RMS level for the audio-reactive effects.
void ShellAudioEngine::apply_volume_and_measure(std::int16_t* stereo_out,
                                                std::size_t frame_count) noexcept {
    const float lin_vol = static_cast<float>(volume_percent_.load()) / 100.0f;
    const float gain = lin_vol * lin_vol * 0.65f;
    double sum_sq = 0.0;

    for (std::size_t i = 0; i < frame_count * 2; ++i) {
        const float norm = static_cast<float>(stereo_out[i]) / 32768.0f;
        sum_sq += static_cast<double>(norm * norm);
        stereo_out[i] = static_cast<std::int16_t>(static_cast<float>(stereo_out[i]) * gain);
    }

    const float rms =
        (frame_count > 0)
            ? static_cast<float>(std::sqrt(sum_sq / static_cast<double>(frame_count * 2)))
            : 0.0f;
    current_rms_.store(std::clamp(rms * 2.5f, 0.0f, 1.0f));
}

void ShellAudioEngine::start_waveout_thread() {
    std::lock_guard<std::mutex> lock(waveout_mutex_);
    if (thread_running_.load()) {
        return;
    }
    if (waveout_thread_.joinable()) {
        waveout_thread_.join(); // previous loop exited on its own (device open failure)
    }
    thread_running_.store(true);
    waveout_thread_ = std::thread(&ShellAudioEngine::waveout_loop, this);
}

void ShellAudioEngine::waveout_loop() {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = sample_rate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = sample_rate * 4;

    HWAVEOUT hwo = nullptr;
    if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        thread_running_.store(false);
        return;
    }

    std::array<std::vector<std::int16_t>, num_buffers> buffers;
    std::array<WAVEHDR, num_buffers> headers{};
    for (std::size_t b = 0; b < num_buffers; ++b) {
        buffers[b].resize(block_frames * 2, 0);
        headers[b].lpData = reinterpret_cast<LPSTR>(buffers[b].data());
        headers[b].dwBufferLength = static_cast<DWORD>(buffers[b].size() * sizeof(std::int16_t));
        waveOutPrepareHeader(hwo, &headers[b], sizeof(WAVEHDR));
        headers[b].dwFlags |= WHDR_DONE;
    }

    while (thread_running_.load()) {
        if (!playing_.load()) {
            Sleep(20);
            continue;
        }
        bool queued = false;
        for (std::size_t b = 0; b < num_buffers; ++b) {
            if ((headers[b].dwFlags & WHDR_DONE) != 0) {
                render_pcm_block(buffers[b].data(), block_frames);
                waveOutWrite(hwo, &headers[b], sizeof(WAVEHDR));
                queued = true;
            }
        }
        if (!queued) {
            Sleep(8);
        }
    }

    waveOutReset(hwo);
    for (std::size_t b = 0; b < num_buffers; ++b) {
        waveOutUnprepareHeader(hwo, &headers[b], sizeof(WAVEHDR));
    }
    waveOutClose(hwo);
}

void ShellAudioEngine::stop_waveout_thread() {
    playing_.store(false);
    std::lock_guard<std::mutex> lock(waveout_mutex_);
    thread_running_.store(false);
    if (waveout_thread_.joinable()) {
        // Join without a timeout: the loop polls thread_running_ at least every 20 ms and must
        // never outlive the engine it renders from.
        waveout_thread_.join();
    }
}

float ShellAudioEngine::run_headless_audio_test(const wchar_t* source_arg, std::wstring& error) {
    ShellAudioEngine engine;
    error.clear();
    if (source_arg == nullptr || source_arg[0] == L'\0') {
        error = L"No source given";
        return 0.0f;
    }
    if (!engine.load_and_decode_entry(source_arg, error)) {
        return 0.0f;
    }
    const std::size_t two_seconds_frames = sample_rate * 2;
    std::vector<std::int16_t> pcm(two_seconds_frames * 2, 0);
    engine.render_pcm_block(pcm.data(), two_seconds_frames);
    const float rms = engine.current_rms();
    if (rms <= 0.0f) {
        error = L"Decoded audio is silent";
    }
    return rms;
}

bool ShellAudioEngine::is_playable_music_file(const std::wstring& path) {
    if (local_audio_ext(path) != L"ZIP" && is_music_name(path)) {
        return true; // a ZIP is judged by its members, whatever its name says
    }
    const FileReadResult res = read_file(path, max_download_bytes);
    if (!res.ok || res.bytes.size() < 4 || res.bytes[0] != 'P' || res.bytes[1] != 'K') {
        return false;
    }
    ZipReader reader;
    reader.open =
        mz_zip_reader_init_mem(&reader.archive, res.bytes.data(), res.bytes.size(), 0) != MZ_FALSE;
    return reader.open && zip_has_music(list_zip_entries(reader.archive));
}

std::shared_ptr<const SidLengthDb>
ShellAudioEngine::load_sid_length_db_file(const std::wstring& path) {
    const FileReadResult res = read_file(path, max_download_bytes);
    if (!res.ok) {
        return nullptr;
    }
    std::optional<SidLengthDb> db = SidLengthDb::parse(
        std::string_view(reinterpret_cast<const char*>(res.bytes.data()), res.bytes.size()));
    if (!db.has_value()) {
        return nullptr;
    }
    return std::make_shared<const SidLengthDb>(std::move(*db));
}

bool ShellAudioEngine::run_headless_playlist_test(const wchar_t* source_arg,
                                                  const wchar_t* songlengths_path,
                                                  double& request_ms,
                                                  double& total_ms,
                                                  double& metadata_ms,
                                                  std::vector<std::wstring>& entries,
                                                  std::wstring& error) {
    error.clear();
    entries.clear();
    if (source_arg == nullptr || source_arg[0] == L'\0') {
        error = L"No source given";
        return false;
    }
    Settings settings = make_default_settings();
    const bool remote = is_remote_url(source_arg);
    settings.playlist_source = remote ? PlaylistSource::online_url : PlaylistSource::local_file;
    (remote ? settings.online_playlist_url : settings.local_playlist_path) = source_arg;

    ShellAudioEngine engine;
    if (songlengths_path != nullptr) {
        engine.set_sid_length_db(load_sid_length_db_file(songlengths_path));
    }
    const ULONGLONG t0 = GetTickCount64();
    engine.reload_playlist(settings, true);
    request_ms = static_cast<double>(GetTickCount64() - t0);
    // Bounded wait: the downloader itself gives up after its timeouts and retries.
    for (int i = 0; i < 6000 && !engine.consume_playlist_ready(); ++i) {
        Sleep(20);
    }
    total_ms = static_cast<double>(GetTickCount64() - t0);
    // The list is shown at once; its tags and lengths follow from the background probe.
    for (int i = 0; i < 30000 && engine.playlist_probing_.load(); ++i) {
        Sleep(10);
    }
    metadata_ms = static_cast<double>(GetTickCount64() - t0);
    std::lock_guard<std::mutex> lock(engine.mutex_);
    for (const PlaylistEntryInfo& e : engine.playlist_) {
        entries.push_back(e.display_title +
                          (e.artist.empty() ? std::wstring() : L" \u2014 " + e.artist) + L" (" +
                          std::to_wstring(e.duration_sec) + L" s)");
    }
    error = engine.playlist_error_;
    return !entries.empty();
}

namespace {

std::wstring format_ms(std::uint32_t ms) {
    const std::uint32_t total = (ms + 999U) / 1000U;
    const std::uint32_t sec = total % 60U;
    return std::to_wstring(total / 60U) + (sec < 10U ? L":0" : L":") + std::to_wstring(sec);
}

} // namespace

bool ShellAudioEngine::run_headless_load_stall(const wchar_t* source_arg, std::wstring& report) {
    Settings settings = make_default_settings();
    settings.playlist_source = PlaylistSource::local_file;
    settings.local_playlist_path = source_arg != nullptr ? source_arg : L"";
    ShellAudioEngine engine;
    engine.reload_playlist(settings, false);
    for (int i = 0; i < 3000 && !engine.consume_playlist_ready(); ++i) {
        Sleep(5);
    }
    LARGE_INTEGER freq = {};
    QueryPerformanceFrequency(&freq);
    const auto now_ms = [&freq]() {
        LARGE_INTEGER t = {};
        QueryPerformanceCounter(&t);
        return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
    };
    const double start = now_ms();
    engine.play_index(settings, 0);
    double longest = 0.0;
    int reads = 0;
    while (now_ms() - start < 20000.0 && !engine.is_playing()) {
        const double t0 = now_ms();
        const TrackMetadata info = engine.track_info();
        const float progress = engine.progress_ratio();
        longest = std::max(longest, now_ms() - t0);
        ++reads;
        if (info.title.empty() && progress < 0.0f) {
            break; // unreachable; keeps the reads from being optimised away
        }
        Sleep(1);
    }
    const double load_ms = now_ms() - start;
    report = L"Load took " + std::to_wstring(static_cast<long long>(load_ms)) +
             L" ms; longest UI read " + std::to_wstring(static_cast<long long>(longest)) +
             L" ms over " + std::to_wstring(reads) + L" reads; playing: " +
             (engine.is_playing() ? L"yes" : L"no");
    engine.stop();
    return engine.has_active_decoder() || load_ms < 20000.0;
}

bool ShellAudioEngine::run_headless_item_test(const wchar_t* source_arg,
                                              std::size_t item,
                                              const wchar_t* songlengths_path,
                                              HeadlessItemReport& report,
                                              std::wstring& error) {
    ShellAudioEngine engine;
    if (songlengths_path != nullptr && songlengths_path[0] != L'\0') {
        std::shared_ptr<const SidLengthDb> db = load_sid_length_db_file(songlengths_path);
        if (!db) {
            error = L"Song length database could not be read";
            return false;
        }
        engine.set_sid_length_db(std::move(db));
    }
    if (source_arg == nullptr || !engine.load_and_decode_entry(source_arg, error)) {
        return false;
    }
    report.start = engine.item_state().current;
    const std::size_t count = std::max<std::size_t>(1, engine.item_state().count);
    for (std::size_t i = 0; i < engine.items_.size(); ++i) {
        std::lock_guard<std::mutex> lock(engine.mutex_);
        engine.decode_item_locked(i);
        report.labels.push_back(
            engine.track_.title + L" (" +
            format_ms(static_cast<std::uint32_t>(engine.track_.duration_sec) * 1000U) + L")");
    }
    if (item >= count || (engine.items_.size() > 1 && !engine.select_item(item))) {
        error = L"Item " + std::to_wstring(item) + L" out of range (" + std::to_wstring(count) +
                L" items)";
        return false;
    }
    report.selected = engine.item_state().current;
    report.source = engine.track_.source_url;
    report.member = engine.track_.archive_member;
    report.title = engine.track_.title;
    report.artist = engine.track_.artist;
    report.album = engine.track_.album;
    report.format = engine.track_.format;
    report.play_through.push_back(engine.item_state().label);
    for (std::size_t guard = 0; guard < engine.items_.size() && engine.advance_within_entry();
         ++guard) {
        report.play_through.push_back(engine.item_state().label);
    }
    engine.select_item(report.selected);
    if (report.wait_lengths) {
        engine.collect_measured_labels(report);
    }
    const std::size_t two_seconds_frames = sample_rate * 2;
    std::vector<std::int16_t> pcm(two_seconds_frames * 2, 0);
    engine.render_pcm_block(pcm.data(), two_seconds_frames);
    report.rms = engine.current_rms();
    if (report.rms <= 0.0f) {
        return false;
    }
    if (report.seek_ratio >= 0.0f) {
        engine.seek_and_report(report);
        return true;
    }
    engine.play_selected_to_end(report);
    return true;
}

// --seek: seeks the selected item like a progress-bar click and plays `wait_sec` more seconds
// in real time (the background length probe runs meanwhile). An item that ends advances like
// in the window.
void ShellAudioEngine::seek_and_report(HeadlessItemReport& report) {
    report.seek_ok = seek_ratio(report.seek_ratio);
    const std::size_t block = sample_rate / 10;
    std::vector<std::int16_t> pcm(block * 2, 0);
    const int blocks = std::clamp(report.wait_sec, 1, 30) * 10;
    for (int b = 0; b < blocks; ++b) {
        render_pcm_block(pcm.data(), block);
        if (consume_track_finished()) {
            report.seek_ended = true;
            advance_within_entry();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    report.seek_position_sec = elapsed_seconds();
    report.seek_duration_sec = duration_sec_.load();
    report.seek_item = item_state().current;
}

namespace {

std::wstring seconds_text(long ms) {
    std::wostringstream out;
    out.setf(std::ios::fixed);
    out.precision(2);
    out << static_cast<double>(ms) / 1000.0 << L" s";
    return out.str();
}

// How a background measurement got its length: loop, natural end or fallback.
std::wstring measured_detail(const LoopLength& probe) {
    if (probe.length_ms <= 0) {
        return {};
    }
    if (probe.intro_ms >= 0) {
        return L"; intro " + seconds_text(probe.intro_ms) + L", loop " +
               seconds_text(probe.loop_ms) + L", fade from " + seconds_text(probe.fade_start_ms);
    }
    return probe.fade_start_ms > 0 ? L"; no loop found, fallback" : L"; ends";
}

} // namespace

// --lengths: waits (up to 120 s) until the background length probes of the entry are done and
// lists every item with its length then.
void ShellAudioEngine::collect_measured_labels(HeadlessItemReport& report) {
    const auto start = std::chrono::steady_clock::now();
    while (!probes_idle() && std::chrono::steady_clock::now() - start < std::chrono::seconds(120)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    report.lengths_wait_ms =
        static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - start)
                              .count());
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t selected = current_item_;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        decode_item_locked(i);
        const MediaItem& it = items_[i];
        const auto sub = static_cast<std::size_t>(it.subtune - 1);
        const LoopLength probe =
            (it.member < members_.size() && sub < members_[it.member].measured.size())
                ? members_[it.member].measured[sub]
                : LoopLength{};
        report.measured_labels.push_back(
            track_.title + L" (" +
            format_ms(static_cast<std::uint32_t>(track_.duration_sec) * 1000U) +
            measured_detail(probe) + L")");
    }
    if (selected < items_.size()) {
        decode_item_locked(selected);
    }
}

// Renders the selected item in real playback order until the engine reports its end (bounded by
// its length plus a margin), then applies the same end-of-item step as the window does.
void ShellAudioEngine::play_selected_to_end(HeadlessItemReport& report) {
    const int duration = std::max(1, duration_sec_.load());
    const std::size_t block = sample_rate;
    std::vector<std::int16_t> pcm(block * 2, 0);
    for (int sec = 2; sec <= duration + 5; ++sec) {
        render_pcm_block(pcm.data(), block);
        report.level_per_sec.push_back(current_rms());
        if (consume_track_finished()) {
            report.ended_after_sec = sec;
            report.next_item =
                advance_within_entry() ? static_cast<long>(item_state().current) : -1;
            return;
        }
    }
}

namespace {

// Formats whose emulators report register writes and play calls (gme_hooks.h).
bool detects_loops(const Music_Emu* emu) {
    const gme_type_t type = gme_type(emu);
    return type == gme_nsf_type || type == gme_nsfe_type || type == gme_gbs_type ||
           type == gme_sap_type || type == gme_kss_type || type == gme_hes_type;
}

std::optional<LoopLength> detected_loop(const LoopRecorder& rec) {
    const LoopMatch m = find_loop(
        rec.frames(), rec.frames_for_ms(loop_min_period_ms), rec.frames_for_ms(loop_min_span_ms));
    if (!m.found()) {
        return std::nullopt;
    }
    const long intro = rec.frame_ms(m.start);
    return looped_length(intro, rec.frame_ms(m.start + m.period) - intro);
}

// Emulates `subtune` (1-based) from the start and records its register writes. Returns the end
// for a subtrack that ends by itself (no fade), intro + 2 loops + fade once a loop is detected,
// and the 150 s fallback when neither happens within the cap (600 s, or 150 s for formats without
// loop detection). length_ms is 0 when the emulation fails or `token` moves on.
LoopLength probe_gme_length(const std::vector<std::uint8_t>& bytes,
                            int subtune,
                            const std::atomic<std::uint64_t>& token,
                            std::uint64_t mine) {
    Music_Emu* emu = nullptr;
    if (gme_open_data(
            bytes.data(), static_cast<long>(bytes.size()), &emu, static_cast<int>(sample_rate)) !=
            nullptr ||
        emu == nullptr) {
        return {};
    }
    const std::unique_ptr<Music_Emu, void (*)(Music_Emu*)> owner(emu, gme_delete);
    LoopRecorder rec;
    const LoopRecordingScope scope(rec);
    const int track = (subtune > 0 && subtune <= gme_track_count(emu)) ? subtune - 1 : 0;
    if (gme_start_track(emu, track) != nullptr) {
        return {};
    }
    const bool loops = detects_loops(emu);
    const long cap = loops ? loop_detect_cap_ms : loop_fallback_ms;
    long next_check = loop_check_interval_ms;
    std::vector<short> buf(4096);
    while (gme_tell(emu) < cap) {
        if (token.load() != mine ||
            gme_play(emu, static_cast<int>(buf.size()), buf.data()) != nullptr) {
            return {};
        }
        rec.mark(gme_tell(emu));
        if (gme_track_ended(emu) != 0) {
            LoopLength ended;
            ended.length_ms = gme_tell(emu);
            return ended;
        }
        if (loops && gme_tell(emu) >= next_check) {
            next_check += loop_check_interval_ms;
            if (const auto found = detected_loop(rec)) {
                return *found;
            }
        }
    }
    return fallback_length();
}

} // namespace

void ShellAudioEngine::request_length_probe_locked(std::size_t member, int subtune) {
    const std::uint64_t entry = probe_token_.load();
    length_probe_pending_ = true;
    {
        std::lock_guard<std::mutex> lock(probe_mutex_);
        if (probe_queued_entry_ != entry) {
            queue_entry_probes_locked(entry);
        }
        // The requested subtrack goes first.
        const auto it =
            std::find_if(probe_jobs_.begin(), probe_jobs_.end(), [&](const ProbeJob& j) {
                return j.member == member && j.subtune == subtune;
            });
        if (it != probe_jobs_.end() && it != probe_jobs_.begin()) {
            ProbeJob job = std::move(*it);
            probe_jobs_.erase(it);
            probe_jobs_.push_front(std::move(job));
        }
        if (!probe_thread_.joinable() && !probe_shutdown_) {
            probe_thread_ = std::thread([this]() { probe_loop(); });
        }
    }
    probe_cv_.notify_one();
}

// Queues every game-music subtrack of the entry without a stored length, in item order. Called
// with mutex_ and probe_mutex_ held.
void ShellAudioEngine::queue_entry_probes_locked(std::uint64_t entry) {
    probe_jobs_.clear();
    probe_queued_entry_ = entry;
    std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> shared(members_.size());
    for (const MediaItem& it : items_) {
        if (it.member >= members_.size() ||
            (!is_gme_ext(members_[it.member].ext) && members_[it.member].ext != L"SID")) {
            continue;
        }
        const MediaMember& m = members_[it.member];
        const auto sub = static_cast<std::size_t>(it.subtune - 1);
        if (sub < m.lengths_ms.size() && m.lengths_ms[sub] > 0) {
            continue; // stored or already measured
        }
        if (!shared[it.member]) {
            shared[it.member] = std::make_shared<const std::vector<std::uint8_t>>(m.bytes);
        }
        probe_jobs_.push_back(
            ProbeJob{entry, it.member, it.subtune, m.ext == L"SID", shared[it.member]});
    }
}

void ShellAudioEngine::probe_loop() {
    while (true) {
        ProbeJob job;
        {
            std::unique_lock<std::mutex> lock(probe_mutex_);
            probe_running_ = false;
            probe_cv_.wait(lock, [&]() { return probe_shutdown_ || !probe_jobs_.empty(); });
            if (probe_shutdown_) {
                return;
            }
            job = std::move(probe_jobs_.front());
            probe_jobs_.pop_front();
            probe_running_ = true;
        }
        if (job.entry != probe_token_.load() || !job.bytes) {
            continue;
        }
        const LoopLength result =
            job.sid
                ? probe_sid_length(*job.bytes, job.subtune, sample_rate, probe_token_, job.entry)
                : probe_gme_length(*job.bytes, job.subtune, probe_token_, job.entry);
        if (result.length_ms > 0) {
            apply_probed_length(job, result);
        }
    }
}

bool ShellAudioEngine::probes_idle() {
    std::lock_guard<std::mutex> lock(probe_mutex_);
    return probe_jobs_.empty() && !probe_running_;
}

// Stores a measured length (and its fade) for the entry's item table; when it is the playing
// item, it also becomes the track duration and the emulator's fade.
void ShellAudioEngine::apply_probed_length(const ProbeJob& job, const LoopLength& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (job.entry != probe_token_.load() || job.member >= members_.size()) {
        return;
    }
    MediaMember& m = members_[job.member];
    const auto sub = static_cast<std::size_t>(job.subtune - 1);
    if (m.lengths_ms.size() <= sub) {
        m.lengths_ms.resize(sub + 1, 0U);
    }
    if (m.measured.size() <= sub) {
        m.measured.resize(sub + 1);
    }
    m.lengths_ms[sub] = static_cast<std::uint32_t>(result.length_ms);
    m.measured[sub] = result;
    const bool playing = current_item_ < items_.size() &&
                         items_[current_item_].member == job.member &&
                         items_[current_item_].subtune == job.subtune;
    if (!playing ||
        (active_decoder_ != ActiveDecoder::gme && active_decoder_ != ActiveDecoder::sid)) {
        metadata_dirty_.store(true);
        return;
    }
    length_probe_pending_ = false;
    seek_before_length_known_ = false;
    track_.duration_sec = std::max(1, static_cast<int>((result.length_ms + 999) / 1000));
    duration_sec_.store(track_.duration_sec);
    apply_fade_locked();
    if (hold_at_end_) { // a seek ran past the end: the bar sits at the measured end
        played_frames_.store(static_cast<std::uint64_t>(result.length_ms) * sample_rate / 1000U);
    }
    if (current_track_idx_ < playlist_.size()) {
        playlist_[current_track_idx_].duration_sec = track_.duration_sec;
    }
    metadata_dirty_.store(true);
}

// Sets the measured fade-out of the playing game-music subtrack on its emulator (start_track and
// a backward seek clear it). Called with mutex_ held.
// Fades the cRSID output out from the measured fade start (cRSID has no fade of its own).
void ShellAudioEngine::apply_sid_fade(std::int16_t* stereo, std::size_t frames) const noexcept {
    if (sid_fade_start_ms_ <= 0) {
        return;
    }
    const std::uint64_t start = played_frames_.load();
    for (std::size_t i = 0; i < frames; ++i) {
        const long t_ms = static_cast<long>((start + i) * 1000U / sample_rate);
        const double g = fade_gain(t_ms, sid_fade_start_ms_, loop_fade_ms);
        stereo[2 * i] = static_cast<std::int16_t>(std::lround(stereo[2 * i] * g));
        stereo[2 * i + 1] = static_cast<std::int16_t>(std::lround(stereo[2 * i + 1] * g));
    }
}

void ShellAudioEngine::apply_fade_locked() noexcept {
    sid_fade_start_ms_ = 0;
    if (current_item_ >= items_.size() || items_[current_item_].member >= members_.size()) {
        return;
    }
    const MediaItem& it = items_[current_item_];
    const auto sub = static_cast<std::size_t>(it.subtune - 1);
    const std::vector<LoopLength>& measured = members_[it.member].measured;
    const long fade_start = sub < measured.size() ? measured[sub].fade_start_ms : 0;
    if (active_decoder_ == ActiveDecoder::sid) {
        sid_fade_start_ms_ = fade_start; // applied to the cRSID output in render_pcm_block
        return;
    }
    if (active_decoder_ != ActiveDecoder::gme || !decoders_ || !decoders_->gme_ctx) {
        return;
    }
    if (fade_start > 0) {
        gme_set_fade_msecs(decoders_->gme_ctx.get(),
                           static_cast<int>(measured[sub].fade_start_ms),
                           static_cast<int>(loop_fade_ms));
    }
}

void ShellAudioEngine::stop_probe_thread() {
    probe_token_.fetch_add(1); // ends a running probe at its next chunk
    {
        std::lock_guard<std::mutex> lock(probe_mutex_);
        probe_shutdown_ = true;
    }
    probe_cv_.notify_all();
    if (probe_thread_.joinable()) {
        probe_thread_.join();
    }
}

} // namespace pmnfo
