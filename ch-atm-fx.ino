// ch-atm-fx 1.3: AtmFx demo — four-voice ATMlib2FX playback on the buzzer,
// with a flash song table and an SD-card jukebox.
//
// The engine (decoder, mixer, CH32 PWM/16 kHz sample ISR, flash and SD fetch)
// lives in the bundled `AtmFx/` library; this sketch is only the device boundary:
//
//   boot  -> atmfx::begin() (buzzer timer + 16 kHz ISR, once), then
//            atmfx::sdInit(). If a FAT card mounts and /ATMFX/ holds at least
//            one *.BIN, the demo enters SD mode and plays the first file;
//            otherwise it plays SONGS[0] from flash.
//   loop  -> one music-tick service after gfx_wait(), A pauses/resumes,
//            LEFT/RIGHT pick the previous/next file of the active source and
//            play it at once, START swaps SD/flash when both exist, and a
//            finite 0xC0 song that ends moves on. A 0xC1 loop never ends.
//   card  -> a read failure stops the player, shows CARD ERROR for ~1.5 s and
//            returns to the flash table (or the previous mode).
//
// The flash table is src/songs.h, generated from src/songs/*.json by
// `make songs` and committed, so a plain `make build` needs no upstream
// checkout. `make sd` copies the same streams into build/sd/ATMFX/ as 8.3
// files for the emulator and for a real card. Streams are exported with
// --ring 64 to match ATM_FX_COMPACT_RING in AtmFx/src/atmfx/atmfx_config.h.
//
// AtmFx owns the buzzer exclusively: no audio:: call anywhere in this sketch,
// and Audio.cpp is not in the map. The library needs the default
// `periph=game` menu (TIM_MODULE_ONLY): PERIPH=full's HardwareTimer.cpp
// defines the TIM2_UP_IRQHandler / TIM1_UP_IRQHandler vectors as well.
//
// Save magic ATMF is reserved for this project; the demo stores nothing.
#include <CHGame.h>
#include <Fat.h>
#include <SdSpi.h>

#include <AtmFx.h>

#include "src/game.hpp"
#include "src/render.hpp"
#include "src/songs.h"

namespace {

const char *const TAG = "ch-atm-fx 1.3";
game::State st;

// The SD file list, scanned once at boot. Display form ("CHORD.BIN"), which
// atmfx_play_file() accepts as-is (it re-pads to the FAT 11-character name).
char sdNames[game::SD_MAX_FILES][13];
uint8_t sdCount = 0;
bool sdMounted = false;

// ~1.5 s at 60 fps for the CARD ERROR panel.
constexpr uint16_t ERROR_FRAMES = 90;
uint16_t errorFrames = 0;

// 11-character FAT name -> "CHORD.BIN" (no NUL in the source).
bool displayName(const char name83[11], char out[13]) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < 8 && name83[i] != ' '; ++i)
        out[n++] = name83[i];
    uint8_t e = 0;
    while (e < 3 && name83[8 + e] != ' ')
        ++e;
    if (n == 0)
        return false;
    if (e > 0) {
        out[n++] = '.';
        for (uint8_t i = 0; i < e; ++i)
            out[n++] = name83[8 + i];
    }
    out[n] = '\0';
    return true;
}

// One directory scan; the file order is the directory's, capped at 16. Uses
// gfx_chunkScratch(), which is free after gfx_begin and before the first flush.
uint8_t scanSd() {
    fat::File dir;
    uint8_t *buf = gfx_chunkScratch();
    if (fat::folder(ATMFX_SD_FOLDER, dir, buf) != fat::OK)
        return 0;

    uint8_t n = 0;
    for (uint8_t skip = 0; skip < game::SD_MAX_FILES; ++skip) {
        fat::File f;
        char name[11];
        if (fat::match(dir, "????????BIN", skip, f, name, buf) != fat::OK)
            break;
        if (displayName(name, sdNames[n]))
            ++n;
    }
    return n;
}

// The device half of game::Action::Play: flash table or SD file depending on
// the state's source.
bool playSelected() {
    if (st.source == game::Source::Sd) {
        if (st.song >= sdCount)
            return false;
        atmfx::sdClearError();
        return atmfx::playFile(sdNames[st.song]);
    }
    if (st.song >= SONG_COUNT)
        return false;
    return atmfx::playFlash(SONGS[st.song].data, SONGS[st.song].len);
}

// Stop, latch CARD ERROR and (when the rules choose Play) fall back at once.
// The fallback is the boot case: no flash song has been tried yet.
void handlePlayFailure() {
    atmfx::stop();
    atmfx::sdClearError();
    const game::Action a = game::cardFailed(st);
    if (a == game::Action::Play) {
        if (playSelected()) {
            if (game::isBoot(st))
                game::started(st);
        } else {
            atmfx::stop();
            (void)game::cardFailed(st);
        }
    }
    if (game::isCardError(st))
        errorFrames = ERROR_FRAMES;
}

void apply(game::Action a) {
    switch (a) {
    case game::Action::Pause:
        atmfx::pause();
        break;
    case game::Action::Resume:
        atmfx::resume();
        break;
    case game::Action::Stop:
        atmfx::stop();
        break;
    case game::Action::Play:
        if (playSelected()) {
            if (game::isBoot(st))
                game::started(st);
        } else {
            handlePlayFailure();
        }
        break;
    case game::Action::None:
        break;
    }
}

} // namespace

void setup() {
    chgame.boot();
    dbg::begin(TAG);
    gfx_begin(GFX_DIV2, GFX_12BPP);
    pal::init();

    atmfx::begin(); // buzzer timer/PWM + 16 kHz sample ISR, engine reset

    // ~1 s with a slow card, ~15 ms with none. The mount uses the chunk
    // scratch buffer, which is free before the first flush.
    sdMounted = atmfx::sdInit();
    sdCount = sdMounted ? scanSd() : 0;

    game::boot(st, (uint8_t)SONG_COUNT, sdCount);
    apply(game::Action::Play);

    chgame.setFrameRate(60);
}

void loop() {
    dbg::poll();
    if (!chgame.nextFrame())
        return;

    chgame.pollButtons();
    if (!game::isCardError(st)) {
        if (chgame.justPressed(A_BUTTON))
            apply(game::pressA(st));
        else if (chgame.justPressed(RIGHT_BUTTON))
            apply(game::nextSong(st, game::activeCount(st)));
        else if (chgame.justPressed(LEFT_BUTTON))
            apply(game::prevSong(st, game::activeCount(st)));
        else if (chgame.justPressed(START_BUTTON))
            apply(game::toggleSource(st));
    }

    // A read that failed during the previous frame's service().
    if (st.source == game::Source::Sd && atmfx::sdError() && !game::isCardError(st))
        handlePlayFailure();

    // A playing finite stream stops itself at its END record; move on. A loop
    // stream never reports inactive, and a paused one keeps its position.
    apply(game::advanceIfEnded(st, atmfx::isActive(), game::activeCount(st)));

    if (game::isCardError(st)) {
        if (errorFrames == 0)
            apply(game::cardErrorTimeout(st));
        else
            --errorFrames;
    }

    pal::tick();

    gfx_wait();
    atmfx::service(); // ring refill: only between gfx_wait and the flush

    // The refill itself can be the read that fails.
    if (st.source == game::Source::Sd && atmfx::sdError() && !game::isCardError(st))
        handlePlayFailure();

    uint8_t live[game::CHANNELS];
    for (uint8_t i = 0; i < game::CHANNELS; ++i)
        live[i] = atmfx::channelVolume(i);
    const game::Levels levels = game::levelsFrom(live);

    const bool sd = st.source == game::Source::Sd && st.song < sdCount;
    const char *name = sd ? sdNames[st.song] : SONGS[st.song].name;
    const bool looping = sd ? game::isLoopMagic(atmfx::sdMagic()) : game::isLoop(SONGS[st.song].data);

    pal::commit();
    drawScreen(st, levels, name, looping, game::activeCount(st));
    gfx_flushAsync();
}
