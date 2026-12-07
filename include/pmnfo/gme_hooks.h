#pragma once

// Force-included into every Game Music Emu source (see the Makefile and build.bat): routes GME's
// GME_APU_HOOK (a sound-chip register write) and GME_FRAME_HOOK (a play-routine call) to the
// loop recorder of the calling thread. Without an active pmnfo::LoopRecordingScope on that
// thread (normal playback) the hooks do nothing.

#ifdef __cplusplus
extern "C" {
#endif

// A sound-chip register write, recorded unfiltered.
void pmnfo_loop_write(int addr, int data);
// A C64 memory write: recorded only when it targets a fingerprinted SID register.
void pmnfo_sid_write(int addr, int data);
// A player call starts.
void pmnfo_loop_play_call(void);

#ifdef __cplusplus
}
#endif

#define GME_APU_HOOK(emu, addr, data) pmnfo_loop_write((addr), (data))
#define GME_FRAME_HOOK(emu) pmnfo_loop_play_call()
