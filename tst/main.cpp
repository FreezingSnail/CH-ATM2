// Host tests for the pure rules. Run with `make test`.
//
// The wave 0/2 spike's mixer/progression tests are gone with the spike code:
// the mixer now lives in the CHAtm library and is tested there
// (CHAtm/tst/main.cpp, `make test`). What is left is this demo's own rules —
// the player state machine, song selection and auto-advance, the level mapping
// and the retained template spark regression — plus the committed song table,
// whose streams must stay decodable inside the 64-byte ring.

#include <cstdio>
#include <cstring>

#include "game.hpp"
#include "songs.h"
#include "template_game.hpp"

static int checks;
static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(cond)) {                                                                             \
            ++failures;                                                                            \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                            \
        }                                                                                          \
    } while (0)

// --- player state machine --------------------------------------------------

static void testBoot() {
    game::State s;
    CHECK(game::isBoot(s));
    CHECK(!game::isPlaying(s));
    CHECK(!game::isPaused(s));
    CHECK(s.song == 0);
    CHECK(std::strcmp(game::phaseName(s), "BOOT") == 0);

    // A before the first stream does nothing: no pause of a player that never
    // armed, and booting is not interruptible.
    CHECK(game::pressA(s) == game::Action::None);
    CHECK(game::isBoot(s));

    // No auto-advance from boot even though the player is inactive.
    CHECK(game::advanceIfEnded(s, false, 2) == game::Action::None);
    CHECK(s.song == 0);

    game::started(s);
    CHECK(game::isPlaying(s));
    CHECK(std::strcmp(game::phaseName(s), "PLAY") == 0);
}

static void testPauseResume() {
    game::State s;
    game::started(s);

    CHECK(game::pressA(s) == game::Action::Pause);
    CHECK(game::isPaused(s));
    CHECK(!game::isPlaying(s));
    CHECK(std::strcmp(game::phaseName(s), "PAUSE") == 0);

    // A paused stream never auto-advances, even if the player reports
    // inactive: the position belongs to the user.
    CHECK(game::advanceIfEnded(s, false, 2) == game::Action::None);
    CHECK(s.song == 0);

    CHECK(game::pressA(s) == game::Action::Resume);
    CHECK(game::isPlaying(s));

    // A long sequence toggles both ways every time.
    for (int i = 0; i < 10; ++i) {
        CHECK(game::pressA(s) == game::Action::Pause);
        CHECK(game::isPaused(s));
        CHECK(game::pressA(s) == game::Action::Resume);
        CHECK(game::isPlaying(s));
    }
}

static void testSelect() {
    game::State s;
    game::started(s);

    // The d-pad always plays immediately, so the result is Play, not a phase
    // toggle.
    CHECK(game::nextSong(s, 2) == game::Action::Play);
    CHECK(s.song == 1);
    CHECK(game::isPlaying(s));
    CHECK(game::nextSong(s, 2) == game::Action::Play);
    CHECK(s.song == 0); // wraps
    CHECK(game::prevSong(s, 2) == game::Action::Play);
    CHECK(s.song == 1); // wraps the other way
    CHECK(game::prevSong(s, 2) == game::Action::Play);
    CHECK(s.song == 0);

    // Selecting while paused resumes that song rather than staying silent.
    CHECK(game::pressA(s) == game::Action::Pause);
    CHECK(game::isPaused(s));
    CHECK(game::nextSong(s, 2) == game::Action::Play);
    CHECK(game::isPlaying(s));
    CHECK(s.song == 1);

    // No songs: nothing to do, and the index does not move.
    game::State empty;
    CHECK(game::nextSong(empty, 0) == game::Action::None);
    CHECK(game::prevSong(empty, 0) == game::Action::None);
    CHECK(empty.song == 0);
    CHECK(game::isBoot(empty));

    // A single song wraps onto itself and still plays.
    game::State one;
    game::started(one);
    CHECK(game::nextSong(one, 1) == game::Action::Play);
    CHECK(one.song == 0);
    CHECK(game::prevSong(one, 1) == game::Action::Play);
    CHECK(one.song == 0);

    // Three songs step forwards and backwards by one.
    game::State three;
    three.song = 2;
    game::started(three);
    CHECK(game::nextSong(three, 3) == game::Action::Play);
    CHECK(three.song == 0);
    CHECK(game::prevSong(three, 3) == game::Action::Play);
    CHECK(three.song == 2);
}

static void testAutoAdvance() {
    game::State s;
    game::started(s);

    CHECK(game::advanceIfEnded(s, true, 2) == game::Action::None); // still playing
    CHECK(s.song == 0);

    // END reached: move to the next song and keep playing.
    CHECK(game::advanceIfEnded(s, false, 2) == game::Action::Play);
    CHECK(s.song == 1);
    CHECK(game::isPlaying(s));
    CHECK(game::advanceIfEnded(s, false, 2) == game::Action::Play);
    CHECK(s.song == 0); // wraps after the last finite song
    CHECK(game::isPlaying(s));

    // A paused song is not advanced even if the caller passes inactive.
    CHECK(game::pressA(s) == game::Action::Pause);
    CHECK(game::advanceIfEnded(s, false, 2) == game::Action::None);
    CHECK(s.song == 0);
    CHECK(game::isPaused(s));

    // No songs: an ended player cannot advance anywhere.
    game::State empty;
    game::started(empty);
    CHECK(game::advanceIfEnded(empty, false, 0) == game::Action::None);
    CHECK(empty.song == 0);
}

// --- sources: boot, START toggle, card errors ------------------------------

static void testSourceBoot() {
    game::State s;
    game::boot(s, 2, 0);
    CHECK(s.source == game::Source::Flash);
    CHECK(s.flashCount == 2);
    CHECK(s.sdCount == 0);
    CHECK(game::activeCount(s) == 2);
    CHECK(game::isBoot(s));
    CHECK(!game::hasBothSources(s));

    game::boot(s, 2, 3);
    CHECK(s.source == game::Source::Sd); // the card wins when it has files
    CHECK(s.song == 0);
    CHECK(game::activeCount(s) == 3);
    CHECK(game::hasBothSources(s));
    CHECK(!s.hasPrev);

    game::State none;
    game::boot(none, 0, 0);
    CHECK(none.source == game::Source::Flash);
    CHECK(game::activeCount(none) == 0);

    // A source label for the panel.
    CHECK(std::strcmp(game::sourceName(game::Source::Sd), "SD") == 0);
    CHECK(std::strcmp(game::sourceName(game::Source::Flash), "FLASH") == 0);
}

static void testToggleSource() {
    game::State s;
    game::boot(s, 2, 3); // starts in SD
    CHECK(game::toggleSource(s) == game::Action::Play);
    CHECK(s.source == game::Source::Flash);
    CHECK(game::isPlaying(s));
    CHECK(s.hasPrev);
    CHECK(s.prevSource == game::Source::Sd);

    // A three-song SD index fits when going back to SD ...
    s.song = 2;
    CHECK(game::toggleSource(s) == game::Action::Play);
    CHECK(s.source == game::Source::Sd);
    CHECK(s.song == 2);

    // ... but clamps when the other source has fewer songs.
    CHECK(game::toggleSource(s) == game::Action::Play);
    CHECK(s.source == game::Source::Flash);
    CHECK(s.song == 0); // flash count is 2

    // START does nothing with only one source.
    game::State flashOnly;
    game::boot(flashOnly, 2, 0);
    CHECK(game::toggleSource(flashOnly) == game::Action::None);
    CHECK(flashOnly.source == game::Source::Flash);

    game::State sdOnly;
    game::boot(sdOnly, 0, 2);
    CHECK(game::toggleSource(sdOnly) == game::Action::None);
    CHECK(sdOnly.source == game::Source::Sd);

    // Not while the error panel is up.
    game::State err;
    game::boot(err, 2, 2);
    err.phase = game::Phase::CardError;
    CHECK(game::toggleSource(err) == game::Action::None);
}

static void testCardError() {
    // The boot scan chose SD but the first file would not play: no previous
    // mode exists, so the rules fall straight back to flash.
    game::State s;
    game::boot(s, 2, 3);
    CHECK(game::cardFailed(s) == game::Action::Play);
    CHECK(s.source == game::Source::Flash);
    CHECK(game::isBoot(s));
    CHECK(!game::isCardError(s));

    // A failure while playing SD: error panel, then back to flash.
    game::State m;
    game::boot(m, 2, 3);
    game::started(m);
    m.song = 1;
    CHECK(game::cardFailed(m) == game::Action::Stop);
    CHECK(game::isCardError(m));
    CHECK(std::strcmp(game::phaseName(m), "ERROR") == 0);
    // Buttons and auto-advance are inert on the panel.
    CHECK(game::pressA(m) == game::Action::None);
    CHECK(game::advanceIfEnded(m, false, 3) == game::Action::None);
    CHECK(game::nextSong(m, 3) == game::Action::None);
    CHECK(game::cardErrorTimeout(m) == game::Action::Play);
    CHECK(m.source == game::Source::Flash);
    CHECK(m.song == 0);
    CHECK(game::isPlaying(m));
    CHECK(!game::isCardError(m));

    // No flash table: the panel returns to the SD list instead.
    game::State only;
    game::boot(only, 0, 2);
    game::started(only);
    CHECK(game::cardFailed(only) == game::Action::Stop);
    CHECK(game::cardErrorTimeout(only) == game::Action::Play);
    CHECK(only.source == game::Source::Sd);
    CHECK(only.song == 0);
    CHECK(game::isPlaying(only));

    // A timeout with no error is a no-op.
    game::State fine;
    game::started(fine);
    CHECK(game::cardErrorTimeout(fine) == game::Action::None);
}

// --- level mapping ---------------------------------------------------------

static void testLevels() {
    const uint8_t live[game::CHANNELS] = {80, 80, 64, 90};
    const game::Levels l = game::levelsFrom(live);
    CHECK(l.vol[0] == 80);
    CHECK(l.vol[1] == 80);
    CHECK(l.vol[2] == 64);
    CHECK(l.vol[3] == 90);
    CHECK(!game::silent(l));

    const uint8_t quiet[game::CHANNELS] = {0, 0, 0, 0};
    CHECK(game::silent(game::levelsFrom(quiet)));

    // Out-of-range values clamp to MAX_VOL rather than wrapping a bar.
    const uint8_t loud[game::CHANNELS] = {255, 200, 128, 127};
    const game::Levels c = game::levelsFrom(loud);
    CHECK(c.vol[0] == game::MAX_VOL);
    CHECK(c.vol[1] == game::MAX_VOL);
    CHECK(c.vol[2] == game::MAX_VOL);
    CHECK(c.vol[3] == game::MAX_VOL);
}

static void testBars() {
    CHECK(game::barPixels(0, 40) == 0);
    CHECK(game::barPixels(game::MAX_VOL, 40) == 40);
    CHECK(game::barPixels(80, 40) == 25); // 80*40/127 = 25.2 -> 25
    CHECK(game::barPixels(64, 40) == 20);
    CHECK(game::barPixels(90, 40) == 28);  // 28.3 -> 28
    CHECK(game::barPixels(1, 40) == 0);    // 0.31 rounds to 0
    CHECK(game::barPixels(2, 40) == 1);    // 0.63 rounds to 1
    CHECK(game::barPixels(200, 40) == 40); // clamped first
    for (int v = 0; v < 128; ++v)
        CHECK(game::barPixels((uint8_t)v, 40) <= 40);
}

// --- song table and stream framing -----------------------------------------

// ATM_COMPACT_RING in CHAtm/src/chatm/chatm_config.h. A record longer
// than the ring is rejected at runtime (error 2), so every committed stream is
// walked here and must fit.
static constexpr uint32_t RING = 64;

// One pass over a compact stream. 0xC0 has no header; 0xC1 carries a u24
// loop-start offset after the magic. Each record is <len> then len-1 more
// bytes (the length includes itself; the decoder's walk requires
// `pos == len`). Returns true when the walk lands exactly on the final END
// byte and every record fits `ring`.
static bool walkStream(const uint8_t *d, uint32_t len, uint32_t ring) {
    if (d == nullptr || len < 2)
        return false;
    uint32_t pos;
    if (d[0] == game::MAGIC_FINITE)
        pos = 1;
    else if (d[0] == game::MAGIC_LOOP)
        pos = 4; // magic + u24 loop_start_rel
    else
        return false;
    if (pos > len)
        return false;
    while (pos < len) {
        const uint32_t rec = d[pos];
        if (rec == 0)
            return pos + 1 == len; // END is the last byte
        if (rec < 3 || rec > ring)
            return false;
        pos += rec;
    }
    return false; // no END: truncated or malformed
}

// The SD copies made by `make sd` are the same stream bytes, renamed to 8.3.
// This mirrors the Makefile's SD_NAME_<id> mapping (chordloop -> CHORD.BIN,
// one_shot -> ONESHOT.BIN) and keeps the walk applied to what the card plays.
static const char *const SD_FILES[] = {"CHORD.BIN", "ONESHOT.BIN"};

static void testSdNames() {
    CHECK(SONG_COUNT == (uint32_t)(sizeof SD_FILES / sizeof SD_FILES[0]));

    for (uint8_t i = 0; i < SONG_COUNT; ++i) {
        CHECK(game::isShortName(SD_FILES[i]));
        // The SD file is the committed stream, so it must walk under the same
        // 64-byte ring bound; the card adds no framing of its own.
        CHECK(walkStream(SONGS[i].data, SONGS[i].len, RING));
    }

    // 8.3 acceptance: 1-8 base characters, optional dot and 0-3 extension.
    CHECK(game::isShortName("A"));
    CHECK(game::isShortName("CHORD.BIN"));
    CHECK(game::isShortName("ONESHOT.BIN"));
    CHECK(game::isShortName("A_B-1.BIN"));
    CHECK(game::isShortName("12345678.123"));
    CHECK(!game::isShortName(nullptr));
    CHECK(!game::isShortName(""));
    CHECK(!game::isShortName(".BIN"));           // no base
    CHECK(!game::isShortName("TOOLONGNM.BIN"));  // 9-character base
    CHECK(!game::isShortName("A.TOOLONG"));      // 7-character extension
    CHECK(!game::isShortName("chord.bin"));      // the card stores uppercase
    CHECK(!game::isShortName("A..B"));           // two dots
    CHECK(!game::isShortName("A/B.BIN"));
    CHECK(!game::isShortName("A B.BIN"));

    // The loop tag comes from the first byte for both sources.
    CHECK(game::isLoopMagic(game::MAGIC_LOOP));
    CHECK(!game::isLoopMagic(game::MAGIC_FINITE));
    CHECK(game::isLoopMagic(SONGS[0].data[0]) == game::isLoop(SONGS[0].data));
    CHECK(game::isLoopMagic(SONGS[1].data[0]) == game::isLoop(SONGS[1].data));
}

static void testSongs() {
    CHECK(SONG_COUNT >= 2);
    CHECK(SONG_COUNT == (uint32_t)(sizeof SONGS / sizeof SONGS[0]));

    // ch-atm/src/songs.h is generated from the sorted ch-atm/src/songs/*.json list:
    // chordloop (the 0xC1 loop) first, one_shot (finite) second.
    CHECK(std::strcmp(SONGS[0].name, "CHORDLOOP") == 0);
    CHECK(std::strcmp(SONGS[1].name, "ONE SHOT") == 0);
    CHECK(game::isLoop(SONGS[0].data));
    CHECK(!game::isLoop(SONGS[1].data));

    // The table and the arrays have to agree; stream2h emits <symbol>_LEN.
    CHECK(SONGS[0].len == (uint32_t)song_chordloop_LEN);
    CHECK(SONGS[1].len == (uint32_t)song_one_shot_LEN);
    CHECK(sizeof(song_chordloop) == (size_t)song_chordloop_LEN);
    CHECK(sizeof(song_one_shot) == (size_t)song_one_shot_LEN);

    for (uint8_t i = 0; i < SONG_COUNT; ++i) {
        CHECK(SONGS[i].name != nullptr);
        CHECK(SONGS[i].name[0] != '\0');
        CHECK(SONGS[i].data != nullptr);
        CHECK(SONGS[i].len >= 2);
        // playFlash() accepts only these two magics.
        CHECK(SONGS[i].data[0] == game::MAGIC_FINITE || SONGS[i].data[0] == game::MAGIC_LOOP);
        // The last byte is END, so playback stops (or loops) exactly at the end.
        CHECK(SONGS[i].data[SONGS[i].len - 1] == 0x00);
        // Every record fits the 64-byte ring, and the framing is complete.
        CHECK(walkStream(SONGS[i].data, SONGS[i].len, RING));
        // A loop song is exported by `make songs --streaming-loops`; its
        // region is far larger than the ring, which is why the decoder needs
        // the streaming path (ATM_COMPACT_LOOP_STREAMING).
        if (game::isLoop(SONGS[i].data)) {
            const uint32_t rel = (uint32_t)SONGS[i].data[1] | ((uint32_t)SONGS[i].data[2] << 8) |
                                 ((uint32_t)SONGS[i].data[3] << 16);
            CHECK(rel >= 4);
            CHECK(rel < SONGS[i].len);
        }
    }

    // The walker is a real bound, not a no-op: no record fits an 8-byte ring.
    CHECK(!walkStream(SONGS[0].data, SONGS[0].len, 8));
    // Rejections the runtime also makes.
    CHECK(!walkStream(nullptr, 0, RING));
    CHECK(!walkStream(SONGS[0].data, 1, RING));
    const uint8_t bad[3] = {0x42, 0x00, 0x00};
    CHECK(!walkStream(bad, sizeof bad, RING));

    // isLoop() only answers for a real pointer and the loop magic.
    CHECK(!game::isLoop(nullptr));
    const uint8_t finite[2] = {game::MAGIC_FINITE, 0x00};
    const uint8_t looped[2] = {game::MAGIC_LOOP, 0x00};
    CHECK(!game::isLoop(finite));
    CHECK(game::isLoop(looped));
}

// The template's spark rules, kept as a host regression. The demo firmware
// never includes template_game.hpp.
static void testTemplateClamp() {
    template_game::State s;
    for (int i = 0; i < 200; ++i)
        template_game::move(s, -1, -1);
    CHECK(s.px == template_game::PLAYER_R);
    CHECK(s.py == template_game::HUD_H + template_game::PLAYER_R);

    for (int i = 0; i < 400; ++i)
        template_game::move(s, 1, 1);
    CHECK(s.px == template_game::SCREEN_W - 1 - template_game::PLAYER_R);
    CHECK(s.py == template_game::SCREEN_H - 1 - template_game::PLAYER_R);
}

static void testTemplateCollect() {
    template_game::State s;
    s.px = 60;
    s.py = 60;
    s.sx = 100;
    s.sy = 100;
    CHECK(!template_game::collect(s));
    CHECK(s.score == 0);

    s.sx = s.px;
    s.sy = s.py;
    CHECK(template_game::collect(s));
    CHECK(s.score == 1);
    CHECK(s.best == 1);
    CHECK(s.sx >= 8 && s.sx <= template_game::SCREEN_W - 8);
    CHECK(s.sy >= template_game::HUD_H + 8 && s.sy <= template_game::SCREEN_H - 8);

    s.sx = s.px;
    s.sy = s.py;
    CHECK(template_game::collect(s));
    CHECK(s.score == 2);
    CHECK(s.best == 2);
}

static void testTemplateRandom() {
    template_game::State a;
    template_game::State b;
    for (int i = 0; i < 32; ++i)
        CHECK(template_game::nextRand(a) == template_game::nextRand(b));
    const uint32_t first = a.rng;
    CHECK(template_game::nextRand(a) != first);
}

static void testTemplateReset() {
    template_game::State s;
    s.score = 9;
    s.best = 12;
    template_game::resetRun(s);
    CHECK(s.score == 0);
    CHECK(s.best == 12);
    CHECK(s.px == 64);
    CHECK(s.py == 92);
}

int main() {
    testTemplateClamp();
    testTemplateCollect();
    testTemplateRandom();
    testTemplateReset();
    testBoot();
    testPauseResume();
    testSelect();
    testAutoAdvance();
    testSourceBoot();
    testToggleSource();
    testCardError();
    testLevels();
    testBars();
    testSdNames();
    testSongs();
    std::printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
