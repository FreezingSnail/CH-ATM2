# ch-atm-fx wave 6 — SD jukebox mode

Date: 2026-11-30. Wave 6 of the AtmFx port (`../../docs/atmfx-port.md` in the
CHGame workspace): the demo gains an SD-card jukebox beside the committed flash
table. The library side is `../../AtmFx/output-wave6.md` in the CHGame
workspace.

## Files

```
ch-atm-fx.ino              REWRITTEN  boot scan, SD/flash play, card error
src/game.hpp               CHANGED    Source, CardError, boot/toggle/error rules,
                                      isShortName/isLoopMagic, counters
src/render.hpp             CHANGED    source tag, ST:SRC hint, CARD ERROR panel
tst/main.cpp               CHANGED    +75 checks: source boot/toggle/error,
                                      8.3 names, SD copies walk the ring
Makefile                   CHANGED    sd, sd-empty, sd-bad, no-sd, sd-check;
                                      EMU_SD default (empty card folder)
README.md                  CHANGED    card layout, commands, real-card steps
```

## Boot and the SD scan

`setup()` calls `atmfx::begin()`, then `atmfx::sdInit()` (~1 s with a slow
card, ~15 ms with none). When a FAT16/FAT32 volume mounted, `scanSd()` reads
`/ATMFX/` once with `fat::folder` + `fat::match(dir, "????????BIN", skip, …)`,
using `gfx_chunkScratch()` (free after `gfx_begin`, before the first flush).
It converts each 11-char name to display form (`CHORD.BIN`) and keeps at most
16. `game::boot(state, SONG_COUNT, sdCount)` chooses SD when `sdCount > 0`,
otherwise flash; the first `Action::Play` follows immediately.

Decision: **`/ATMFX/` rather than the card root.** `fat::folder` is not
awkward, and the folder keeps `make sd`'s output separate from anything else
on the card. The demo never writes to the card.

## Rules (`src/game.hpp`, still pure)

```cpp
enum class Source : uint8_t { Flash, Sd };
enum class Phase  : uint8_t { Boot, Playing, Paused, CardError };
enum class Action : uint8_t { None, Pause, Resume, Play, Stop };
struct State { Phase phase; Source source; uint8_t song;
               uint8_t flashCount, sdCount;
               Source prevSource; uint8_t prevSong; bool hasPrev; };

void   boot(State&, uint8_t flashCount, uint8_t sdCount);
uint8_t activeCount(const State&);
Action toggleSource(State&);                 // START; needs both sources
Action cardFailed(State&);                   // mute + error state
Action cardErrorTimeout(State&);             // back to the previous mode
bool   isShortName(const char*);             // 8.3 uppercase+extension
bool   isLoopMagic(uint8_t);
```

- `toggleSource` saves the old source/song, swaps, clamps the index to the new
  source's count (or 0) and returns `Play`. With one source, `None`.
- `cardFailed` at boot (nothing played yet) falls straight back to the flash
  table and returns `Play`; during play it returns `Stop` and enters
  `CardError`.
- `cardErrorTimeout` restores the previous **non-SD** source when there was
  one, else flash; only a card-only build returns to the SD list. A removed
  card therefore cannot loop on the same failing read.
- Buttons and auto-advance are inert on the `CardError` panel.
- The loop tag for an SD song comes from `atmfx::sdMagic()`; the flash tag
  still comes from `SONGS[i].data[0]`, so one `isLoopMagic()` covers both.

## Device loop

Order per frame: buttons (A pause/resume, L/R select + play, START source) →
poll `atmfx::sdError()` from the last `service()` → auto-advance if the player
went inactive → error-panel countdown → `pal::tick()` → `gfx_wait()` →
`atmfx::service()` → poll the error again → read the four live volumes → draw
→ flush. `playFile`/`playFlash` are called outside the DMA window (after a
whole frame has elapsed); a failed play shows the error panel and falls back.

`handlePlayFailure()` stops the player, clears the sticky error, asks the
rules, and performs an immediate boot fallback when the rules return `Play`.
The panel holds 90 frames (~1.5 s at 60 fps). `advanceIfEnded` gets
`activeCount(state)`, so a finite SD `*.BIN` moves to the next SD file and a
`0xC1` file keeps looping.

## `make sd` / `make sd-check`

`make sd` depends on `songs`, clears `build/sd/ATMFX/`, and copies:

| score | card file | bytes |
| --- | --- | --- |
| `chordloop` | `ATMFX/CHORD.BIN` | 2547 |
| `one_shot` | `ATMFX/ONESHOT.BIN` | 524 |

Any other `src/songs/*.json` gets the first 8 uppercase alphanumerics of its
id + `.BIN`, with a duplicate check. The mapping is only in the Makefile; the
firmware lists the card at boot and has no name table.

`make sd-check` (default 10 s, `RIGHT` at 1 s, `--wav`, `--shots`) mounts
`build/sd` and prints the audio-band peak with the existing `wavpeak` target.
`SD_CHECK_SD`, `SD_CHECK_PRESS`, `SD_CHECK_SECONDS`, `SD_WAV_FROM/TO`
override it.

**Deviation:** the brief suggests `--no-sd` for the fallback run, but
`chg_headless` does not parse that flag (only the SDL front end does; an
unknown argument is taken as the output PPM path). The Makefile therefore
mounts `build/no-sd`, an empty FAT folder it creates itself. This also keeps
`make emu` from creating `emulator/sdcard`: the default card is
`EMU_SD := --sd build/no-sd`. `--sd build/sd-empty` (no files) and
`--sd build/sd-bad` (one bad file) cover the two fallback cases.

## Tests

```
AtmFx:      make test -> 13/13 tests passed, 1338 checks, 0 failures
ch-atm-fx:  make test -> PASS: 404 checks, 0 failures   (+75 from wave 4)
```

New demo cases (permanent, native C++, in `tst/main.cpp`):

- `testSourceBoot`: SD wins when the scan found files, else flash; counts,
  `activeCount`, both-sources flag, source labels.
- `testToggleSource`: swap and Play, index kept/clamped, one-source no-op,
  inert on the error panel.
- `testCardError`: boot failure returns `Play` to flash; mid-play failure gives
  `Stop` + `CardError`; A/L/R/auto-advance inert there; timeout restores flash
  (or SD when there is no flash table); timeout outside the panel is a no-op.
- `testSdNames`: the Makefile's `SD_FILES` mapping is 8.3-valid and unique;
  each mapped stream passes the same ≤64 B record walk; `isShortName` rejects
  `.BIN`, 9-char bases, 4-char extensions, lowercase and separators; loop tags
  agree for flash and SD magic.
- The template spark suite and all wave 4 tests are unchanged.

## Gates (both boards)

| Gate | rev1 | rev0 |
| --- | --- | --- |
| `make test` (demo) | 404 checks, 0 failures | (host, board-independent) |
| `make songs` | `src/songs.h` unchanged | — |
| `make sd` | CHORD.BIN 2547 B, ONESHOT.BIN 524 B | — |
| `make build` | 21072 B / 50944 | 21048 B / 50944 |
| `make size` | ram 12792 / 18416 | ram 12792 / 18416 |
| binary extent | 21332 B (two save pages) | 21308 B |
| map `grep -c Audio.cpp` | 0 | 0 |
| map `atm_fx_compact` lines | 8 | 8 |
| `make emu` | 44.7 fps, 135 frames, audio peak 0.390 | 44.7 fps, 134 frames, peak 0.498 |
| new baseline | `39214774261f7262003efff532225ef4791b86b451d5a3c93e26d82fccc9516d` | `39214774261f7262003efff532225ef4791b86b451d5a3c93e26d82fccc9516d` |
| `make emu-check` | PASS | PASS |

The baselines are equal to each other again (the flash-mode screen is
board-independent); the wave 4 pair differed only because the bars had moved
by the capture instant. The screen changed on purpose (source tag `FLASH`, and
`ST:SRC` only when a card is present), so both were re-baselined after
inspecting `make emu`.

Flash went 17028 → 21072 B (rev1) and 16992 → 21048 B (rev0): +4044/+4056 B
for CHSd + the SD backend + the jukebox UI. RAM 11752 → 12792 (+1040 B,
including the 128 B geometry backup for non-destructive `play_file`). Both
boards still have >29 KB flash and 5.6 KB RAM.

## Screens

Run `make sd-check` and inspect `dist/<board>/sd-shots_NNN.ppm`:

- 1 s: `ATM-FX DEMO / 4CH 16KHZ PWM`, panel `SD 1/2 … LOOP`, `CHORD.BIN`,
  `PLAYING`, four bars, `A:PAUSE L/R:SONG ST:SRC`.
- 3 s (after `RIGHT@1`): `SD 2/2 … ONCE`, `ONESHOT.BIN`, playing.
- 4 s: back to `SD 1/2 CHORD.BIN LOOP` — the finite file auto-advanced.
- 5 s on the loop: bars move, loop tag stays.

Toggle (`--press start@1 --press right@2`): 1 s SD/CHORD.BIN; 2 s
`FLASH 1/2 CHORDLOOP`; 3 s `FLASH 2/2 ONE SHOT` — flash playback and selection
both work after leaving SD. `--press start@1 --press start@4`: 4 s FLASH, 5 s
back to `SD 1/2 CHORD.BIN`.

Fallback with `SD_CHECK_SD='--sd build/sd-empty'` or `--sd build/no-sd`: the
first frame is `FLASH 1/2 CHORDLOOP`, no `ST:SRC` hint (only one source), and
the WAV is the normal flash song.

CARD ERROR with `make sd-bad` and `--sd build/sd-bad --press start@2`:
0–2 s FLASH (boot rejected `BAD.BIN` and fell back), 3 s the red
`CARD ERROR / SD READ FAILED / BAD.BIN / BACK TO FLASH` panel, 4 s FLASH
playing again. Audio-band RMS: 0.046 before, **0.004** during the panel,
0.046 after — the player is stopped, not frozen at a DC level.

## WAV (10 s SD run, `LP=2000`)

| Board | Whole capture peak | 3.62–3.66 | 3.66–3.70 (seam) | 3.70–3.74 |
| --- | --- | --- | --- | --- |
| Rev1 | 0.241 (RMS 0.047) | RMS 0.046 | **RMS 0.033** | RMS 0.050 |
| Rev0 | 0.241 (RMS 0.047) | RMS 0.043 | **RMS 0.034** | RMS 0.051 |

The dip at 3.68 s is the `ONESHOT` END and the auto-advance to `CHORD.BIN`;
`one_shot` is 2.68 s and was selected at 1 s, so the seam time also matches
wave 4's tempo measurement. The 5.12 s loop wrap shows no dropout (0.039 RMS
through 5.10–5.16 s on rev1).

## Issues / open questions

1. **Nothing has been heard on hardware.** All audio numbers are the
   emulator's pin captures; speaker quality, the 16 kHz carrier at "silence",
   and clicks at song changes remain device-only (waves 0–3).
2. **Card latency is not modelled.** A real 512 B read is ~1.5 ms typical and
   can be far worse cold; prefill/service may stutter a frame. UNVERIFIED on
   device.
3. **`sd::init()` boot delay** is invisible here; a slow card can spend ~1 s
   in `setup()` before the first frame.
4. **Fragmentation cap.** 16 extents is plenty for the 2.5 KB streams but a
   heavily fragmented file is rejected (CARD ERROR, flash fallback).
5. **16-file scan cap.** Listings beyond 16 are not selectable.
6. **The card is a boot-time snapshot.** Swapping cards requires a reset;
   there is no hot-swap/retry button.
7. **Headless has no `--no-sd`.** The Makefile uses an empty card folder; the
   SDL `CHGame_Emulator --no-sd` path is not exercised by the gates.
8. **The CARD ERROR panel is 90 frames**, so its lifetime depends on the
   achieved frame rate; the emulator runs ~50–55 fps, a real loop is capped
   at 60. It is a display detail, not a rule.
