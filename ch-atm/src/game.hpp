#pragma once
// Pure rules for the CHAtm demo: the player state machine, song selection and
// the visualiser's level mapping. No Arduino and no CHGame headers; host-tested
// in tst/main.cpp. Everything the device boundary does with CHAtm
// (begin/playFlash/playFile/service/pause/resume) is driven from here by phase
// + action.

#include <cstdint>

namespace game {

constexpr uint8_t CHANNELS = 4;  // three squares + LFSR noise
constexpr uint8_t MAX_VOL = 127; // ATMlib2FX's MAX_VOLUME

// Compact stream magics (CHAtm/chatm/backend_flash.h rejects anything else):
// a finite 0xC0 stream stops at its END record, a 0xC1 stream wraps forever.
// The magic is the whole loop/finite question, so the rules layer can answer it
// from the song bytes and no table needs a flag.
constexpr uint8_t MAGIC_FINITE = 0xC0;
constexpr uint8_t MAGIC_LOOP = 0xC1;

// boot  -> playing (after the first playFlash/playFile)
// A     -> paused / playing
// L/R   -> playing a different song (paused or not)
// end   -> the next song, from playing only
// card  -> CARD ERROR (SD read failure), then back to the previous mode
enum class Phase : uint8_t { Boot = 0, Playing, Paused, CardError };

// Where the current song comes from. Both sources share the same rules; the
// device boundary resolves the selection differently (flash table vs. the SD
// file list). START toggles when both exist.
enum class Source : uint8_t { Flash = 0, Sd };

// Number of SD files the demo keeps from the boot scan.
constexpr uint8_t SD_MAX_FILES = 16;

// What the loop must do to the firmware after a transition. `Play` means
// playFlash(SONGS[state.song]) or playFile(SD_NAMES[state.song]) depending on
// `state.source`, and covers boot-style restarts, selection and the
// auto-advance after a finite song ends. `Stop` is a card error: mute now and
// show the error panel.
enum class Action : uint8_t { None = 0, Pause, Resume, Play, Stop };

struct State {
    Phase phase = Phase::Boot;
    Source source = Source::Flash;
    uint8_t song = 0; // index into the active source
    uint8_t flashCount = 0;
    uint8_t sdCount = 0; // 0: no SD source
    // Where to return after a card error (hasPrev is false at boot).
    Source prevSource = Source::Flash;
    uint8_t prevSong = 0;
    bool hasPrev = false;
};

// One-time boot choice: SD when the card scan found files, else flash. The
// first Play action follows.
inline void boot(State &s, uint8_t flashCount, uint8_t sdCount) {
    s.flashCount = flashCount;
    s.sdCount = sdCount;
    s.source = sdCount > 0 ? Source::Sd : Source::Flash;
    s.song = 0;
    s.phase = Phase::Boot;
    s.hasPrev = false;
}

inline uint8_t activeCount(const State &s) {
    return s.source == Source::Sd ? s.sdCount : s.flashCount;
}

inline bool hasBothSources(const State &s) { return s.flashCount > 0 && s.sdCount > 0; }

// Called once, right after chatm::begin() and the first successful play.
inline void started(State &s) { s.phase = Phase::Playing; }

inline bool isPlaying(const State &s) { return s.phase == Phase::Playing; }
inline bool isPaused(const State &s) { return s.phase == Phase::Paused; }
inline bool isBoot(const State &s) { return s.phase == Phase::Boot; }
inline bool isCardError(const State &s) { return s.phase == Phase::CardError; }

// A button. Pause keeps the stream position (CHAtm pause/resume); booting is
// not interruptible, and A does nothing there or on the error panel.
inline Action pressA(State &s) {
    if (s.phase == Phase::Playing) {
        s.phase = Phase::Paused;
        return Action::Pause;
    }
    if (s.phase == Phase::Paused) {
        s.phase = Phase::Playing;
        return Action::Resume;
    }
    return Action::None;
}

// Step the song index, wrapping. Selection always starts playing, which is the
// point of the d-pad here: a paused or ended song should not swallow the press.
inline Action select(State &s, int delta, uint8_t count) {
    if (count == 0 || s.phase == Phase::CardError)
        return Action::None;
    const int next = ((int)s.song + delta) % (int)count;
    s.song = (uint8_t)(next < 0 ? next + count : next);
    s.phase = Phase::Playing;
    return Action::Play;
}

inline Action nextSong(State &s, uint8_t count) { return select(s, 1, count); }
inline Action prevSong(State &s, uint8_t count) { return select(s, -1, count); }

// START: swap source when the card scan found files and the flash table is not
// empty. The index is kept when it still exists in the other source, else 0.
inline Action toggleSource(State &s) {
    if (!hasBothSources(s) || s.phase == Phase::CardError)
        return Action::None;
    s.prevSource = s.source;
    s.prevSong = s.song;
    s.hasPrev = true;
    s.source = s.source == Source::Flash ? Source::Sd : Source::Flash;
    if (s.song >= activeCount(s))
        s.song = 0;
    s.phase = Phase::Playing;
    return Action::Play;
}

// A play/read failure. The device calls this after playFile() returned false
// or sdError() went high. It mutes the player; cardErrorTimeout() returns to
// the previous mode (or to flash when the boot scan itself failed).
inline Action cardFailed(State &s) {
    if (s.phase == Phase::Boot && s.source == Source::Sd && s.flashCount > 0) {
        // Nothing worked yet: fall straight back to the flash table.
        s.source = Source::Flash;
        s.song = 0;
        s.hasPrev = false;
        return Action::Play;
    }
    if (s.phase != Phase::CardError) {
        s.prevSource = s.source;
        s.prevSong = s.song;
        s.hasPrev = true;
    }
    s.phase = Phase::CardError;
    return Action::Stop;
}

// Error panel timeout: restore the previous source (never the failed SD one
// when flash exists), so a removed card cannot loop on the same read.
inline Action cardErrorTimeout(State &s) {
    if (s.phase != Phase::CardError)
        return Action::None;
    if (s.hasPrev && s.prevSource != Source::Sd) {
        s.source = s.prevSource;
        s.song = s.prevSong;
    } else {
        s.source = s.flashCount > 0 ? Source::Flash : Source::Sd;
        s.song = 0;
    }
    const uint8_t count = activeCount(s);
    if (count == 0) {
        s.phase = Phase::Boot;
        return Action::None;
    }
    if (s.song >= count)
        s.song = 0;
    s.phase = Phase::Playing;
    return Action::Play;
}

// Auto-advance: only a playing stream whose player went inactive moves on. A
// paused stream stays paused (its player is still active) and a booting one is
// not started from here. A looping 0xC1 stream never goes inactive, so it just
// keeps playing.
inline Action advanceIfEnded(State &s, bool playerActive, uint8_t count) {
    if (s.phase != Phase::Playing || playerActive)
        return Action::None;
    return select(s, 1, count);
}

// True for a compact loop stream (0xC1). The render layer uses it as a tag;
// playback itself needs nothing from it.
inline bool isLoopMagic(uint8_t magic) { return magic == MAGIC_LOOP; }
inline bool isLoop(const uint8_t *data) { return data != nullptr && data[0] == MAGIC_LOOP; }

// "SD" or "FLASH", the source label on the song panel.
inline const char *sourceName(Source s) { return s == Source::Sd ? "SD" : "FLASH"; }

// An 8.3 name as the card stores it: 1-8 characters, optional dot and 0-3
// uppercase letters/digits (the demo's scan only keeps *.BIN matches).
inline bool isShortName(const char *name) {
    if (name == nullptr)
        return false;
    uint8_t base = 0, ext = 0;
    bool dot = false;
    for (const char *p = name; *p != '\0'; ++p) {
        const char c = *p;
        if (c == '.') {
            if (dot || base == 0)
                return false;
            dot = true;
            continue;
        }
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok)
            return false;
        if (dot) {
            if (++ext > 3)
                return false;
        } else if (++base > 8) {
            return false;
        }
    }
    return base >= 1;
}

// --- visualiser -----------------------------------------------------------

// The four live volumes as the mixer sees them (osc_params_array[].vol):
// 0..127, 0 while paused/stopped. Kept as a plain struct so render.hpp can map
// it to bars without knowing about CHAtm.
struct Levels {
    uint8_t vol[CHANNELS];
};

inline Levels levelsFrom(const uint8_t *live) {
    Levels l{};
    for (uint8_t i = 0; i < CHANNELS; ++i) {
        const uint8_t v = live[i];
        l.vol[i] = v > MAX_VOL ? MAX_VOL : v;
    }
    return l;
}

// A volume as a bar height in pixels, rounded to nearest, 0..maxPx.
inline uint8_t barPixels(uint8_t vol, uint8_t maxPx) {
    if (vol > MAX_VOL)
        vol = MAX_VOL;
    return (uint8_t)(((uint16_t)vol * maxPx + MAX_VOL / 2) / MAX_VOL);
}

// True when every voice is silent (stop/pause, or the stream muted them).
inline bool silent(const Levels &l) {
    for (uint8_t i = 0; i < CHANNELS; ++i)
        if (l.vol[i] != 0)
            return false;
    return true;
}

inline const char *phaseName(const State &s) {
    switch (s.phase) {
    case Phase::Playing:
        return "PLAY";
    case Phase::Paused:
        return "PAUSE";
    case Phase::CardError:
        return "ERROR";
    case Phase::Boot:
    default:
        return "BOOT";
    }
}

} // namespace game
