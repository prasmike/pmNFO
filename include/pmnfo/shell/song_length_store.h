#pragma once

#include "pmnfo/sid_lengths.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace pmnfo {

enum class SongLengthState { not_installed, loading, ready, downloading, failed };

struct SongLengthStatus {
    SongLengthState state = SongLengthState::not_installed;
    std::size_t tunes = 0;
    std::wstring updated; // yyyy-mm-dd of the installed file
    std::wstring error;   // reason of the last failed download
};

// Settings text for the "SID Song Lengths" row.
std::wstring describe_song_length_status(const SongLengthStatus& status);

// Owns the HVSC song length database: loads it in the background from AppData (falling back
// to a copy next to pmNFO.exe) and downloads/updates it on request. A failed update keeps the
// installed file and the loaded database.
class SongLengthStore {
  public:
    static constexpr const wchar_t* hvsc_url =
        L"https://www.hvsc.c64.org/download/C64Music/DOCUMENTS/Songlengths.md5";

    SongLengthStore(std::wstring appdata_path, std::wstring exe_side_path);
    ~SongLengthStore();
    SongLengthStore(const SongLengthStore&) = delete;
    SongLengthStore& operator=(const SongLengthStore&) = delete;

    static std::wstring default_appdata_path();
    static std::wstring default_exe_side_path();

    void start_load();
    // Returns false while another load or download is running.
    bool start_download(const std::wstring& url = hvsc_url);
    bool busy() const noexcept {
        return busy_.load();
    }
    SongLengthStatus status() const;
    std::shared_ptr<const SidLengthDb> database() const;
    // True once after the status or the database changed.
    bool consume_changed() noexcept {
        return changed_.exchange(false);
    }

    // Downloads `url`, validates it as a song length database and atomically replaces
    // `target` (write to "<target>.tmp", then move). `target` is untouched on failure.
    static std::shared_ptr<const SidLengthDb>
    download_and_install(const std::wstring& url,
                         const std::wstring& target,
                         std::wstring& error,
                         const std::atomic<std::uint64_t>* cancel_gen = nullptr,
                         std::uint64_t expected_gen = 0);

  private:
    bool begin_job(SongLengthState state);
    void finish_job(std::shared_ptr<const SidLengthDb> db,
                    const std::wstring& source_path,
                    const std::wstring& error);
    void join_worker();

    std::wstring appdata_path_;
    std::wstring exe_side_path_;
    mutable std::mutex mutex_;
    SongLengthStatus status_;
    std::shared_ptr<const SidLengthDb> db_;
    std::thread worker_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> changed_{false};
    std::atomic<std::uint64_t> cancel_gen_{0};
};

} // namespace pmnfo
