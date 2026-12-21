#pragma once
// The template's spark rules, retained unchanged as a host regression for the
// native test harness. The spike does not use them; firmware never includes
// this header. See ../../template/src/game.hpp for the original.

#include <cstdint>

namespace template_game {

constexpr int16_t SCREEN_W = 128;
constexpr int16_t SCREEN_H = 128;
constexpr int16_t HUD_H = 34; // the panel; play area starts below it
constexpr int16_t PLAYER_R = 5;
constexpr int16_t SPARK_R = 4;
constexpr int16_t SPEED = 2;

struct State {
    int16_t px = 64;
    int16_t py = 92;
    int16_t sx = 40;
    int16_t sy = 56;
    uint16_t score = 0;
    uint16_t best = 0;
    uint32_t rng = 0x9E3779B9u;
};

inline int16_t clamp16(int16_t v, int16_t lo, int16_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// xorshift32: deterministic in tests and in the emulator.
inline uint32_t nextRand(State &s) {
    s.rng ^= s.rng << 13;
    s.rng ^= s.rng >> 17;
    s.rng ^= s.rng << 5;
    return s.rng;
}

inline void move(State &s, int8_t dx, int8_t dy) {
    s.px = clamp16((int16_t)(s.px + dx * SPEED), PLAYER_R, SCREEN_W - 1 - PLAYER_R);
    s.py = clamp16((int16_t)(s.py + dy * SPEED), HUD_H + PLAYER_R, SCREEN_H - 1 - PLAYER_R);
}

inline bool touching(const State &s) {
    const int32_t dx = s.px - s.sx;
    const int32_t dy = s.py - s.sy;
    const int32_t reach = PLAYER_R + SPARK_R;
    return dx * dx + dy * dy <= reach * reach;
}

// Score the spark if it touches the player and scatter it inside the field.
inline bool collect(State &s) {
    if (!touching(s))
        return false;
    if (s.score < UINT16_MAX)
        s.score++;
    if (s.score > s.best)
        s.best = s.score;
    s.sx = (int16_t)(8 + nextRand(s) % (SCREEN_W - 16));
    s.sy = (int16_t)(HUD_H + 8 + nextRand(s) % (SCREEN_H - HUD_H - 16));
    return true;
}

// New run: score to zero, best and rng kept.
inline void resetRun(State &s) {
    s.px = 64;
    s.py = 92;
    s.score = 0;
}

} // namespace template_game
