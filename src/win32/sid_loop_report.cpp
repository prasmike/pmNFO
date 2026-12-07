#include "pmnfo/sid_loop_report.h"

#include "pmnfo/file_io.h"
#include "pmnfo/md5.h"
#include "pmnfo/playback_policy.h"
#include "pmnfo/shell/audio_engine.h"
#include "pmnfo/sid_lengths.h"
#include "pmnfo/sid_loop_probe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <optional>
#include <sstream>
#include <system_error>
#include <vector>

namespace pmnfo {

namespace {

struct Tally {
    int subtunes = 0;
    int in_db = 0;
    int loops = 0;
    int ended = 0;
    int fallback = 0;
    int compared = 0;     // detected (loop or end) and in the database
    int match_loop = 0;   // intro + loop (or the end) within 1 s of the database
    int match_full = 0;   // the full length within 1 s of the database
    int off_by_2s = 0;    // neither within 2 s
    double seconds = 0.0; // probe time
};

std::wstring secs(long ms) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(2) << static_cast<double>(ms) / 1000.0 << L" s";
    return out.str();
}

std::vector<std::filesystem::path> sid_files(const std::wstring& dir, bool& ok) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::wstring ext = it->path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (it->is_regular_file(ec) && ext == L".sid") {
            out.push_back(it->path());
        }
    }
    ok = !ec;
    std::sort(out.begin(), out.end());
    return out;
}

// Compares one measured subtune with its database length and returns the verdict text.
std::wstring compare(const LoopLength& got, std::optional<std::uint32_t> db, Tally& t) {
    if (got.intro_ms >= 0) {
        ++t.loops;
    } else if (got.fade_start_ms > 0) {
        ++t.fallback;
        return L"";
    } else {
        ++t.ended;
    }
    if (!db.has_value()) {
        return L"";
    }
    ++t.compared;
    // A natural end is reported sid_end_pad_ms after the silence starts; HVSC marks the start.
    const long one =
        got.intro_ms >= 0 ? got.intro_ms + got.loop_ms : got.length_ms - sid_end_pad_ms;
    const long d1 = one - static_cast<long>(*db);
    const long d2 = (got.intro_ms >= 0 ? got.length_ms : one) - static_cast<long>(*db);
    t.match_loop += std::labs(d1) <= 1000 ? 1 : 0;
    t.match_full += std::labs(d2) <= 1000 ? 1 : 0;
    t.off_by_2s += (std::labs(d1) > 2000 && std::labs(d2) > 2000) ? 1 : 0;
    return L" | vs db: " + secs(d1) +
           (got.intro_ms >= 0 ? L" (intro+loop), " + secs(d2) + L" (full)"
                              : std::wstring(L" (end)"));
}

std::wstring describe(const LoopLength& got) {
    if (got.intro_ms >= 0) {
        return L"intro " + secs(got.intro_ms) + L", loop " + secs(got.loop_ms) + L" -> " +
               secs(got.length_ms);
    }
    return (got.fade_start_ms > 0 ? L"no loop, fallback " : L"ends at ") + secs(got.length_ms);
}

void report_file(const std::filesystem::path& path,
                 const SidLengthDb* db,
                 unsigned rate,
                 Tally& t,
                 std::wostringstream& out) {
    const FileReadResult file = read_file(path.wstring());
    const auto hdr = file.ok ? parse_sid_header(file.bytes.data(), file.bytes.size())
                             : std::optional<SidHeaderInfo>();
    if (!hdr.has_value()) {
        out << path.filename().wstring() << L": not a SID file\n";
        return;
    }
    const Md5Digest digest = md5(file.bytes.data(), file.bytes.size());
    const std::atomic<std::uint64_t> token{1};
    for (int sub = 1; sub <= std::min(hdr->songs, 127); ++sub) {
        const auto known = db != nullptr ? db->lookup(digest, static_cast<std::size_t>(sub))
                                         : std::optional<std::uint32_t>();
        const auto t0 = std::chrono::steady_clock::now();
        const LoopLength got = probe_sid_length(file.bytes, sub, rate, token, 1);
        const double took =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        t.seconds += took;
        ++t.subtunes;
        t.in_db += known.has_value() ? 1 : 0;
        out << path.filename().wstring() << L" #" << sub << L": db "
            << (known ? secs(static_cast<long>(*known)) : std::wstring(L"-")) << L" | "
            << describe(got) << compare(got, known, t) << L" | " << std::fixed
            << std::setprecision(2) << took << L" s\n";
    }
}

} // namespace

std::wstring
sid_loop_report(const std::wstring& db_path, const std::wstring& dir, unsigned rate, bool& ok) {
    const std::shared_ptr<const SidLengthDb> db =
        db_path.empty() ? nullptr : ShellAudioEngine::load_sid_length_db_file(db_path);
    const std::vector<std::filesystem::path> files = sid_files(dir, ok);
    if (!ok) {
        return L"Cannot read the directory " + dir;
    }
    if (!db_path.empty() && !db) {
        ok = false;
        return L"Cannot read the song length database " + db_path;
    }
    Tally t;
    std::wostringstream out;
    for (const auto& f : files) {
        report_file(f, db.get(), rate, t, out);
    }
    out << L"Summary: " << files.size() << L" files, " << t.subtunes << L" subtunes (" << t.in_db
        << L" in db); loop " << t.loops << L", ends " << t.ended << L", fallback " << t.fallback
        << L"; compared " << t.compared << L": intro+loop within 1 s " << t.match_loop
        << L", full length within 1 s " << t.match_full << L", off by > 2 s " << t.off_by_2s
        << L"; probe time " << std::fixed << std::setprecision(2) << t.seconds << L" s at " << rate
        << L" Hz";
    return out.str();
}

} // namespace pmnfo
