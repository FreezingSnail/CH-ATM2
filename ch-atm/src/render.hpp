#pragma once
// Device drawing only. Included by the .ino after <CHGame.h>.
//
// Deterministic: the picture is a pure function of the player state, the
// selected song's name/flags and the four live volumes read after gfx_wait(),
// so `make emu-check` can pin it.

#include <CHGame.h>

#include "game.hpp"

inline void drawLevels(const game::Levels &l) {
    // Four bars, one per voice: three squares then the LFSR noise. They sit
    // below the CHANNELS label (y 86) so no bar overlaps a panel.
    constexpr int16_t BAR_W = 18;
    constexpr int16_t BAR_GAP = 6;
    constexpr int16_t X0 = 16;
    constexpr int16_t BASE_Y = 112; // the bar's bottom row
    constexpr int16_t MAX_H = 20;   // the tallest bar, in pixels

    for (uint8_t i = 0; i < game::CHANNELS; ++i) {
        const int16_t x = (int16_t)(X0 + i * (BAR_W + BAR_GAP));
        const uint8_t h = game::barPixels(l.vol[i], MAX_H);
        gfx_fillRect(x, BASE_Y - MAX_H, BAR_W, MAX_H, FELT_DK);
        if (h > 0) {
            const uint8_t color = i == 3 ? CYAN : (i == 0 ? GOLD : WHITE);
            gfx_fillRect(x + 1, (int16_t)(BASE_Y - h + 1), BAR_W - 2, (int16_t)(h - 1), color);
        }
    }
}

// The card error panel: a read failed (or a file would not play). The .ino
// stops the player and returns to the previous mode after a short delay.
inline void drawCardError(const char *songName) {
    gfx_clear(FELT);
    panel(8, 20, 112, 72, 4, FELT_DK, RED);
    text35((int16_t)(64 - text35Width("CARD ERROR") / 2), 30, "CARD ERROR", RED);
    text35((int16_t)(64 - text35Width("SD READ FAILED") / 2), 44, "SD READ FAILED", FELT_LT);
    if (songName != nullptr)
        text35((int16_t)(64 - text35Width(songName) / 2), 58, songName, FELT_LT);
    text35((int16_t)(64 - text35Width("BACK TO FLASH") / 2), 76, "BACK TO FLASH", WHITE);
}

// songName is SONGS[s.song].name or the SD file name, looping the stream's
// 0xC1 flag, songCount the active source's count.
inline void drawScreen(const game::State &s, const game::Levels &l, const char *songName,
                       bool looping, uint8_t songCount) {
    if (game::isCardError(s)) {
        drawCardError(songName);
        return;
    }

    const bool playing = game::isPlaying(s);
    const bool paused = game::isPaused(s);
    gfx_clear(FELT);

    panel(4, 4, 120, 24, 4, FELT_DK, GOLD);
    text35(8, 9, "CH-ATM DEMO", WHITE);
    text35(8, 19, "4CH 16KHZ PWM", FELT_LT);

    panel(8, 34, 112, 26, 4, FELT_DK, playing ? GOLD : FELT_LT);
    const bool sd = s.source == game::Source::Sd;
    const char *source = game::sourceName(s.source);
    text35(12, 39, source, sd ? CYAN : FELT_LT);
    char index[12], *p = index;
    p = fmtInt(p, (int32_t)s.song + 1);
    p = fmtStr(p, "/");
    fmtInt(p, songCount);
    text35((int16_t)(16 + text35Width(source)), 39, index, FELT_LT);
    const char *tag = looping ? "LOOP" : "ONCE";
    text35((int16_t)(116 - text35Width(tag)), 39, tag, looping ? CYAN : FELT_LT);
    text35(12, 48, songName, playing ? GOLD : FELT_LT);

    panel(8, 64, 112, 18, 4, FELT_DK, paused ? RED : CYAN);
    text35(12, 69, paused ? "PAUSED (A)" : "PLAYING", paused ? RED : WHITE);

    text35(8, 85, "CHANNELS", FELT_LT);
    drawLevels(l);

    const char *hint = paused ? "A:PLAY L/R:SONG" : "A:PAUSE L/R:SONG";
    if (game::hasBothSources(s))
        hint = paused ? "A:PLAY L/R:SONG ST:SRC" : "A:PAUSE L/R:SONG ST:SRC";
    text35(8, 118, hint, FELT_LT);
}
