#include "pmnfo/shell/song_length_store.h"

#include "pmnfo/file_io.h"
#include "pmnfo/shell/http_download.h"

#include <windows.h>

#include <array>
#include <cwchar>
#include <string_view>
#include <utility>
#include <vector>

namespace pmnfo {
namespace {

constexpr std::size_t max_database_bytes = 32U * 1024U * 1024U;

std::shared_ptr<const SidLengthDb> parse_database(const std::vector<std::uint8_t>& bytes) {
    std::optional<SidLengthDb> db = SidLengthDb::parse(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!db.has_value()) {
        return nullptr;
    }
    return std::make_shared<const SidLengthDb>(std::move(*db));
}

// Last write date of a file as yyyy-mm-dd (UTC); empty when unavailable.
std::wstring file_date(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    SYSTEMTIME st = {};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) == FALSE ||
        FileTimeToSystemTime(&data.ftLastWriteTime, &st) == FALSE) {
        return {};
    }
    std::array<wchar_t, 16> buf = {};
    std::swprintf(buf.data(), buf.size(), L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return buf.data();
}

std::wstring with_thousands(std::size_t value) {
    std::wstring digits = std::to_wstring(value);
    for (std::size_t pos = digits.size(); pos > 3; pos -= 3) {
        digits.insert(pos - 3, 1, L',');
    }
    return digits;
}

} // namespace

std::wstring describe_song_length_status(const SongLengthStatus& status) {
    switch (status.state) {
    case SongLengthState::loading:
        return L"Loading\u2026";
    case SongLengthState::downloading:
        return L"Downloading\u2026";
    case SongLengthState::ready:
        return with_thousands(status.tunes) + L" tunes, " + status.updated + L"  • Update";
    case SongLengthState::failed:
        return L"Update failed: " + status.error;
    case SongLengthState::not_installed:
        break;
    }
    return L"Not installed  • Download";
}

SongLengthStore::SongLengthStore(std::wstring appdata_path, std::wstring exe_side_path)
    : appdata_path_(std::move(appdata_path)), exe_side_path_(std::move(exe_side_path)) {}

SongLengthStore::~SongLengthStore() {
    cancel_gen_.fetch_add(1); // aborts a running download
    join_worker();
}

std::wstring SongLengthStore::default_appdata_path() {
    const std::wstring dir = settings_directory();
    return dir.empty() ? std::wstring() : dir + L"\\Songlengths.md5";
}

std::wstring SongLengthStore::default_exe_side_path() {
    std::array<wchar_t, MAX_PATH> buf = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) {
        return {};
    }
    std::wstring path(buf.data(), len);
    const std::size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? std::wstring()
                                         : path.substr(0, slash + 1) + L"Songlengths.md5";
}

void SongLengthStore::join_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool SongLengthStore::begin_job(SongLengthState state) {
    if (busy_.exchange(true)) {
        return false;
    }
    join_worker(); // the previous job has finished; reclaim its thread
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.state = state;
    }
    changed_.store(true);
    return true;
}

void SongLengthStore::finish_job(std::shared_ptr<const SidLengthDb> db,
                                 const std::wstring& source_path,
                                 const std::wstring& error) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (db) {
            db_ = std::move(db);
            status_.tunes = db_->size();
            status_.updated = file_date(source_path);
            status_.error.clear();
        } else {
            status_.error = error;
        }
        if (!error.empty()) {
            status_.state = SongLengthState::failed;
        } else {
            status_.state = db_ ? SongLengthState::ready : SongLengthState::not_installed;
        }
    }
    busy_.store(false);
    changed_.store(true);
}

void SongLengthStore::start_load() {
    if (!begin_job(SongLengthState::loading)) {
        return;
    }
    worker_ = std::thread([this]() {
        for (const std::wstring& path : {appdata_path_, exe_side_path_}) {
            if (path.empty() || !file_exists(path)) {
                continue;
            }
            const FileReadResult res = read_file(path, max_database_bytes);
            std::shared_ptr<const SidLengthDb> db = res.ok ? parse_database(res.bytes) : nullptr;
            if (db) {
                finish_job(std::move(db), path, L"");
                return;
            }
        }
        finish_job(nullptr, L"", L""); // nothing installed (an invalid file counts as missing)
    });
}

bool SongLengthStore::start_download(const std::wstring& url) {
    if (appdata_path_.empty() || !begin_job(SongLengthState::downloading)) {
        return false;
    }
    const std::uint64_t gen = cancel_gen_.load();
    worker_ = std::thread([this, url, gen]() {
        std::wstring error;
        std::shared_ptr<const SidLengthDb> db =
            download_and_install(url, appdata_path_, error, &cancel_gen_, gen);
        finish_job(std::move(db), appdata_path_, db ? L"" : error);
    });
    return true;
}

SongLengthStatus SongLengthStore::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

std::shared_ptr<const SidLengthDb> SongLengthStore::database() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_;
}

std::shared_ptr<const SidLengthDb>
SongLengthStore::download_and_install(const std::wstring& url,
                                      const std::wstring& target,
                                      std::wstring& error,
                                      const std::atomic<std::uint64_t>* cancel_gen,
                                      std::uint64_t expected_gen) {
    std::vector<std::uint8_t> bytes;
    if (!http_download(url, bytes, error, cancel_gen, expected_gen)) {
        return nullptr;
    }
    std::shared_ptr<const SidLengthDb> db = parse_database(bytes);
    if (!db) {
        error = L"Downloaded file is not a song length database";
        return nullptr;
    }
    const std::size_t slash = target.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        create_directory(target.substr(0, slash));
    }
    const std::wstring tmp = target + L".tmp";
    if (!write_text_file(
            tmp, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))) {
        DeleteFileW(tmp.c_str());
        error = L"Could not write " + tmp;
        return nullptr;
    }
    if (MoveFileExW(tmp.c_str(),
                    target.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        DeleteFileW(tmp.c_str());
        error = L"Could not replace " + target;
        return nullptr;
    }
    return db;
}

} // namespace pmnfo
