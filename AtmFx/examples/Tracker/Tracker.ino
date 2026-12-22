#include <CHGame.h>
#include <AtmFx.h>

// Absolute pattern offsets, then four entry indices. Two voices share
// pattern 2. The second voice transposes it down an octave.
static const uint8_t song[] = {
    ATM_SCORE_FMT_FULL, 4, 15,0, 25,0, 35,0, 44,0, 4, 0,1,3,3,
    ATM_CMD_M_SET_TEMPO(50), ATM_CMD_M_SET_VOLUME(64),
    ATM_CMD_M_SET_LOOP_PATTERN(0), ATM_CMD_M_CALL_REPEAT(2, 4), ATM_CMD_I_STOP,
    ATM_CMD_M_SET_TRANSPOSITION(-12), ATM_CMD_M_SET_VOLUME(40),
    ATM_CMD_M_SET_LOOP_PATTERN(1), ATM_CMD_M_CALL_REPEAT(2, 4), ATM_CMD_I_STOP,
    ATM_CMD_I_NOTE_C4, ATM_CMD_M_DELAY_TICKS(6),
    ATM_CMD_I_NOTE_G4, ATM_CMD_M_DELAY_TICKS(6),
    ATM_CMD_I_NOTE_E4, ATM_CMD_M_DELAY_TICKS(6),
    ATM_CMD_I_NOTE_A4, ATM_CMD_M_DELAY_TICKS(6), ATM_CMD_I_RETURN,
    ATM_CMD_I_STOP
};

void setup() {
    chgame.boot();
    gfx_begin(GFX_DIV2, GFX_12BPP);
    atmfx::begin();
    atmfx::playTracker(song, sizeof song);
}

void loop() {
    // Flash tracker playback runs entirely from the timer.
}
