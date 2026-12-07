#include "pmnfo/playback_policy.h"
#include "test_support.h"

#include <optional>
#include <vector>

using pmnfo::AudioFormatFamily;
using pmnfo::EntryBlockReason;
using pmnfo::OnlineMusicConsent;
using pmnfo::RemoteDecision;
using pmnfo::ZipEntryInfo;

namespace {

void test_extension_detection() {
    TEST_ASSERT(pmnfo::upper_suffix_ext(L"C:\\music\\song.Mod") == L"MOD");
    TEST_ASSERT(pmnfo::upper_suffix_ext(L"https://host/a/b.xm?dl=1") == L"XM");
    TEST_ASSERT(pmnfo::upper_suffix_ext(L"noext").empty());
    TEST_ASSERT(pmnfo::upper_suffix_ext(L"dir.v2/file").empty());

    TEST_ASSERT(pmnfo::is_playlist_file_name(L"C:\\music\\mix.m3u"));
    TEST_ASSERT(pmnfo::is_playlist_file_name(L"radio.PLS"));
    TEST_ASSERT(pmnfo::is_playlist_file_name(L"set.M3u8"));
    TEST_ASSERT(pmnfo::is_playlist_file_name(L"sid.m3u"));
    TEST_ASSERT(!pmnfo::is_playlist_file_name(L"list.txt"));
    TEST_ASSERT(!pmnfo::is_playlist_file_name(L"m3u.nfo"));
    TEST_ASSERT(!pmnfo::is_playlist_file_name(L"C:\\a.m3u\\readme"));
    TEST_ASSERT(!pmnfo::is_playlist_file_name(L"mix.m3u.zip"));
    TEST_ASSERT(!pmnfo::is_playlist_file_name(L""));
    TEST_ASSERT(pmnfo::detect_audio_ext(L"tune.s3m") == L"S3M");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mods/mod.Space Debris") == L"MOD");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"xm.title") == L"XM");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"readme.txt") == L"TXT");
    // Playlist, archive and document suffixes are not overridden by the prefix rule.
    TEST_ASSERT(pmnfo::detect_audio_ext(L"C:\\lists\\sid.m3u") == L"M3U");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mod.m3u8") == L"M3U8");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"SID.pls") == L"PLS");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mod.nfo") == L"NFO");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mod.zip") == L"ZIP");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mod.gz") == L"GZ");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"mod.fixture") == L"MOD");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"MOD.title") == L"MOD");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"sid.x") == L"SID");
    TEST_ASSERT(pmnfo::detect_audio_ext(L"song.sid") == L"SID");
    TEST_ASSERT(!pmnfo::is_music_name(L"sid.m3u"));
    TEST_ASSERT(!pmnfo::is_music_name(L"mod.nfo"));

    TEST_ASSERT(pmnfo::audio_format_family(L"IT") == AudioFormatFamily::openmpt);
    TEST_ASSERT(pmnfo::audio_format_family(L"SID") == AudioFormatFamily::sid);
    TEST_ASSERT(pmnfo::audio_format_family(L"VGZ") == AudioFormatFamily::gme);
    TEST_ASSERT(pmnfo::audio_format_family(L"FLAC") == AudioFormatFamily::miniaudio);
    TEST_ASSERT(pmnfo::audio_format_family(L"ZIP") == AudioFormatFamily::unknown);
    TEST_ASSERT(pmnfo::audio_format_family(L"") == AudioFormatFamily::unknown);

    TEST_ASSERT(pmnfo::is_remote_source(L"https://example.org/a.mod"));
    TEST_ASSERT(pmnfo::is_remote_source(L"http://example.org/a.mod"));
    TEST_ASSERT(!pmnfo::is_remote_source(L"C:\\https\\a.mod"));
    TEST_ASSERT(!pmnfo::is_remote_source(L"ftp://example.org/a.mod"));
}

void test_zip_candidate_ranking() {
    const std::vector<ZipEntryInfo> entries = {
        {L"__MACOSX/._song.mod", 4096, false},
        {L"music/", 0, true},
        {L"readme.txt", 200, false},
        {L"music/._song.mod", 4096, false},
        {L"music/empty.xm", 0, false},
        {L"music/huge.it", pmnfo::max_track_bytes + 1, false},
        {L"music/mystery.bin", 9000, false},
        {L"music/song.mod", 120000, false},
        {L"music/mod.amiga", 90000, false},
        {L"music/.DS_Store", 6000, false},
    };
    const std::vector<std::size_t> ranked = pmnfo::rank_zip_candidates(entries);
    TEST_ASSERT_EQ(ranked.size(), 3u);
    TEST_ASSERT_EQ(ranked[0], 7u);
    TEST_ASSERT_EQ(ranked[1], 8u);
    TEST_ASSERT_EQ(ranked[2], 6u);

    TEST_ASSERT(pmnfo::rank_zip_candidates({}).empty());
    TEST_ASSERT(pmnfo::rank_zip_candidates({{L"__MACOSX/._a.xm", 10, false}}).empty());
}

void test_next_playable_index() {
    const auto none = EntryBlockReason::none;
    const auto failed = EntryBlockReason::load_failed;
    const auto remote = EntryBlockReason::remote_disabled;

    TEST_ASSERT(!pmnfo::next_playable_index({}, 0, true).has_value());

    const std::vector<EntryBlockReason> mixed = {none, failed, remote, none, failed};
    TEST_ASSERT(pmnfo::next_playable_index(mixed, 0, true) == std::optional<std::size_t>(3));
    TEST_ASSERT(pmnfo::next_playable_index(mixed, 3, true) == std::optional<std::size_t>(0));
    TEST_ASSERT(pmnfo::next_playable_index(mixed, 0, false) == std::optional<std::size_t>(3));
    TEST_ASSERT(pmnfo::next_playable_index(mixed, 3, false) == std::optional<std::size_t>(0));
    TEST_ASSERT(pmnfo::next_playable_index(mixed, 42, true) == std::optional<std::size_t>(3));

    const std::vector<EntryBlockReason> single = {none, failed, failed};
    TEST_ASSERT(pmnfo::next_playable_index(single, 0, true) == std::optional<std::size_t>(0));

    const std::vector<EntryBlockReason> all_blocked = {remote, remote, failed};
    TEST_ASSERT(!pmnfo::next_playable_index(all_blocked, 0, true).has_value());
    TEST_ASSERT(!pmnfo::next_playable_index(all_blocked, 1, false).has_value());
}

void test_pick_random_playable() {
    const auto none = EntryBlockReason::none;
    const auto remote = EntryBlockReason::remote_disabled;

    const std::vector<EntryBlockReason> states = {remote, none, remote, none};
    for (std::uint32_t r = 0; r < 16; ++r) {
        const auto pick = pmnfo::pick_random_playable(states, 1, r);
        TEST_ASSERT(pick == std::optional<std::size_t>(3));
    }
    const auto from_blocked = pmnfo::pick_random_playable(states, 0, 7);
    TEST_ASSERT(from_blocked.has_value());
    TEST_ASSERT(states[*from_blocked] == none);

    TEST_ASSERT(pmnfo::pick_random_playable({remote, none}, 1, 5) == std::optional<std::size_t>(1));
    TEST_ASSERT(!pmnfo::pick_random_playable({remote, remote}, 0, 3).has_value());
    TEST_ASSERT(!pmnfo::pick_random_playable({}, 0, 3).has_value());
}

void test_decide_remote() {
    TEST_ASSERT(pmnfo::decide_remote(OnlineMusicConsent::always_allow) == RemoteDecision::play);
    TEST_ASSERT(pmnfo::decide_remote(OnlineMusicConsent::allow_once) == RemoteDecision::prompt);
    TEST_ASSERT(pmnfo::decide_remote(OnlineMusicConsent::disabled_skip) == RemoteDecision::skip);
}

void test_parse_playlist_line() {
    using pmnfo::parse_playlist_line;
    TEST_ASSERT(!parse_playlist_line("").has_value());
    TEST_ASSERT(!parse_playlist_line("   \r").has_value());
    TEST_ASSERT(!parse_playlist_line("#EXTM3U").has_value());
    TEST_ASSERT(!parse_playlist_line("[playlist]").has_value());
    TEST_ASSERT(!parse_playlist_line("Title1=Some Tune").has_value());
    TEST_ASSERT(!parse_playlist_line("Length1=-1").has_value());
    TEST_ASSERT(!parse_playlist_line("NumberOfEntries=2").has_value());
    TEST_ASSERT(!parse_playlist_line("Version=2").has_value());
    TEST_ASSERT(parse_playlist_line("File1=https://example.org/a.xm\r") ==
                std::optional<std::string>("https://example.org/a.xm"));
    TEST_ASSERT(parse_playlist_line("file12= music\\b.mod") ==
                std::optional<std::string>("music\\b.mod"));
    TEST_ASSERT(!parse_playlist_line("File3=").has_value());
    TEST_ASSERT(parse_playlist_line("  songs/tune.s3m  ") ==
                std::optional<std::string>("songs/tune.s3m"));
    TEST_ASSERT(parse_playlist_line("http://host/get?id=5&fmt=mod") ==
                std::optional<std::string>("http://host/get?id=5&fmt=mod"));
}

void test_http_helpers() {
    TEST_ASSERT(pmnfo::http_status_text(503) == L"HTTP 503 Service Unavailable");
    TEST_ASSERT(pmnfo::http_status_text(404) == L"HTTP 404 Not Found");
    TEST_ASSERT(pmnfo::http_status_text(429) == L"HTTP 429 Too Many Requests");
    TEST_ASSERT(pmnfo::http_status_text(418) == L"HTTP 418");

    for (const unsigned int code : {408U, 429U, 500U, 502U, 503U, 504U}) {
        TEST_ASSERT(pmnfo::is_retryable_http_status(code));
    }
    for (const unsigned int code : {200U, 301U, 400U, 401U, 403U, 404U, 410U, 501U}) {
        TEST_ASSERT(!pmnfo::is_retryable_http_status(code));
    }

    TEST_ASSERT(pmnfo::is_body_complete(500, std::nullopt));
    TEST_ASSERT(pmnfo::is_body_complete(500, std::optional<std::uint64_t>(500)));
    TEST_ASSERT(!pmnfo::is_body_complete(300, std::optional<std::uint64_t>(500)));
    TEST_ASSERT(!pmnfo::is_body_complete(600, std::optional<std::uint64_t>(500)));
}

void test_resolve_redirect() {
    using pmnfo::resolve_redirect;
    TEST_ASSERT(resolve_redirect(L"https://host/a/b.zip", L"http://cdn.example/x.zip") ==
                L"http://cdn.example/x.zip");
    TEST_ASSERT(resolve_redirect(L"https://host/a/b.zip", L"//mirror.example/x.zip") ==
                L"https://mirror.example/x.zip");
    TEST_ASSERT(resolve_redirect(L"https://host:8443/a/b.zip?x=1", L"/files/c.zip") ==
                L"https://host:8443/files/c.zip");
    TEST_ASSERT(resolve_redirect(L"https://host/a/b.zip", L"c.zip") == L"https://host/a/c.zip");
    TEST_ASSERT(resolve_redirect(L"https://host/a/b.zip?q=/z/", L"c.zip?d=1") ==
                L"https://host/a/c.zip?d=1");
    TEST_ASSERT(resolve_redirect(L"http://host", L"c.zip") == L"http://host/c.zip");
    TEST_ASSERT(resolve_redirect(L"https://host/a/", L"").empty());
    TEST_ASSERT(resolve_redirect(L"C:\\music\\a.zip", L"c.zip").empty());
}

// The four scenarios of the "Item title" requirement.
void test_item_title() {
    TEST_ASSERT(pmnfo::item_title(L"Commando", L"", 3, 19) == L"Commando #3");
    TEST_ASSERT(pmnfo::item_title(L"Batman", L"", 6, 11) == L"Batman #6");
    TEST_ASSERT(pmnfo::item_title(L"Game", L"Stage 1", 2, 8) == L"Stage 1");
    TEST_ASSERT(pmnfo::item_title(L"Space Debris", L"", 1, 1) == L"Space Debris");
}

void test_online_playlist_entries() {
    TEST_ASSERT(pmnfo::accept_online_playlist_entry(L"http://example.org/a.mod"));
    TEST_ASSERT(pmnfo::accept_online_playlist_entry(L"https://example.org/b.sid"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"\\\\host\\share\\x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"//host/share/x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"C:\\Music\\x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"music/x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"file:///C:/x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L"ftp://host/x.mod"));
    TEST_ASSERT(!pmnfo::accept_online_playlist_entry(L""));
}

void test_zip_content_first() {
    const std::uint8_t zip[] = {'P', 'K', 0x03, 0x04, 0x14, 0};
    const std::uint8_t empty_zip[] = {'P', 'K', 0x05, 0x06};
    const std::uint8_t mp3[] = {'I', 'D', '3', 3, 0, 0};
    TEST_ASSERT(pmnfo::has_zip_signature(zip, sizeof(zip)));
    TEST_ASSERT(pmnfo::has_zip_signature(empty_zip, sizeof(empty_zip)));
    TEST_ASSERT(!pmnfo::has_zip_signature(mp3, sizeof(mp3)));
    TEST_ASSERT(!pmnfo::has_zip_signature(zip, 3));
    // "mp3.zip": the ZIP suffix blocks the Amiga-prefix rule, and the ZIP header agrees.
    TEST_ASSERT(pmnfo::detect_audio_ext(L"C:\\music\\mp3.zip") == L"ZIP");
    TEST_ASSERT(pmnfo::content_audio_ext(L"C:\\music\\mp3.zip", zip, sizeof(zip)) == L"ZIP");
    TEST_ASSERT(pmnfo::content_audio_ext(L"mod.space_debris", mp3, sizeof(mp3)) == L"MOD");
    TEST_ASSERT(pmnfo::content_audio_ext(L"song.mp3", mp3, sizeof(mp3)) == L"MP3");
}

void test_music_detection() {
    TEST_ASSERT(pmnfo::is_music_name(L"C:\\x\\Commando.sid"));
    TEST_ASSERT(pmnfo::is_music_name(L"mod.space_debris"));
    TEST_ASSERT(pmnfo::is_music_name(L"song.MP3"));
    TEST_ASSERT(!pmnfo::is_music_name(L"readme.nfo"));
    TEST_ASSERT(!pmnfo::is_music_name(L"pack.zip"));
    std::vector<pmnfo::ZipEntryInfo> nfos = {
        {L"release.nfo", 900, false}, {L"file_id.diz", 300, false}, {L"cover.png", 5000, false}};
    TEST_ASSERT(!pmnfo::zip_has_music(nfos));
    nfos.push_back({L"music/Castlevania 3.nsf", 40000, false});
    TEST_ASSERT(pmnfo::zip_has_music(nfos));
    TEST_ASSERT(!pmnfo::zip_has_music({{L"__MACOSX/._tune.sid", 120, false}}));
}

} // namespace

void run_playback_policy_tests() {
    test_online_playlist_entries();
    test_zip_content_first();
    test_music_detection();
    test_item_title();
    test_http_helpers();
    test_resolve_redirect();
    test_parse_playlist_line();
    test_extension_detection();
    test_zip_candidate_ranking();
    test_next_playable_index();
    test_pick_random_playable();
    test_decide_remote();

    // SID header: song count and start song.
    {
        std::vector<std::uint8_t> hdr(0x7C, 0);
        hdr[0] = 'P';
        hdr[1] = 'S';
        hdr[2] = 'I';
        hdr[3] = 'D';
        hdr[0x0F] = 12;
        hdr[0x11] = 3;
        const auto info = pmnfo::parse_sid_header(hdr.data(), hdr.size());
        TEST_ASSERT(info.has_value());
        TEST_ASSERT_EQ(info->songs, 12);
        TEST_ASSERT_EQ(info->start_song, 3);
        hdr[0] = 'R';
        hdr[0x11] = 0; // start song 0 -> 1
        TEST_ASSERT_EQ(pmnfo::parse_sid_header(hdr.data(), hdr.size())->start_song, 1);
        hdr[0x11] = 40; // beyond the song count -> 1
        TEST_ASSERT_EQ(pmnfo::parse_sid_header(hdr.data(), hdr.size())->start_song, 1);
        hdr[0x0F] = 0; // zero songs -> 1
        TEST_ASSERT_EQ(pmnfo::parse_sid_header(hdr.data(), hdr.size())->songs, 1);
        hdr[0] = 'X';
        TEST_ASSERT(!pmnfo::parse_sid_header(hdr.data(), hdr.size()).has_value());
        TEST_ASSERT(!pmnfo::parse_sid_header(hdr.data(), 8).has_value());
    }

    // Flattened items and linear play-through: a.sid (3 subtunes), b.sid (2 subtunes).
    {
        const std::vector<pmnfo::MediaItem> items = pmnfo::build_media_items({3, 2});
        TEST_ASSERT_EQ(items.size(), 5U);
        TEST_ASSERT_EQ(items[3].member, 1U);
        TEST_ASSERT_EQ(items[3].subtune, 1);
        TEST_ASSERT(pmnfo::next_linear_item(items, 0) == 1U);        // a#1 -> a#2
        TEST_ASSERT(pmnfo::next_linear_item(items, 2) == 3U);        // a#3 -> b#1
        TEST_ASSERT(pmnfo::next_linear_item(items, 3) == 4U);        // b#1 -> b#2
        TEST_ASSERT(!pmnfo::next_linear_item(items, 4).has_value()); // last item
        TEST_ASSERT(!pmnfo::next_linear_item(items, 9).has_value()); // out of range
        // A single multi-track file walks its own subtunes.
        const std::vector<pmnfo::MediaItem> single = pmnfo::build_media_items({12});
        TEST_ASSERT_EQ(single.size(), 12U);
        TEST_ASSERT(pmnfo::next_linear_item(single, 2) == 3U);
        TEST_ASSERT(!pmnfo::next_linear_item(single, 11).has_value());
        TEST_ASSERT(!pmnfo::next_linear_item(std::vector<pmnfo::MediaItem>{}, 0).has_value());
        // Counts below 1 still give one item.
        TEST_ASSERT_EQ(pmnfo::build_media_items({0, -3}).size(), 2U);
    }

    // Web source names: full percent-decoding as UTF-8, query/fragment dropped.
    {
        TEST_ASSERT(pmnfo::display_name_from_url(
                        L"https://x.net/nsf/F-1%20Sensation%20%281993%29%2815%20Songs%29.zip") ==
                    L"F-1 Sensation (1993)(15 Songs).zip");
        TEST_ASSERT(pmnfo::display_name_from_url(L"https://x.net/a/caf%C3%A9.mod?dl=1#x") ==
                    std::wstring(L"caf") + static_cast<wchar_t>(0xE9) + L".mod");
        TEST_ASSERT(pmnfo::display_name_from_url(L"https://x.net/100%.mod") == L"100%.mod");
        TEST_ASSERT(pmnfo::display_name_from_url(L"https://x.net/bad%FF%41.mod") ==
                    L"bad%FF%41.mod"); // invalid UTF-8 run kept as written
        TEST_ASSERT(pmnfo::display_name_from_url(L"https://x.net/%C3.mod") == L"%C3.mod");
        TEST_ASSERT(pmnfo::display_name_from_url(L"https://x.net/") == L"");
    }
}
