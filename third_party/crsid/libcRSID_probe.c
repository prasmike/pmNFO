// pmNFO: a second, independent cRSID instance for background loop detection. Every external
// symbol is renamed (crsid_probe_names.h), so this copy has its own emulator state and never
// disturbs the playback instance compiled from libcRSID.c. The hooks feed the loop recorder of
// the calling thread (see include/pmnfo/loop_detect.h).

#include "crsid_probe_names.h"

void pmnfo_sid_write(int addr, int data);
void pmnfo_loop_play_call(void);

#define CRSID_WRITE_HOOK(address, data) pmnfo_sid_write((int)(address), (int)(data))
#define CRSID_PLAY_HOOK() pmnfo_loop_play_call()

#include "libcRSID.c"
