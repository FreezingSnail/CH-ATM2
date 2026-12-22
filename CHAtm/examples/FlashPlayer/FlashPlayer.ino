#include <CHGame.h>
#include <CHAtm.h>

// Compact finite stream with a single note and a stop.
static const uint8_t song[] = {
    0xC0, 7, 24, 1, 3, ATM_CMD_M_SET_VOLUME(64), ATM_CMD_I_NOTE_C4,
    5, 0, 1, 1, ATM_CMD_I_STOP, 0
};

void setup() {
    chgame.boot();
    gfx_begin(GFX_DIV2, GFX_12BPP);
    chatm::begin();
    chatm::playFlash(song, sizeof song);
}

void loop() {
    chatm::service();
}
