#include "pmnfo/bench_stats.h"
#include "pmnfo/fx_field.h"
#include "pmnfo/settings_store.h"
#include "pmnfo/shell/audio_engine.h"
#include "pmnfo/shell/document_view.h"
#include "pmnfo/shell/png_export.h"
#include "pmnfo/shell/song_length_store.h"
#include "pmnfo/shell/theme.h"
#include "pmnfo/shell/window.h"
#include "pmnfo/sid_loop_report.h"
#include "pmnfo/text_convert.h"
#include "pmnfo/water_sim.h"

#include <shellapi.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct ArgvDeleter {
    void operator()(LPWSTR* argv) const noexcept {
        if (argv != nullptr) {
            LocalFree(argv);
        }
    }
};

// GUI-subsystem executables have no console by default; write CLI diagnostics to the
// inherited stderr handle, or to the parent console when one exists.
void write_cli_error(std::wstring_view message) {
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS) == FALSE) {
            return;
        }
        err = GetStdHandle(STD_ERROR_HANDLE);
        if (err == nullptr || err == INVALID_HANDLE_VALUE) {
            return;
        }
    }
    const std::string utf8 = pmnfo::wide_to_utf8(std::wstring(message) + L"\n");
    DWORD written = 0;
    WriteFile(err, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

// Exports `input` to `output` using the user's saved settings (font, palette, invert, zoom).
// Lists the items of `source` with their lengths, the play-through order from the selected item
// and whether the selected item produces audio.
struct CliItemArgs {
    const wchar_t* item = nullptr;
    const wchar_t* db = nullptr;
    const wchar_t* seek = nullptr;
    const wchar_t* wait = nullptr;
    bool lengths = false;
};

// Parses --seek and --wait into the report; false (with a message) on an invalid value.
bool parse_seek_args(const CliItemArgs& args, pmnfo::ShellAudioEngine::HeadlessItemReport& report) {
    if (args.seek != nullptr) {
        wchar_t* end = nullptr;
        const double ratio = std::wcstod(args.seek, &end);
        if (end == args.seek || *end != L'\0' || ratio < 0.0 || ratio > 1.0) {
            write_cli_error(L"Invalid --seek value (0..1)");
            return false;
        }
        report.seek_ratio = static_cast<float>(ratio);
    }
    if (args.wait != nullptr) {
        wchar_t* end = nullptr;
        const long sec = std::wcstol(args.wait, &end, 10);
        if (end == args.wait || *end != L'\0' || sec < 1 || sec > 30) {
            write_cli_error(L"Invalid --wait value (1..30 seconds)");
            return false;
        }
        report.wait_sec = static_cast<int>(sec);
    }
    report.wait_lengths = args.lengths;
    return true;
}

// RMS level of the last ten rendered seconds before the end (shows the fade-out).
std::wstring level_tail_text(const std::vector<float>& levels) {
    std::wostringstream out;
    out.setf(std::ios::fixed);
    out.precision(3);
    out << L"\nLevel per second before the end:";
    const std::size_t first = levels.size() > 10 ? levels.size() - 10 : 0;
    for (std::size_t i = first; i < levels.size(); ++i) {
        out << L' ' << levels[i];
    }
    return out.str();
}

// Result part of the --test-audio item report: audio status, then the seek or play-through.
std::wstring outcome_text(const pmnfo::ShellAudioEngine::HeadlessItemReport& report,
                          bool ok,
                          const std::wstring& error) {
    std::wstring text;
    text += ok ? L"\nAudio: ok" : (L"\nAudio test failed: " + error);
    if (ok && report.seek_ratio >= 0.0f) {
        text += L"\nSeek " + std::to_wstring(report.seek_ratio) + L": " +
                (report.seek_ok ? L"accepted" : L"rejected") + L"; after " +
                std::to_wstring(report.wait_sec) + L" s: position " +
                std::to_wstring(report.seek_position_sec) + L" s of " +
                std::to_wstring(report.seek_duration_sec) + L" s, item " +
                std::to_wstring(report.seek_item) + (report.seek_ended ? L", ended" : L"");
    } else if (ok) {
        text += L"\nEnd: " +
                (report.ended_after_sec < 0
                     ? std::wstring(L"not reached")
                     : (L"after " + std::to_wstring(report.ended_after_sec) + L" s -> " +
                        (report.next_item < 0 ? std::wstring(L"next playlist entry")
                                              : L"item " + std::to_wstring(report.next_item))));
        text += level_tail_text(report.level_per_sec);
    }
    return text;
}

int run_cli_items(const wchar_t* source, const CliItemArgs& args) {
    const wchar_t* item_arg = args.item;
    const wchar_t* db_arg = args.db;
    std::size_t item = 0;
    if (item_arg != nullptr) {
        wchar_t* end = nullptr;
        const unsigned long parsed = std::wcstoul(item_arg, &end, 10);
        if (end == item_arg || *end != L'\0') {
            write_cli_error(L"Invalid --item value");
            return 2;
        }
        item = static_cast<std::size_t>(parsed);
    }
    pmnfo::ShellAudioEngine::HeadlessItemReport report;
    if (!parse_seek_args(args, report)) {
        return 2;
    }
    std::wstring error;
    const bool ok =
        pmnfo::ShellAudioEngine::run_headless_item_test(source, item, db_arg, report, error);
    std::wstring text = L"Items: " + std::to_wstring(report.labels.size()) + L"\n";
    for (std::size_t i = 0; i < report.labels.size(); ++i) {
        text += L"  " + std::to_wstring(i) + L": " + report.labels[i] + L"\n";
    }
    text += L"Start: " + std::to_wstring(report.start) + L"\n";
    text += L"Title: " + report.title + L"\nArtist: " + report.artist + L"\n";
    if (!report.album.empty()) {
        text += L"Album: " + report.album + L"\n";
    }
    text += L"Format: " + report.format + L"\n";
    text += L"Source: " + report.source + L"\n";
    if (!report.member.empty()) {
        text += L"File: " + report.member + L"\n";
    }
    text += L"Selected: " + std::to_wstring(report.selected) + L"\nPlay-through:";
    for (const std::wstring& label : report.play_through) {
        text += L" [" + label + L"]";
    }
    if (report.lengths_wait_ms >= 0) {
        text += L"\nMeasured lengths after " + std::to_wstring(report.lengths_wait_ms) + L" ms:";
        for (std::size_t i = 0; i < report.measured_labels.size(); ++i) {
            text += L"\n  " + std::to_wstring(i) + L": " + report.measured_labels[i];
        }
    }
    text += outcome_text(report, ok, error);
    write_cli_error(text);
    return ok ? 0 : 1;
}

// Prints request latency (must stay near zero: the load runs on the playlist thread),
// total load time and entry count; exit 0 when at least one entry arrived.
int run_cli_playlist(const wchar_t* source, const wchar_t* songlengths) {
    double request_ms = 0.0;
    double total_ms = 0.0;
    double metadata_ms = 0.0;
    std::vector<std::wstring> entries;
    std::wstring error;
    const bool ok = pmnfo::ShellAudioEngine::run_headless_playlist_test(
        source, songlengths, request_ms, total_ms, metadata_ms, entries, error);
    std::wstring text =
        L"Playlist request returned after " + std::to_wstring(static_cast<long long>(request_ms)) +
        L" ms; " + std::to_wstring(entries.size()) + L" entries after " +
        std::to_wstring(static_cast<long long>(total_ms)) + L" ms; metadata after " +
        std::to_wstring(static_cast<long long>(metadata_ms)) + L" ms" +
        (error.empty() ? std::wstring() : (L"; error: " + error));
    for (const std::wstring& entry : entries) {
        text += L"\n  " + entry;
    }
    write_cli_error(text);
    return ok ? 0 : 1;
}

int run_cli_export(const wchar_t* input, const wchar_t* output, const wchar_t* scene) {
    std::wstring error;
    if (scene != nullptr) {
        if (!pmnfo::WindowShell::export_scene_png(input, output, scene, error)) {
            write_cli_error(L"PNG export failed: " + error);
            return 1;
        }
        return 0;
    }
    pmnfo::Settings settings;
    if (!pmnfo::load_default_settings(settings)) {
        settings = pmnfo::make_default_settings();
    }
    pmnfo::sanitize_settings(settings);
    pmnfo::Document doc;
    if (!pmnfo::load_document_file(input, doc)) {
        write_cli_error(L"Could not read the input document.");
        return 1;
    }
    const pmnfo::ThemeColors theme = pmnfo::resolve_theme(settings.theme == pmnfo::UiTheme::dark);
    if (!pmnfo::export_document_png(doc, settings, theme, pmnfo::ExportEffects{}, output, error)) {
        write_cli_error(L"PNG export failed: " + error);
        return 1;
    }
    return 0;
}

// Average per-frame cost of the animated effect fields for a 1280x800 viewport of 8x16 px cells;
// exit 1 when any effect averages above 4 ms.
// Playing With Water frame: two 120 Hz steps plus one refraction sample per glyph cell of a
// 1280x800 page (160 x 50 cells), after a long stroke. Budget: 2 ms.
// Per-frame times (ms) of one Playing With Water run: the simulation step plus 8000 samples.
std::vector<double> water_run(int frames, bool& finite) {
    pmnfo::WaterSim water;
    water.resize(1280.0f, 800.0f);
    water.push(100.0f, 400.0f, 1100.0f, 420.0f);
    std::vector<double> times;
    float sink = 0.0f;
    for (int f = 0; f < frames; ++f) {
        const auto start = std::chrono::steady_clock::now();
        water.update(1.0f / 60.0f);
        for (int r = 0; r < 50; ++r) {
            for (int c = 0; c < 160; ++c) {
                float dx = 0.0f;
                float dy = 0.0f;
                water.sample(static_cast<float>(c) * 8.0f + 4.0f,
                             static_cast<float>(r) * 16.0f + 8.0f,
                             dx,
                             dy);
                sink += dx + dy;
            }
        }
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    finite = finite && std::isfinite(sink);
    return times;
}

// "  <name>: best X ms, worst Y ms" for a run summary.
std::wstring bench_line(const wchar_t* name, const pmnfo::RunSummary& r) {
    return std::wstring(L"\n  ") + name + L": best " + std::to_wstring(r.best_median) +
           L" ms, worst " + std::to_wstring(r.worst_median) + L" ms";
}

bool bench_water_frame(int frames, int runs, std::wstring& report) {
    std::vector<std::vector<double>> times;
    bool finite = true;
    for (int r = 0; r < runs; ++r) {
        times.push_back(water_run(frames + 1, finite));
    }
    const pmnfo::RunSummary sum = pmnfo::summarize_runs(times, 1);
    report += bench_line(L"Playing With Water frame (sim + 8000 samples)", sum) +
              (finite ? L"" : L" (non-finite)");
    return sum.runs == runs && sum.best_median <= 2.0 && finite;
}

// "WxH" window size of the GPU benchmark (default 1600x900), clamped to 320..7680 x 240..4320.
D2D1_SIZE_U parse_bench_size(const wchar_t* text) {
    long w = 1600L;
    long h = 900L;
    if (text != nullptr) {
        wchar_t* end = nullptr;
        const long pw = std::wcstol(text, &end, 10);
        if (end != nullptr && (*end == L'x' || *end == L'X')) {
            const long ph = std::wcstol(end + 1, nullptr, 10);
            w = pw;
            h = ph;
        }
    }
    return D2D1::SizeU(static_cast<UINT32>(std::clamp(w, 320L, 7680L)),
                       static_cast<UINT32>(std::clamp(h, 240L, 4320L)));
}

// Per-frame times (ms) of building one effect's fields for the renderer's 1280x800 grid (8x16 px
// cells plus its margin), with fresh layers (the first frame allocates them).
std::vector<double> effect_field_run(pmnfo::AnimatedEffect effect, int frames) {
    const int subrows = pmnfo::effect_subrows(effect);
    const int cols = 160 + 9;
    const int rows = (50 + 5) * subrows;
    pmnfo::FxLayer fill;
    pmnfo::FxLayer ghost;
    pmnfo::FxLayer bg;
    std::vector<double> times;
    for (int f = 0; f < frames; ++f) {
        const auto start = std::chrono::steady_clock::now();
        pmnfo::FxFrame frame;
        frame.time = static_cast<float>(f) / 30.0f;
        frame.viewport_w = 1280.0f;
        frame.viewport_h = 800.0f;
        frame.sample_h = 16.0f / static_cast<float>(subrows);
        if (pmnfo::is_color_effect(effect)) {
            pmnfo::build_fill_layer(effect, frame, cols, rows, fill);
        }
        if (effect == pmnfo::AnimatedEffect::summer_flames) {
            pmnfo::build_flame_ghost_layer(frame, cols, rows, ghost);
        }
        pmnfo::build_background_layer(effect, frame, bg);
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    return times;
}

int run_cli_fx_bench() {
    static constexpr std::array<const wchar_t*, pmnfo::animated_effect_count> names = {
        L"Gradient Words",
        L"Liquid Dream",
        L"Summer Flames",
        L"Bad Dreams",
        L"Hologram Panda",
        L"Matrix Flow",
        L"Blooming Spring",
        L"Rainbow Hearts",
        L"Rolling On Chrome",
        L"Smooth Ripple",
        L"Arcade Nights",
        L"Ocean Waves"};
    constexpr int frames = 30;
    constexpr int runs = 5;
    std::wstring report = L"Animated effect field cost (1280x800; per run the median of 30 frames "
                          L"after one warm-up frame, 5 runs; the best run median is held against "
                          L"the limit, 4 ms per effect, 2 ms per water frame):";
    bool ok = true;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto effect = static_cast<pmnfo::AnimatedEffect>(i);
        std::vector<std::vector<double>> times;
        for (int r = 0; r < runs; ++r) {
            times.push_back(effect_field_run(effect, frames + 1));
        }
        const pmnfo::RunSummary sum = pmnfo::summarize_runs(times, 1);
        ok = ok && sum.runs == runs && sum.best_median <= 4.0;
        report += bench_line(names[i], sum);
    }
    ok = bench_water_frame(frames, runs, report) && ok;
    write_cli_error(report);
    return ok ? 0 : 1;
}

const wchar_t* arg_or_null(const LPWSTR* argv, int argc, int index) noexcept {
    return (index < argc && argv[index][0] != L'-') ? argv[index] : nullptr;
}

// Diagnostic command-line commands: each handler gets the full argument list and the index of
// its flag, and returns the process exit code.
int cli_test_render(const LPWSTR* argv, int argc, int i) {
    const wchar_t* out = arg_or_null(argv, argc, i + 1);
    if (out == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-render <output.png> [input.nfo] "
                        L"[--scene <name>]");
        return 2;
    }
    const wchar_t* input = arg_or_null(argv, argc, i + 2);
    const wchar_t* scene = nullptr;
    for (int j = i + 2; j + 1 < argc; ++j) {
        if (std::wcscmp(argv[j], L"--scene") == 0) {
            scene = argv[j + 1];
        }
    }
    return pmnfo::WindowShell::render_offscreen_png(out, input, scene) ? 0 : 1;
}

int cli_test_export(const LPWSTR* argv, int argc, int i) {
    const wchar_t* input = arg_or_null(argv, argc, i + 1);
    const wchar_t* output = arg_or_null(argv, argc, i + 2);
    if (input == nullptr || output == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-export <input.nfo> <output.png> "
                        L"[--scene <name>]");
        return 2;
    }
    const wchar_t* scene = nullptr;
    if (i + 4 < argc && std::wcscmp(argv[i + 3], L"--scene") == 0) {
        scene = argv[i + 4];
    }
    return run_cli_export(input, output, scene);
}

int cli_test_load_stall(const LPWSTR* argv, int argc, int i) {
    const wchar_t* src = arg_or_null(argv, argc, i + 1);
    if (src == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-load-stall <audio-file|archive>");
        return 2;
    }
    std::wstring report;
    const bool ok = pmnfo::ShellAudioEngine::run_headless_load_stall(src, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_audio(const LPWSTR* argv, int argc, int i) {
    const wchar_t* src = arg_or_null(argv, argc, i + 1);
    if (src == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-audio <audio-file|archive|url>");
        return 2;
    }
    CliItemArgs args;
    for (int j = i + 2; j < argc; ++j) {
        const bool has_value = j + 1 < argc;
        if (has_value && std::wcscmp(argv[j], L"--item") == 0) {
            args.item = argv[j + 1];
        } else if (has_value && std::wcscmp(argv[j], L"--songlengths") == 0) {
            args.db = argv[j + 1];
        } else if (has_value && std::wcscmp(argv[j], L"--seek") == 0) {
            args.seek = argv[j + 1];
        } else if (has_value && std::wcscmp(argv[j], L"--wait") == 0) {
            args.wait = argv[j + 1];
        } else if (std::wcscmp(argv[j], L"--lengths") == 0) {
            args.lengths = true;
        }
    }
    if (args.item != nullptr || args.db != nullptr || args.seek != nullptr || args.lengths) {
        return run_cli_items(src, args);
    }
    std::wstring error;
    const float rms = pmnfo::ShellAudioEngine::run_headless_audio_test(src, error);
    if (rms > 0.0f) {
        return 0;
    }
    write_cli_error(L"Audio test failed: " + error);
    return 1;
}

int cli_test_songlengths_load(const LPWSTR* argv, int argc, int i) {
    const wchar_t* appdata = arg_or_null(argv, argc, i + 1);
    if (appdata == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-songlengths-load <appdata-file>");
        return 2;
    }
    pmnfo::SongLengthStore store(appdata, pmnfo::SongLengthStore::default_exe_side_path());
    store.start_load();
    for (int t = 0; t < 500 && store.busy(); ++t) {
        Sleep(20);
    }
    write_cli_error(L"Song lengths: " + pmnfo::describe_song_length_status(store.status()));
    return store.database() ? 0 : 1;
}

int cli_test_ansi_scroll(const LPWSTR* argv, int argc, int i) {
    const wchar_t* path = arg_or_null(argv, argc, i + 1);
    const wchar_t* zoom = arg_or_null(argv, argc, i + 2);
    if (path == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-ansi-scroll <ansi-file> [zoom %] "
                        L"[dpi] [pixel-perfect 0|1]");
        return 2;
    }
    const long z = zoom != nullptr ? std::wcstol(zoom, nullptr, 10) : 100L;
    const wchar_t* dpi = arg_or_null(argv, argc, i + 3);
    const wchar_t* pp = arg_or_null(argv, argc, i + 4);
    const long d = dpi != nullptr ? std::wcstol(dpi, nullptr, 10) : 96L;
    const long p = pp != nullptr ? std::wcstol(pp, nullptr, 10) : -1L;
    std::wstring report;
    const bool ok =
        pmnfo::WindowShell::check_ansi_scroll(path,
                                              static_cast<int>(std::clamp(z, 25L, 400L)),
                                              static_cast<float>(std::clamp(d, 96L, 384L)),
                                              static_cast<int>(std::clamp(p, -1L, 1L)),
                                              report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_ansi_guards(const LPWSTR* argv, int argc, int i) {
    const wchar_t* ansi = arg_or_null(argv, argc, i + 1);
    const wchar_t* plain = arg_or_null(argv, argc, i + 2);
    if (ansi == nullptr || plain == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-ansi-guards <ansi-file> <text-file>");
        return 2;
    }
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_ansi_guards(ansi, plain, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_open(const LPWSTR* argv, int argc, int i) {
    const wchar_t* path = arg_or_null(argv, argc, i + 1);
    if (path == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-open <file>");
        return 2;
    }
    write_cli_error(pmnfo::WindowShell::drop_decision(path));
    return 0;
}

int cli_test_autoscroll_wheel(const LPWSTR* argv, int argc, int i) {
    const wchar_t* doc = arg_or_null(argv, argc, i + 1);
    if (doc == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-autoscroll-wheel <long-document>");
        return 2;
    }
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_autoscroll_wheel(doc, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_glyph_columns(const LPWSTR* argv, int argc, int i) {
    const wchar_t* doc = arg_or_null(argv, argc, i + 1);
    const wchar_t* key = arg_or_null(argv, argc, i + 2);
    if (doc == nullptr || key == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-glyph-columns <file|welcome> <font-key>");
        return 2;
    }
    std::string narrow_key;
    for (const wchar_t* k = key; *k != L'\0'; ++k) {
        narrow_key.push_back(*k < 0x80 ? static_cast<char>(*k) : '?');
    }
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_glyph_columns(
        std::wcscmp(doc, L"welcome") == 0 ? nullptr : doc, narrow_key.c_str(), report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_tray_restart(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_tray_restart(report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_dropzone_gdi(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_dropzone_gdi(report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_dropzone_drop(const LPWSTR* argv, int argc, int i) {
    const wchar_t* path = arg_or_null(argv, argc, i + 1);
    if (path == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-dropzone-drop <file>");
        return 2;
    }
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_dropzone_drop(path, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_settings_merge(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_settings_merge(report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_drop_choice(const LPWSTR* argv, int argc, int i) {
    const wchar_t* path = arg_or_null(argv, argc, i + 1);
    const wchar_t* choice = arg_or_null(argv, argc, i + 2);
    if (path == nullptr || choice == nullptr) {
        write_cli_error(
            L"Usage: pmNFO.exe --test-drop-choice <playlist> load|text|cancel|tab-text|outside");
        return 2;
    }
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_playlist_drop(path, choice, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_settings_hits(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_settings_hits(report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_track_info_hits(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::check_track_info_hits(report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_sid_loops(const LPWSTR* argv, int argc, int i) {
    const wchar_t* db = arg_or_null(argv, argc, i + 1);
    const wchar_t* dir = arg_or_null(argv, argc, i + 2);
    const wchar_t* rate = arg_or_null(argv, argc, i + 3);
    if (db == nullptr || dir == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-sid-loops <Songlengths.md5|-> <dir> [rate]");
        return 2;
    }
    const unsigned long hz = rate != nullptr ? std::wcstoul(rate, nullptr, 10) : 44100UL;
    bool ok = false;
    write_cli_error(pmnfo::sid_loop_report(
        std::wcscmp(db, L"-") == 0 ? L"" : db, dir, static_cast<unsigned>(hz), ok));
    return ok ? 0 : 1;
}

int cli_test_songlengths(const LPWSTR* argv, int argc, int i) {
    const wchar_t* url = arg_or_null(argv, argc, i + 1);
    const wchar_t* target = arg_or_null(argv, argc, i + 2);
    if (url == nullptr || target == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-songlengths <url> <target-file>");
        return 2;
    }
    std::wstring error;
    const auto db = pmnfo::SongLengthStore::download_and_install(url, target, error);
    write_cli_error(
        db ? (L"Installed " + std::to_wstring(db->size()) + L" song length entries to " + target)
           : (L"Song length update failed: " + error));
    return db ? 0 : 1;
}

int cli_test_frame_bench(const LPWSTR* argv, int argc, int i) {
    const wchar_t* scene = arg_or_null(argv, argc, i + 1);
    const wchar_t* input = arg_or_null(argv, argc, i + 2);
    std::wstring report;
    const bool ok = pmnfo::WindowShell::run_frame_bench(scene, input, 600, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_frame_bench_gpu(const LPWSTR* argv, int argc, int i) {
    const wchar_t* scene = arg_or_null(argv, argc, i + 1);
    const wchar_t* input = arg_or_null(argv, argc, i + 2);
    const wchar_t* count = arg_or_null(argv, argc, i + 3);
    const long parsed = count != nullptr ? std::wcstol(count, nullptr, 10) : 600L;
    const int frames = static_cast<int>(std::clamp(parsed, 1L, 6000L));
    const D2D1_SIZE_U size = parse_bench_size(arg_or_null(argv, argc, i + 4));
    std::wstring report;
    const bool ok = pmnfo::WindowShell::run_frame_bench_gpu(scene, input, frames, size, report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_atlas_check(const LPWSTR* argv, int argc, int i) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::run_atlas_check(arg_or_null(argv, argc, i + 1), report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_atlas_dump(const LPWSTR* argv, int argc, int i) {
    std::wstring report;
    const bool ok = pmnfo::WindowShell::run_atlas_dump(arg_or_null(argv, argc, i + 1),
                                                       arg_or_null(argv, argc, i + 2),
                                                       arg_or_null(argv, argc, i + 3),
                                                       report);
    write_cli_error(report);
    return ok ? 0 : 1;
}

int cli_test_fx_bench(const LPWSTR* /*argv*/, int /*argc*/, int /*i*/) {
    return run_cli_fx_bench();
}

int cli_test_idle(const LPWSTR* argv, int argc, int i) {
    pmnfo::WindowShell::IdleProbeResult r;
    const bool water = (i + 1 < argc) && std::wcscmp(argv[i + 1], L"--water") == 0;
    const bool tooltip = (i + 1 < argc) && std::wcscmp(argv[i + 1], L"--playlist-tooltip") == 0;
    const wchar_t* document = nullptr;
    pmnfo::AnsiShadeMode shade = pmnfo::AnsiShadeMode::exact;
    for (int j = i + 1; j + 1 < argc; ++j) {
        if (std::wcscmp(argv[j], L"--document") == 0) {
            document = argv[j + 1];
        } else if (std::wcscmp(argv[j], L"--shade") == 0) {
            shade = std::wcscmp(argv[j + 1], L"always") == 0
                        ? pmnfo::AnsiShadeMode::always_smooth
                        : (std::wcscmp(argv[j + 1], L"smooth") == 0
                               ? pmnfo::AnsiShadeMode::smooth_while_scrolling
                               : pmnfo::AnsiShadeMode::exact);
        }
    }
    if (!pmnfo::WindowShell::run_idle_probe(
            water ? 5000 : 1500, 3000, r, water, tooltip, document, shade)) {
        write_cli_error(L"Idle test failed: window could not be created");
        return 1;
    }
    write_cli_error(
        L"Idle test: " + std::to_wstring(r.settle_paints) + L" paints while settling; " +
        std::to_wstring(r.idle_paints) + L" paints and " + std::to_wstring(r.idle_timer_ticks) +
        L" timer ticks during 3000 ms idle" +
        (tooltip ? (r.tooltip_shown ? L"; tooltip shown" : L"; tooltip NOT shown") : L""));
    return (r.idle_paints == 0 && (!tooltip || r.tooltip_shown)) ? 0 : 1;
}

int cli_test_playlist(const LPWSTR* argv, int argc, int i) {
    const wchar_t* src = arg_or_null(argv, argc, i + 1);
    if (src == nullptr) {
        write_cli_error(L"Usage: pmNFO.exe --test-playlist <playlist-file|url>");
        return 2;
    }
    const wchar_t* db_arg = nullptr;
    for (int j = i + 2; j + 1 < argc; ++j) {
        if (std::wcscmp(argv[j], L"--songlengths") == 0) {
            db_arg = argv[j + 1];
        }
    }
    return run_cli_playlist(src, db_arg);
}

using CliHandler = int (*)(const LPWSTR* argv, int argc, int i);

struct CliCommand {
    const wchar_t* flag;
    CliHandler run;
};

constexpr std::array<CliCommand, 26> cli_commands = {{
    {L"--test-render", &cli_test_render},
    {L"--test-export", &cli_test_export},
    {L"--test-load-stall", &cli_test_load_stall},
    {L"--test-audio", &cli_test_audio},
    {L"--test-songlengths-load", &cli_test_songlengths_load},
    {L"--test-ansi-scroll", &cli_test_ansi_scroll},
    {L"--test-ansi-guards", &cli_test_ansi_guards},
    {L"--test-open", &cli_test_open},
    {L"--test-drop-choice", &cli_test_drop_choice},
    {L"--test-settings-merge", &cli_test_settings_merge},
    {L"--test-dropzone-drop", &cli_test_dropzone_drop},
    {L"--test-autoscroll-wheel", &cli_test_autoscroll_wheel},
    {L"--test-glyph-columns", &cli_test_glyph_columns},
    {L"--test-tray-restart", &cli_test_tray_restart},
    {L"--test-dropzone-gdi", &cli_test_dropzone_gdi},
    {L"--test-settings-hits", &cli_test_settings_hits},
    {L"--test-track-info-hits", &cli_test_track_info_hits},
    {L"--test-sid-loops", &cli_test_sid_loops},
    {L"--test-songlengths", &cli_test_songlengths},
    {L"--test-frame-bench", &cli_test_frame_bench},
    {L"--test-frame-bench-gpu", &cli_test_frame_bench_gpu},
    {L"--test-atlas-check", &cli_test_atlas_check},
    {L"--test-atlas-dump", &cli_test_atlas_dump},
    {L"--test-fx-bench", &cli_test_fx_bench},
    {L"--test-idle", &cli_test_idle},
    {L"--test-playlist", &cli_test_playlist},
}};

const CliCommand* find_cli_command(const wchar_t* arg) noexcept {
    for (const CliCommand& command : cli_commands) {
        if (std::wcscmp(arg, command.flag) == 0) {
            return &command;
        }
    }
    return nullptr;
}

} // namespace

int APIENTRY wWinMain(HINSTANCE instance,
                      HINSTANCE /*prev_instance*/,
                      LPWSTR /*command_line*/,
                      int show_command) {
    int argc = 0;
    std::unique_ptr<LPWSTR, ArgvDeleter> argv_owner(CommandLineToArgvW(GetCommandLineW(), &argc));
    const LPWSTR* argv = argv_owner.get();
    std::wstring initial_file;
    std::wstring frame_log_path;
    int frame_log_frames = 0;

    if (argv != nullptr) {
        for (int i = 1; i < argc; ++i) {
            // --frame-log <file.csv>: normal session plus a per-frame timing log written on
            // exit; --frame-log-frames N (tests) closes the window after N painted frames.
            if (std::wcscmp(argv[i], L"--frame-log") == 0 && i + 1 < argc) {
                frame_log_path = argv[++i];
                continue;
            }
            if (std::wcscmp(argv[i], L"--frame-log-frames") == 0 && i + 1 < argc) {
                frame_log_frames =
                    static_cast<int>(std::clamp(std::wcstol(argv[++i], nullptr, 10), 1L, 100000L));
                continue;
            }
            if (const CliCommand* command = find_cli_command(argv[i])) {
                return command->run(argv, argc, i);
            }
            if (argv[i][0] != L'-' && initial_file.empty()) {
                initial_file = argv[i];
            }
        }
    }

    pmnfo::WindowShell shell;
    if (!frame_log_path.empty()) {
        shell.enable_frame_log(frame_log_frames);
    }
    if (!shell.create(
            instance, show_command, initial_file.empty() ? nullptr : initial_file.c_str())) {
        return 1;
    }
    const int code = shell.run_message_loop();
    std::wstring log_error;
    if (!frame_log_path.empty() && !shell.write_frame_log(frame_log_path, log_error)) {
        write_cli_error(log_error);
        return 1;
    }
    return code;
}
