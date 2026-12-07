@echo off
rem Native Windows build with MinGW-w64 (e.g. MSYS2 UCRT64: gcc, g++, windres on PATH).
rem Mirrors the Makefile "all" target and produces build\pmNFO.exe.
setlocal enabledelayedexpansion

set "OUT=build\win"
if not exist "%OUT%" mkdir "%OUT%"

set "TP_CFLAGS=-std=gnu11 -Ithird_party -Ithird_party/crsid -Ithird_party/gme -DBLARGG_LITTLE_ENDIAN=1 -O2 -w"
set "TP_CXXFLAGS=-Ithird_party/gme -DBLARGG_LITTLE_ENDIAN=1 -DVGM_YM2612_GENS -O2 -w -include include/pmnfo/gme_hooks.h"
set "APP_FLAGS=-Iinclude -Iresources -isystem third_party -isystem third_party/crsid -isystem third_party/gme -isystem third_party/libopenmpt/include -std=c++17 -Wall -Wextra -Werror -pedantic -D_FORTIFY_SOURCE=2 -O2"

echo [1/4] Third-party C sources
for %%f in (third_party\miniz.c third_party\decoders_impl.c third_party\crsid\libcRSID.c third_party\crsid\libcRSID_probe.c third_party\gme\ext\emu2413.c) do (
    gcc %TP_CFLAGS% -c "%%f" -o "%OUT%\tp_%%~nf.o" || goto :fail
)

echo [2/4] Third-party C++ sources (Game Music Emu)
for %%f in (third_party\gme\*.cpp) do (
    g++ %TP_CXXFLAGS% -c "%%f" -o "%OUT%\gme_%%~nf.o" || goto :fail
)

echo [3/4] Resources
windres -I. -Iresources resources/pmNFO.rc -O coff -o "%OUT%\pmNFO.res" || goto :fail

set "TP_OBJS="
for %%f in ("%OUT%\*.o") do set "TP_OBJS=!TP_OBJS! "%%f""

echo [4/4] Application
g++ %APP_FLAGS% -s -static -static-libgcc -static-libstdc++ -mwindows -municode ^
  src/core/document.cpp src/core/palette.cpp src/core/settings.cpp ^
  src/core/search.cpp src/core/selection.cpp src/core/scroll.cpp ^
  src/core/bitmap_font.cpp src/core/playback_policy.cpp src/core/settings_layout.cpp src/core/box_glyphs.cpp src/core/md5.cpp src/core/sid_lengths.cpp src/core/fx_field.cpp src/core/effect_catalog.cpp src/core/marquee.cpp src/core/water_sim.cpp src/core/ocean_sim.cpp src/core/loop_detect.cpp src/core/file_kind.cpp src/core/ansi.cpp src/core/audio_tags.cpp src/core/glyph_mask.cpp src/core/frame_log.cpp src/core/status_layout.cpp src/core/pixel_diff.cpp src/core/glyph_seam.cpp src/core/phase_calibration.cpp src/core/rate_lerp.cpp src/core/flush_policy.cpp src/core/text_layer_math.cpp src/core/bench_stats.cpp src/core/text_convert.cpp src/core/download_policy.cpp ^
  src/win32/file_io.cpp src/win32/settings_store.cpp ^
  src/core/sid_loop_probe.cpp src/win32/sid_loop_report.cpp ^
  src/win32/main.cpp src/win32/shell/window.cpp src/win32/shell/theme.cpp ^
  src/win32/shell/titlebar.cpp src/win32/shell/document_view.cpp src/win32/shell/glyph_atlas.cpp src/win32/shell/text_glyph_atlas.cpp src/win32/shell/frame_pacer.cpp src/win32/shell/text_layer.cpp src/win32/shell/animated_fx.cpp src/win32/shell/crt_overlay.cpp src/win32/shell/ansi_layer.cpp ^
  src/win32/shell/scrollbar.cpp src/win32/shell/overlay_ui.cpp ^
  src/win32/shell/tray_dropzone.cpp src/win32/shell/audio_engine.cpp ^
  src/win32/shell/font_loader.cpp src/win32/shell/png_export.cpp src/win32/shell/offscreen_target.cpp src/win32/shell/test_scenes.cpp src/win32/shell/window_diagnostics.cpp ^
  src/win32/shell/song_length_store.cpp ^
  -Wl,--start-group !TP_OBJS! third_party/libopenmpt/lib/libopenmpt.a -Wl,--end-group ^
  "%OUT%\pmNFO.res" -o build/pmNFO.exe ^
  -ld2d1 -ldwrite -lwindowscodecs -ldwmapi -lwinmm -lwinhttp -luuid -luser32 -lgdi32 -lshell32 -lole32 -lcomdlg32 -lrpcrt4 || goto :fail

echo Build succeeded: build\pmNFO.exe
exit /b 0

:fail
echo Build failed.
exit /b 1
