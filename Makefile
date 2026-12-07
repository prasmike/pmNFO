# pmNFO core viewer build

CXX_LINUX ?= g++
CC_MINGW ?= x86_64-w64-mingw32-gcc
CXX_MINGW ?= x86_64-w64-mingw32-g++
WINDRES ?= x86_64-w64-mingw32-windres

CPPFLAGS := -Iinclude -Iresources -isystem third_party -isystem third_party/crsid -isystem third_party/gme -isystem third_party/libopenmpt/include
CXXFLAGS := -std=c++17 -Wall -Wextra -Werror -pedantic -D_FORTIFY_SOURCE=2 -O2
CXXFLAGS += -MMD -MP
THIRD_PARTY_CFLAGS := -std=gnu11 -Ithird_party -Ithird_party/crsid -Ithird_party/gme -DBLARGG_LITTLE_ENDIAN=1 -O2 -w
# gme_hooks.h routes GME's register-write and play-call hooks to the loop detector.
THIRD_PARTY_CXXFLAGS := -Ithird_party/gme -DBLARGG_LITTLE_ENDIAN=1 -DVGM_YM2612_GENS -O2 -w -include include/pmnfo/gme_hooks.h
LDFLAGS_LINUX :=
LDLIBS_LINUX :=

BUILD_DIR := build

CORE_SRC := src/core/document.cpp src/core/palette.cpp src/core/settings.cpp \
            src/core/search.cpp src/core/selection.cpp src/core/scroll.cpp \
            src/core/bitmap_font.cpp \
            src/core/playback_policy.cpp src/core/settings_layout.cpp src/core/box_glyphs.cpp src/core/md5.cpp src/core/sid_lengths.cpp src/core/fx_field.cpp \
            src/core/effect_catalog.cpp src/core/marquee.cpp src/core/water_sim.cpp src/core/ocean_sim.cpp src/core/loop_detect.cpp src/core/file_kind.cpp src/core/ansi.cpp src/core/audio_tags.cpp src/core/glyph_mask.cpp src/core/frame_log.cpp src/core/status_layout.cpp src/core/pixel_diff.cpp src/core/glyph_seam.cpp src/core/phase_calibration.cpp src/core/rate_lerp.cpp src/core/flush_policy.cpp src/core/text_layer_math.cpp src/core/bench_stats.cpp src/core/text_convert.cpp src/core/download_policy.cpp \
            src/win32/file_io.cpp src/win32/settings_store.cpp
TEST_SRC := tests/test_main.cpp tests/document_tests.cpp tests/palette_tests.cpp \
            tests/settings_tests.cpp tests/search_tests.cpp tests/selection_tests.cpp \
            tests/scroll_tests.cpp tests/link_tests.cpp tests/font_tests.cpp \
            tests/file_io_tests.cpp tests/settings_store_tests.cpp \
            tests/playback_policy_tests.cpp tests/settings_layout_tests.cpp tests/box_glyphs_tests.cpp tests/md5_tests.cpp tests/sid_lengths_tests.cpp \
            tests/fx_field_tests.cpp tests/effect_catalog_tests.cpp \
            tests/marquee_tests.cpp tests/water_sim_tests.cpp tests/ocean_sim_tests.cpp tests/loop_detect_tests.cpp tests/file_kind_tests.cpp tests/ansi_tests.cpp tests/audio_tags_tests.cpp tests/glyph_mask_tests.cpp tests/frame_log_tests.cpp tests/status_layout_tests.cpp tests/pixel_diff_tests.cpp tests/glyph_seam_tests.cpp tests/phase_calibration_tests.cpp tests/rate_lerp_tests.cpp tests/flush_policy_tests.cpp tests/text_layer_math_tests.cpp tests/bench_stats_tests.cpp tests/text_convert_tests.cpp tests/download_policy_tests.cpp

CORE_OBJ := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(CORE_SRC))
TEST_OBJ := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SRC))

SHELL_Core_SRC := src/core/document.cpp src/core/palette.cpp src/core/settings.cpp \
                  src/core/search.cpp src/core/selection.cpp src/core/scroll.cpp \
                  src/core/bitmap_font.cpp src/core/playback_policy.cpp src/core/settings_layout.cpp src/core/box_glyphs.cpp \
                  src/core/md5.cpp src/core/sid_lengths.cpp src/core/fx_field.cpp \
                  src/core/effect_catalog.cpp src/core/marquee.cpp src/core/water_sim.cpp src/core/ocean_sim.cpp src/core/loop_detect.cpp src/core/file_kind.cpp src/core/ansi.cpp src/core/audio_tags.cpp src/core/glyph_mask.cpp src/core/frame_log.cpp src/core/status_layout.cpp src/core/pixel_diff.cpp src/core/glyph_seam.cpp src/core/phase_calibration.cpp src/core/rate_lerp.cpp src/core/flush_policy.cpp src/core/text_layer_math.cpp src/core/bench_stats.cpp src/core/text_convert.cpp src/core/download_policy.cpp \
                  src/win32/file_io.cpp src/win32/settings_store.cpp
SHELL_SRC := $(SHELL_Core_SRC) src/core/sid_loop_probe.cpp src/win32/sid_loop_report.cpp src/win32/main.cpp src/win32/shell/window.cpp \
             src/win32/shell/theme.cpp src/win32/shell/titlebar.cpp \
             src/win32/shell/document_view.cpp src/win32/shell/glyph_atlas.cpp src/win32/shell/text_glyph_atlas.cpp src/win32/shell/frame_pacer.cpp src/win32/shell/text_layer.cpp src/win32/shell/scrollbar.cpp \
             src/win32/shell/overlay_ui.cpp src/win32/shell/tray_dropzone.cpp \
             src/win32/shell/audio_engine.cpp src/win32/shell/font_loader.cpp \
             src/win32/shell/png_export.cpp src/win32/shell/offscreen_target.cpp src/win32/shell/test_scenes.cpp src/win32/shell/window_diagnostics.cpp src/win32/shell/song_length_store.cpp \
             src/win32/shell/animated_fx.cpp src/win32/shell/crt_overlay.cpp src/win32/shell/ansi_layer.cpp
WIN_OBJ := $(patsubst %.cpp,$(BUILD_DIR)/mingw/%.o,$(SHELL_SRC))

TP_C_SRC := third_party/miniz.c third_party/decoders_impl.c \
            third_party/crsid/libcRSID.c third_party/crsid/libcRSID_probe.c \
            third_party/gme/ext/emu2413.c
TP_CXX_SRC := $(wildcard third_party/gme/*.cpp)
TP_OBJ := $(patsubst %.c,$(BUILD_DIR)/mingw/%.o,$(TP_C_SRC)) \
          $(patsubst %.cpp,$(BUILD_DIR)/mingw/%.o,$(TP_CXX_SRC))
OPENMPT_LIB := third_party/libopenmpt/lib/libopenmpt.a

RC_SRC := resources/pmNFO.rc
RC_OBJ := $(BUILD_DIR)/mingw/resources/pmNFO.res

EXE := $(BUILD_DIR)/pmNFO.exe

.PHONY: all test clean

all: $(EXE)

test: $(BUILD_DIR)/pmnfo_core_tests
	$(BUILD_DIR)/pmnfo_core_tests

$(BUILD_DIR)/pmnfo_core_tests: $(CORE_OBJ) $(TEST_OBJ)
	$(CXX_LINUX) $(LDFLAGS_LINUX) $^ -o $@ $(LDLIBS_LINUX)

$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX_LINUX) -Iinclude $(CXXFLAGS) -c $< -o $@

CRSID_DEPS := $(wildcard third_party/crsid/*.h third_party/crsid/C64/*.[ch] third_party/crsid/host/*.[ch])
$(BUILD_DIR)/mingw/third_party/crsid/libcRSID.o $(BUILD_DIR)/mingw/third_party/crsid/libcRSID_probe.o: $(CRSID_DEPS) third_party/crsid/libcRSID.c

$(BUILD_DIR)/mingw/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC_MINGW) $(THIRD_PARTY_CFLAGS) -c $< -o $@

$(BUILD_DIR)/mingw/third_party/%.o: third_party/%.cpp include/pmnfo/gme_hooks.h
	@mkdir -p $(dir $@)
	$(CXX_MINGW) $(THIRD_PARTY_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/mingw/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX_MINGW) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(RC_OBJ): $(RC_SRC) resources/pmNFO.manifest resources/pmNFO.ico resources/resource_ids.h resources/version.h $(wildcard assets/fonts/ttf/*)
	@mkdir -p $(dir $@)
	$(WINDRES) -I. -Iresources $< -O coff -o $@

$(EXE): $(WIN_OBJ) $(TP_OBJ) $(OPENMPT_LIB) $(RC_OBJ)
	$(CXX_MINGW) -s -static -static-libgcc -static-libstdc++ -mwindows -municode $(WIN_OBJ) -Wl,--start-group $(TP_OBJ) $(OPENMPT_LIB) -Wl,--end-group $(RC_OBJ) -o $@ \
		-ld2d1 -ldwrite -lwindowscodecs -ldwmapi -lwinmm -lwinhttp -luuid -luser32 -lgdi32 -lshell32 -lole32 -lcomdlg32 -lrpcrt4

clean:
	rm -rf $(BUILD_DIR)

-include $(CORE_OBJ:.o=.d) $(TEST_OBJ:.o=.d) $(WIN_OBJ:.o=.d)
