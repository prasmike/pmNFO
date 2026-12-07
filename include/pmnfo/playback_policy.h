#pragma once

#include "pmnfo/settings.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmnfo {

// Upper bound for a single in-memory track (download, archive entry or inflated data).
constexpr std::uint64_t max_track_bytes = 32ULL * 1024ULL * 1024ULL;

enum class AudioFormatFamily { unknown = 0, openmpt, sid, gme, miniaudio };

// Why a playlist entry is currently not playable.
enum class EntryBlockReason { none = 0, load_failed, remote_disabled };

// What to do before fetching a web (http/https) source.
enum class RemoteDecision { play, prompt, skip };

struct ZipEntryInfo {
    std::wstring name;
    std::uint64_t uncompressed_size = 0;
    bool is_directory = false;
};

// Upper-case suffix extension of a path, file name or URL (query string ignored).
std::wstring upper_suffix_ext(std::wstring_view path_or_name);

// True for a playlist file the player reads: .m3u, .m3u8 or .pls in any letter case.
bool is_playlist_file_name(std::wstring_view path_or_name);

AudioFormatFamily audio_format_family(std::wstring_view upper_ext) noexcept;

// Audio extension of a name: the suffix when it is a known audio format, otherwise an Amiga
// style prefix ("mod.title" -> "MOD") when that is known, otherwise the raw suffix.
std::wstring detect_audio_ext(std::wstring_view path_or_name);

bool is_remote_source(std::wstring_view path) noexcept;
// True for an entry a playlist loaded from the web may list: only http:// and https:// URLs (the
// same rule as is_remote_source). Drive, relative and UNC paths (\\host\share) and file: URLs
// are rejected, so a web playlist can never make pmNFO open a local file or a network share.
bool accept_online_playlist_entry(std::wstring_view entry) noexcept;

// File name shown for a web source: the last path segment without query/fragment, with %XX
// escapes decoded as UTF-8 (an invalid escape run is kept as written).
std::wstring display_name_from_url(std::wstring_view url);

// Indices of archive entries worth decoding, best candidates first: entries with a known
// audio extension in archive order, then entries with an unknown extension in archive order.
// Directories, macOS metadata, empty, oversized and obvious non-audio files are dropped.
std::vector<std::size_t> rank_zip_candidates(const std::vector<ZipEntryInfo>& entries);
// True when the data starts with a ZIP local-file header or an empty archive's end record.
bool has_zip_signature(const std::uint8_t* data, std::size_t size) noexcept;

// Upper-case audio extension of a local file: "ZIP" when its content is a ZIP archive (so a file
// named "mp3.zip" or "mod.x" holding an archive is not taken for an Amiga-prefixed module or
// MP3), otherwise detect_audio_ext of the name. `head` is the first bytes of the file.
std::wstring
content_audio_ext(std::wstring_view path_or_name, const std::uint8_t* head, std::size_t size);

// True when the name (or path) has a supported music extension or Amiga prefix.
bool is_music_name(std::wstring_view path_or_name);
// True when the archive holds at least one member with a music extension (a ZIP of NFOs or
// images is not music, although rank_zip_candidates would still try its unknown members).
bool zip_has_music(const std::vector<ZipEntryInfo>& entries);

// Next entry after `current` (wrapping, `current` itself checked last) that is not blocked.
std::optional<std::size_t>
next_playable_index(const std::vector<EntryBlockReason>& states, std::size_t current, bool forward);

// Random playable entry, preferring one other than `current`.
std::optional<std::size_t> pick_random_playable(const std::vector<EntryBlockReason>& states,
                                                std::size_t current,
                                                std::uint32_t random_value);

RemoteDecision decide_remote(OnlineMusicConsent mode) noexcept;

// Track path/URL of one M3U or PLS playlist line, or nothing for blank lines, comments, the
// "[playlist]" header and PLS metadata keys (TitleN, LengthN, NumberOfEntries, Version).
std::optional<std::string> parse_playlist_line(std::string_view line);

// "HTTP <code> <reason phrase>", e.g. "HTTP 503 Service Unavailable" ("HTTP 418" if unknown).
std::wstring http_status_text(unsigned int status_code);

// Statuses worth retrying after a short delay: 408, 429, 500, 502, 503, 504.
bool is_retryable_http_status(unsigned int status_code) noexcept;

// A body is complete when no Content-Length was declared or exactly that many bytes arrived.
bool is_body_complete(std::uint64_t received, std::optional<std::uint64_t> declared) noexcept;

// Absolute URL for a redirect `location` (absolute, scheme-relative, host-relative or
// path-relative) issued for `base_url`; empty when it cannot be resolved to http/https.
std::wstring resolve_redirect(std::wstring_view base_url, std::wstring_view location);

// Song count and 1-based start song from a PSID/RSID header; nothing when the data is not a
// SID file. The start song falls back to 1 when it is 0 or above the song count.
struct SidHeaderInfo {
    int songs = 1;
    int start_song = 1;
};
std::optional<SidHeaderInfo> parse_sid_header(const std::uint8_t* data, std::size_t size) noexcept;

// One playable song inside a playlist entry: a member file (index into the entry's member list)
// and its 1-based subtune.
struct MediaItem {
    std::size_t member = 0;
    int subtune = 1;
};

// Items of all members in order: member 0 subtunes 1..n, then member 1 subtunes 1..m, and so on
// Counts below 1 count as 1.
std::vector<MediaItem> build_media_items(const std::vector<int>& subtune_counts);

// Item to play after `current` ends: the next item in linear order (next subtune of the same
// member, or the first subtune of the next member); nothing after the last item.
std::optional<std::size_t> next_linear_item(const std::vector<MediaItem>& items,
                                            std::size_t current) noexcept;

// Now-playing title of an item (never the archive name): `subtrack` (the title the file stores
// for this subtune) when there is one, otherwise `base` (the tune, game or tag title, or the
// file name), followed by " #<subtune>" when the file has several subtunes.
std::wstring
item_title(const std::wstring& base, const std::wstring& subtrack, int subtune, int subtune_count);

} // namespace pmnfo
