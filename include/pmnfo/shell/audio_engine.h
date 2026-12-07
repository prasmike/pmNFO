#pragma once

#include "pmnfo/loop_detect.h"
#include "pmnfo/playback_policy.h"
#include "pmnfo/settings.h"
#include "pmnfo/sid_lengths.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace pmnfo {

struct TrackMetadata {
    std::wstring title;
    std::wstring artist;
    std::wstring format;
    std::wstring source_url;     // plain path or URL of the playlist entry
    std::wstring archive_member; // file inside the archive the item comes from, else empty
    std::wstring album;          // album tag (MP3, OGG, FLAC, WAV), else empty
    int duration_sec = 0;
};

// Position inside the current playlist entry (SID subtunes, GME tracks, ZIP members).
struct ItemState {
    std::size_t current = 0; // 0-based
    std::size_t count = 0;
    std::wstring label;
};

struct PlaylistEntryInfo {
    std::wstring path;
    std::wstring display_title;
    // Title shown before any decode attempt; restored when loading the entry fails.
    std::wstring source_title;
    std::wstring artist;
    int duration_sec = 0;
    bool is_remote = false;
    bool metadata_loaded = false;
    EntryBlockReason block_reason = EntryBlockReason::none;
    // Human-readable reason for block_reason (e.g. "HTTP 503 Service Unavailable").
    std::wstring block_detail;
};

class ShellAudioEngine {
  public:
    ShellAudioEngine();
    ~ShellAudioEngine();

    ShellAudioEngine(const ShellAudioEngine&) = delete;
    ShellAudioEngine& operator=(const ShellAudioEngine&) = delete;

    bool play(const Settings& settings);
    void pause();
    void stop();
    bool play_index(const Settings& settings, std::size_t index);
    bool seek_ratio(float ratio);
    // Clears the playlist and loads it again on the playlist thread. allow_remote_fetch lets
    // this one request download an online playlist even while the fetch gate is closed.
    void reload_playlist(const Settings& settings, bool allow_remote_fetch = false);
    // True while the playlist thread is reading, probing or downloading a playlist.
    bool is_playlist_loading() const noexcept {
        return playlist_loading_.load();
    }
    // True once after a playlist load finished and its entries were swapped in.
    bool consume_playlist_ready() noexcept {
        return playlist_ready_.exchange(false);
    }

    void set_volume(int percent) noexcept;
    int volume() const noexcept {
        return volume_percent_.load();
    }

    // Gate for downloading a remote (http/https) playlist file. While false, an online playlist
    // source is not fetched and the playlist stays empty.
    void set_remote_fetch_allowed(bool allowed) noexcept {
        remote_fetch_allowed_.store(allowed);
    }

    bool is_playing() const noexcept {
        return playing_.load();
    }
    bool is_loading() const noexcept {
        return loading_.load();
    }
    bool consume_metadata_changed() noexcept {
        return metadata_dirty_.exchange(false);
    }
    bool has_active_decoder() const noexcept;
    bool consume_track_finished() noexcept {
        return track_finished_.exchange(false);
    }
    // True once after an entry failed to load (the entry is then marked load_failed).
    bool consume_load_failed() noexcept {
        return load_failed_.exchange(false);
    }
    float current_rms() const noexcept {
        return current_rms_.load();
    }
    int elapsed_seconds() const noexcept {
        return static_cast<int>(played_frames_.load() / 44100ULL);
    }
    float progress_ratio() const noexcept;
    TrackMetadata track_info() const;
    std::vector<PlaylistEntryInfo> playlist_snapshot(const Settings& settings);
    std::size_t playlist_size(const Settings& settings);
    std::size_t current_track_index() const noexcept;
    bool is_entry_remote(const Settings& settings, std::size_t index);
    EntryBlockReason entry_block_reason(const Settings& settings, std::size_t index);
    std::wstring entry_display_name(const Settings& settings, std::size_t index);

    // Next playable entry after `from` (random among playable ones when shuffling forward);
    // empty when every entry is blocked.
    std::optional<std::size_t>
    next_playable(const Settings& settings, std::size_t from, bool forward);
    void block_entry(std::size_t index, EntryBlockReason reason, const std::wstring& detail = {});
    void clear_blocks(EntryBlockReason reason);
    // Marks every web entry as remote_disabled; returns the number of entries marked.
    std::size_t block_remote_entries(const Settings& settings);

    // Why the last playlist fetch failed (empty when it succeeded).
    std::wstring playlist_error() const;

    // Items of the current entry: select one (0-based), step with wrap-around, or continue
    // with the next ZIP member's default subtune when an item ends (false: entry finished).
    ItemState item_state() const;
    bool select_item(std::size_t index);
    bool step_item(int delta);
    bool advance_within_entry();
    // HVSC song length database used for SID durations (nullptr: 3:00 fallback). Durations of
    // local SID playlist entries are recomputed on the playlist thread.
    void set_sid_length_db(std::shared_ptr<const SidLengthDb> db);

    static float run_headless_audio_test(const wchar_t* source_arg, std::wstring& error);
    struct HeadlessItemReport {
        std::vector<std::wstring> labels;       // "label (m:ss)" per item
        std::vector<std::wstring> play_through; // labels visited by advance_within_entry
        std::size_t start = 0;                  // item selected when the entry loads
        int ended_after_sec = -1;               // seconds until the selected item ended
        long next_item = -1;                    // item started on end, -1 = next playlist entry
        std::vector<float> level_per_sec;       // RMS of each rendered second of the play-through
        std::size_t selected = 0;
        std::wstring source; // Track Information source of the selected item
        std::wstring member; // its archive member ("" for a plain file)
        std::wstring title;  // Track Information fields of the selected item
        std::wstring artist;
        std::wstring album;
        std::wstring format;
        float rms = 0.0f;
        // --seek: after 2 s the item is sought to `seek_ratio`, then played for `wait_sec`
        // seconds in real time (the length probe runs meanwhile).
        float seek_ratio = -1.0f;   // input; negative: no seek
        int wait_sec = 2;           // input: seconds played after the seek (1..30)
        bool seek_ok = false;       // seek_ratio() accepted the seek
        int seek_position_sec = -1; // elapsed seconds `wait_sec` after the seek
        int seek_duration_sec = -1; // track duration then
        bool seek_ended = false;    // the item ended within `wait_sec` after the seek
        std::size_t seek_item = 0;  // item index `wait_sec` after the seek (after advancing)
        // --lengths: item labels after the background length measurement finished.
        bool wait_lengths = false;                 // input
        std::vector<std::wstring> measured_labels; // "label (m:ss)" per item
        long lengths_wait_ms = -1;                 // time until the measurement finished
    };
    // Loads `source`, selects item `item` (0-based) and renders two seconds of audio; optionally
    // uses a song length database file.
    // Loads `source_arg` as the playlist, starts item 0 and, on this thread, reads the track
    // information and progress in a loop (as the window does every frame) until it plays.
    // Reports the longest single read and the load time; false when it never plays.
    static bool run_headless_load_stall(const wchar_t* source_arg, std::wstring& report);
    static bool run_headless_item_test(const wchar_t* source_arg,
                                       std::size_t item,
                                       const wchar_t* songlengths_path,
                                       HeadlessItemReport& report,
                                       std::wstring& error);
    void play_selected_to_end(HeadlessItemReport& report);
    void seek_and_report(HeadlessItemReport& report);
    // Loads `source` as a playlist through the playlist thread; reports how long the
    // non-blocking request took and how many entries arrived.
    static bool run_headless_playlist_test(const wchar_t* source_arg,
                                           const wchar_t* songlengths_path,
                                           double& request_ms,
                                           double& total_ms,
                                           double& metadata_ms,
                                           std::vector<std::wstring>& entries,
                                           std::wstring& error);
    // Parses a Songlengths.md5 file; nullptr when it is missing or invalid.
    static std::shared_ptr<const SidLengthDb> load_sid_length_db_file(const std::wstring& path);
    // True when the local file is music the player can take: a supported music file, or a ZIP
    // archive with a music member (used for files dropped on the window).
    static bool is_playable_music_file(const std::wstring& path);

  private:
    enum class ActiveDecoder { none = 0, openmpt, sid, gme, miniaudio };

    struct MediaMember {
        std::wstring name;
        std::wstring ext;
        std::vector<std::uint8_t> bytes;
        int subtunes = 1;
        std::vector<std::uint32_t> lengths_ms; // per subtune, 0 = unknown
        // Per subtune, from the background measurement: fade start, intro and loop
        // (length_ms 0 = not measured; intro_ms -1 = no loop).
        std::vector<LoopLength> measured;
    };
    bool collect_members(std::vector<std::uint8_t>& raw,
                         std::wstring ext,
                         std::uint64_t expected_gen,
                         bool check_cancel,
                         std::vector<MediaMember>& out,
                         bool& is_archive,
                         std::wstring& error) const;
    bool collect_zip_members(const std::vector<std::uint8_t>& zip_bytes,
                             std::uint64_t expected_gen,
                             bool check_cancel,
                             std::vector<MediaMember>& out,
                             std::wstring& error) const;
    std::optional<MediaMember> probe_member(std::vector<std::uint8_t> bytes,
                                            const std::wstring& ext_hint,
                                            const std::wstring& name) const;
    void install_members_locked(std::vector<MediaMember> members,
                                bool is_archive,
                                const std::wstring& entry_path);
    bool decode_item_locked(std::size_t item);
    void sync_entry_after_item_locked();
    std::shared_ptr<const SidLengthDb> sid_length_db() const;

    struct PlaylistBuild {
        std::vector<PlaylistEntryInfo> entries;
        std::wstring error;
    };
    struct PlaylistJob {
        std::uint64_t generation = 0;
        std::wstring key;
        std::wstring target;
        bool valid = false;
        bool refresh_sid_only = false; // recompute SID durations of the loaded playlist
    };

    void ensure_playlist_loaded(const Settings& settings);
    void request_playlist(const Settings& settings, bool allow_remote_fetch);
    PlaylistBuild build_playlist(const std::wstring& target, std::uint64_t generation) const;
    void add_playlist_entry(std::vector<PlaylistEntryInfo>& entries,
                            const std::wstring& path) const;
    void start_playlist_thread();
    void stop_playlist_thread();
    void playlist_loop();
    void refresh_sid_durations(std::uint64_t generation);
    void probe_local_entry_metadata(PlaylistEntryInfo& entry) const;
    void probe_digital_entry(PlaylistEntryInfo& entry, const std::wstring& ext) const;
    void probe_playlist_metadata(std::uint64_t generation);
    std::wstring entry_to_probe(std::size_t index, std::uint64_t generation, bool& done) const;
    bool playlist_job_waiting();
    // Duration of a local SID's start song from the song length database, when known.
    void probe_sid_db_duration(PlaylistEntryInfo& entry,
                               const std::vector<std::uint8_t>& bytes) const;
    bool load_and_decode_entry(const std::wstring& entry_path,
                               std::wstring& error,
                               std::uint64_t expected_gen = 0,
                               bool check_cancel = false);
    bool init_decoder_from_memory(const std::vector<std::uint8_t>& bytes,
                                  const std::wstring& ext_hint,
                                  const std::wstring& display_source,
                                  const std::wstring& title_hint,
                                  int subtune = 0);
    bool open_openmpt_decoder(const std::vector<std::uint8_t>& bytes,
                              const std::wstring& ext,
                              const std::wstring& display_source,
                              const std::wstring& title_hint);
    bool open_sid_decoder(const std::vector<std::uint8_t>& bytes,
                          const std::wstring& display_source,
                          const std::wstring& title_hint,
                          int subtune);
    bool open_gme_decoder(const std::vector<std::uint8_t>& bytes,
                          const std::wstring& ext,
                          const std::wstring& display_source,
                          const std::wstring& title_hint,
                          int subtune);
    bool open_miniaudio_decoder(const std::vector<std::uint8_t>& bytes,
                                const std::wstring& ext,
                                const std::wstring& display_source,
                                const std::wstring& title_hint);
    bool decode_block(std::int16_t* stereo_out, std::size_t frame_count) noexcept;
    bool decode_gme_block(std::int16_t* stereo_out, std::size_t frame_count) noexcept;
    void apply_volume_and_measure(std::int16_t* stereo_out, std::size_t frame_count) noexcept;
    struct PreparedStream;
    static std::unique_ptr<PreparedStream> prepare_local_stream(const std::wstring& local_path,
                                                                const std::wstring& ext);
    void install_local_stream_locked(PreparedStream& prepared,
                                     const std::wstring& local_path,
                                     const std::wstring& ext);
    void free_active_decoder() noexcept;
    void start_waveout_thread();
    void stop_waveout_thread();
    void waveout_loop();
    void start_loader_thread();
    void stop_loader_thread();
    void loader_loop();
    // Length probe for game-music subtracks without a stored length: a background emulation of
    // each subtrack until it ends (silence) or its loop is detected (intro + 2 loops + fade), up
    // to 600 s; without either it gets the 150 s fallback. The first request of an entry queues
    // every such subtrack of the entry (the requested one first); later requests move their
    // subtrack to the front of the queue.
    struct ProbeJob {
        std::uint64_t entry = 0; // probe_token_ when queued
        std::size_t member = 0;
        int subtune = 1;
        bool sid = false; // measured by the SID probe instead of GME
        std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    };
    void request_length_probe_locked(std::size_t member, int subtune);
    void queue_entry_probes_locked(std::uint64_t entry);
    void stop_probe_thread();
    void probe_loop();
    bool probes_idle();
    void apply_probed_length(const ProbeJob& job, const LoopLength& result);
    void apply_fade_locked() noexcept;
    void apply_sid_fade(std::int16_t* stereo, std::size_t frames) const noexcept;
    void collect_measured_labels(HeadlessItemReport& report);
    void render_pcm_block(std::int16_t* stereo_out, std::size_t frame_count) noexcept;

    struct LoadRequest {
        std::uint64_t generation = 0;
        std::size_t index = 0;
        std::wstring path;
        bool valid = false;
    };

    mutable std::mutex mutex_;
    std::vector<PlaylistEntryInfo> playlist_;
    std::wstring loaded_playlist_key_;
    std::wstring pending_playlist_key_;
    std::wstring playlist_error_;
    TrackMetadata track_{};
    std::size_t current_track_idx_ = 0;
    std::atomic<int> volume_percent_{25};
    std::atomic<bool> playing_{false};
    std::atomic<bool> loading_{false};
    std::atomic<bool> metadata_dirty_{false};
    std::atomic<bool> track_finished_{false};
    std::atomic<bool> load_failed_{false};
    std::atomic<bool> remote_fetch_allowed_{false};
    std::atomic<bool> thread_running_{false};
    std::atomic<float> current_rms_{0.0f};
    std::atomic<std::uint64_t> played_frames_{0};
    std::atomic<int> duration_sec_{0};
    std::atomic<std::uint64_t> load_gen_{0};
    std::mt19937 shuffle_rng_; // seeded once per run; used on the UI thread only
    std::mutex waveout_mutex_;
    std::thread waveout_thread_;

    std::mutex loader_mutex_;
    std::condition_variable loader_cv_;
    LoadRequest pending_load_{};
    bool loader_shutdown_ = false;
    std::thread loader_thread_;

    std::mutex probe_mutex_;
    std::condition_variable probe_cv_;
    std::deque<ProbeJob> probe_jobs_;          // guarded by probe_mutex_
    std::uint64_t probe_queued_entry_ = ~0ULL; // entry whose subtracks are queued
    bool probe_running_ = false;               // a job is being emulated (probe_mutex_)
    bool probe_shutdown_ = false;
    std::thread probe_thread_;
    std::atomic<std::uint64_t> probe_token_{0}; // bumped when the entry's members change
    bool gme_length_known_ = false;             // the format stores this subtrack's length
    std::wstring subtrack_title_;               // title the file stores for this subtune
    long sid_fade_start_ms_ = 0;                // measured fade start of the playing SID, 0 = none
    bool hold_at_end_ = false;          // a seek ran past the subtrack's end: silence, no advance
    bool length_probe_pending_ = false; // the subtrack's length is still being measured
    bool seek_before_length_known_ = false; // the user sought while it was being measured

    std::mutex playlist_job_mutex_;
    std::condition_variable playlist_cv_;
    PlaylistJob playlist_job_{};
    bool playlist_shutdown_ = false;
    std::thread playlist_thread_;
    std::atomic<std::uint64_t> playlist_gen_{0};
    std::atomic<bool> playlist_loading_{false};
    std::atomic<bool> playlist_ready_{false};
    std::atomic<bool> playlist_probing_{false}; // background tag/length probe running

    ActiveDecoder active_decoder_ = ActiveDecoder::none;
    std::vector<MediaMember> members_;
    std::vector<MediaItem> items_;
    std::size_t current_item_ = 0;
    int current_subtune_ = 1;
    bool entry_is_archive_ = false;
    std::wstring entry_path_;
    mutable std::mutex sid_db_mutex_;
    std::shared_ptr<const SidLengthDb> sid_db_;
    std::vector<std::uint8_t> track_bytes_;
    struct DecoderHandles;
    std::unique_ptr<DecoderHandles> decoders_;
    bool crsid_ready_ = false;
};

} // namespace pmnfo
