# ch-atm-fx wave 4 — song pipeline and two original songs

Date: 2026-11-30. Wave 4 of the AtmFx port (`../../docs/atmfx-port.md` in the
CHGame workspace): JSON
scores → compact FX streams → a committed C table, plus two songs written for
this demo. The `../AtmFx` library was not touched (its gate still reads 10/10
tests, 1225 checks), and the upstream `../../arduboy/ATMlib2FX` clone was used
read-only, only through its `tools/atm-music` CLI.

## Pipeline

```
src/songs/<id>.json          atmlib-score v1 (hand-written)
      |  tools/atm-music validate --backend fx --json        (exit 2 = invalid)
      |  tools/atm-music build --backend fx --ring 64 [--streaming-loops] --out build/songs/<id>
      v
build/songs/<id>/stream.bin   compact 0xC0/0xC1 stream (+ report.json, review.json)
      |  tools/stream2h song_<id> build/songs/<id>/stream.bin
      v
src/songs.h                  /* generated */ arrays + struct Song SONGS[] + SONG_COUNT
```

`make songs` is the only target that needs the upstream clone; `make build`
reads the committed `src/songs.h`. `ATMLIB2FX` defaults to
`$(abspath ../../arduboy/ATMlib2FX)` and the target fails early with
`song pipeline needs ../arduboy/ATMlib2FX` (plus the path it looked in) when the
clone is missing — verified with `ATMLIB2FX=/nonexistent`.

### `tools/stream2h.c`

C11, single file, no dependencies (`cc -std=c11 -O2 -Wall -Wextra`).

```
usage: stream2h SYMBOL STREAM.BIN > HEADER.H
/* generated — do not edit */
#define <SYMBOL>_LEN <n>u
static const uint8_t <SYMBOL>[<n>] = {
    0xc1, 0xf4, 0x04, 0x00, 0x1b, 0x02, 0x0f, 0x07, 0x72, 0x32, 0x74, 0x54,
    ...
};
```

`static const` keeps every song internal to its translation unit (no linkage
clash with several songs) and, on the CH32X035, in `.rodata`/flash: no PROGMEM.
Input checks mirror `atmfx::playFlash()`: an argument count, a C-identifier
symbol, at least 2 bytes, and a first byte of `0xC0` or `0xC1`; each failure
prints a `stream2h:` line to stderr and exits 1. All five paths exercised:

```
stream2h: build/short.bin: 1 byte(s); an FX stream needs at least 2
stream2h: build/badmagic.bin: first byte 0x42 is not 0xC0 (finite) or 0xC1 (loop)
stream2h: '1bad' is not a C identifier
stream2h: cannot open build/nonexistent.bin
usage: stream2h SYMBOL STREAM.BIN > HEADER.H
```

### The `songs` target

- IDs are `$(sort $(basename $(notdir $(wildcard src/songs/*.json))))`, so the
  table order is the sorted file list, not the shell's glob order.
- Per id: `validate` (its JSON is kept in `build/songs/<id>/validate.json` and
  printed on failure), then `build`, then `stream2h`.
- `--streaming-loops` is added only when the score has `"loop": true` (a grep
  of that one field; the flag is not a per-song list in the Makefile). The
  target then *asserts* the exporter agreed: a loop song must report
  `"loop_exported": true`, a finite one `"loop_exported": false`, so a silent
  fallback to a 0xC0 stream fails the build instead of shipping.
- The table is assembled in `build/songs/songs.h.new` and moved over
  `src/songs.h` only when it differs (`cmp -s`), so a no-op run prints
  `songs: src/songs.h unchanged` and no mtime churn.

Generated table:

```c
struct Song {
    const char *name;
    const uint8_t *data;
    uint32_t len;
};

static const Song SONGS[] = {
    {"CHORDLOOP", song_chordloop, song_chordloop_LEN},
    {"ONE SHOT", song_one_shot, song_one_shot_LEN},
};

#define SONG_COUNT 2u
```

The display name is the id uppercased with `_` → space, so the score needs no
extra field (the schema forbids unknown top-level keys).

## Determinism

Three proofs, all on the final sources:

1. Two consecutive `make songs` runs: `diff build/songs1.h src/songs.h` empty,
   `songs: src/songs.h unchanged` on the second run. `src/songs.h` sha256
   `b362b095c6a76b77e2b8ba11557a1f3b031620d4c59b3e819f2637832bc41a20`.
2. `make clean && make songs` regenerates the identical header from scratch
   (upstream `atm-music` reports `deterministic_bytes: true` and only the
   relative `src/songs/…json` path is recorded in `report.json`; the generator
   embeds no timestamp, host or absolute path).
3. The rebuilt firmware is byte-identical to the measured firmware:
   rev1 `e411ff1baee31ae29c0079026dd765a0c5e0025979e366257b806057577b223d`,
   rev0 `938d291a40eb105980c4f42ee2d8a074c8b09ac14c2b228d6bbff1e31deb585b`
   before and after `make clean`, so the WAV and emulator numbers below belong
   to the committed artifacts.

## The songs

Both are original (no upstream melody), written for pulse0/1/2 + noise.
Clock: `tick_rate 50` (20 ms per tick, the engine's tempo unit) in both.

### `src/songs/chordloop.json` — 0xC1 loop, 2547 bytes

| | |
| --- | --- |
| stream | 2547 B, magic 0xC1, 256 ticks, 114 passes |
| loop | region 1278 B at offset 1268 (streaming), cycle 256 ticks = 5.12 s, restart mask 15 |
| ring | max record 32 B, required window 32 B (ring 64: fits with room) |
| clock | `ticks_per_beat 4`, `beats_per_bar 4` → 16-tick bars, 16 bars |
| effects | `arpeggio [0,7] period 2` on pulse0, ticks 224–256 |
| commands | `set_volume 24` on pulse1 at ticks 224 and 240 (the pad ducks under the turnaround) |
| notes | 33 lead / 16 pad / 31 bass / 33 percussion |

A minor i–VI–III–VII, sixteen bars, two eight-bar phrases:

```
bars 1-8:   Am Am | F F | C C | G G          (melody: E5 A5 | G5 E5-G5 | F5 A5 | C6 A5 |
                                              G5 E5 | D5 E5 | B4 D5 | G5 D5)
bars 9-16:  Am | F | C | G | Am | F | G | Am  (E5 A5 | A5 F5 | E5 C5 | D5 B4 |
                                              C5 E5 | F5 A5-C6 | B4 D5 | A4 held)
```

- pulse0 `lead` (vol 84, duty 96): the melody above, mostly 8-tick notes
  (160 ms) with 4-tick pickups in bars 2 and 14; the last note is held to the
  pattern end.
- pulse1 `pad` (vol 46, duty 64): one sustained fifth per bar (E4 / C5 / G4 /
  D5 following the chord), 14 ticks so every bar re-articulates.
- pulse2 `bass` (vol 80, duty 192): root on the beat and the off-beat
  (A2 A2 | F2 F2 | C3 C3 | G2 G2), 7-tick gates, held to 14 on the final bar.
- noise `perc` (vol 34 / 58): eighth-note hats, D3 "snare" hits on the last
  beat of bars 7, 8 and 16.

The arpeggio over bars 15–16 turns the turnaround into a trill and keeps
running through the seam, so the loop point is audible as a musical event, not
a gap.

### `src/songs/one_shot.json` — 0xC0 finite fanfare, 524 bytes

| | |
| --- | --- |
| stream | 524 B, magic 0xC0, 128 ticks, 44 passes |
| length | 128 ticks = 2.56 s at 50 Hz (2.68 s with the closing tempo drop) |
| ring | max record 29 B, required window 29 B |
| clock | `ticks_per_beat 8`, `beats_per_bar 4` → 32-tick bars, 4 bars |
| effects | `lfo vibrato depth 8 period 6` on pulse0, ticks 108–128 |
| commands | `set_tempo 42` on pulse0 at tick 96 (a written-out ritardando) |
| notes | 23 lead / 5 harmony / 6 bass / 13 percussion |

C-major fanfare, 4 bars:

```
bar 1  G4 C5 E5 G5 | E5 G5 C6      (rising triplet figure, C6 on the down-beat)
bar 2  C6 | B5 A5 | G5 | E5 C5
bar 3  F5 A5 C6 | A5 F5 | G5       (F major, G5 leading back)
bar 4  C5 E5 G5 | C6 held           (tempo 42 from the bar, vibrato on C6)
```

- pulse0 `lead` (vol 90, duty 128), pulse1 `harmony` (vol 54, duty 64):
  thirds/fifths E4 → G4 → A4 → E4–G4, pulse2 `bass` (vol 86, duty 192):
  C2 held, then C2/G2, F2/C3, C3 held.
- noise: hats with D3 accents, and a 30-tick C3 "crash" under the final chord.

`set_tempo 42` is measurable: the last 32 ticks take 32/42 s = 762 ms instead
of 640 ms, and the WAV seam below lands at 3.68 s, not 3.56 s.

## Demo wiring

`src/game.hpp` gained song selection and auto-advance and stayed pure (no
Arduino, no AtmFx headers):

```cpp
enum class Phase  { Boot, Playing, Paused };
enum class Action { None, Pause, Resume, Play };   // Play = playFlash(SONGS[st.song])
struct State { Phase phase; uint8_t song; };

Action pressA(State&);                             // pause/resume
Action nextSong(State&, uint8_t count);            // wraps, always plays
Action prevSong(State&, uint8_t count);
Action advanceIfEnded(State&, bool playerActive, uint8_t count);
bool   isLoop(const uint8_t *stream);              // data[0] == 0xC1
```

The loop/finite flag needs no table field: the stream magic *is* the answer, so
`SONGS[]` keeps exactly the shape the wave plan asked for. `advanceIfEnded`
only advances from `Playing` when the player reports inactive, which is what a
`0xC0` END does; a `0xC1` stream never goes inactive (it keeps looping) and a
paused one is still active, so neither advances.

`ch-atm-fx.ino` (1.2) is the device boundary: boot plays `SONGS[0]`, `A`
toggles pause, `RIGHT`/`LEFT` select next/previous and play immediately (also
from pause), and every frame asks `advanceIfEnded`. `render.hpp` shows
`SONG 1/2`, the name, a `LOOP`/`ONCE` tag, `PLAYING`/`PAUSED (A)`, the four
bars and `A:PAUSE L/R:SONG` (or `A:PLAY …` when paused); numbers use
`chgame/Fmt.h`, never `snprintf` (3.5 KB).

`src/song_basic.h` (the upstream `fx/basic` fixture) is deleted; its
byte-for-byte identity test is replaced by tests on the committed table.

## Tests

```
AtmFx:      make test -> 10/10 tests passed, 1225 checks, 0 failures (untouched)
ch-atm-fx:  make test -> PASS: 329 checks, 0 failures
```

New/changed cases in `tst/main.cpp` (permanent, native C++, co-located):

- `testBoot`: boot is not interruptible, no auto-advance, song 0.
- `testSelect`: next/prev wrap in both directions, three songs and one song,
  `count 0` is a no-op that does not change the phase or index, and selecting
  while paused returns `Play` with the phase back to `Playing`.
- `testAutoAdvance`: playing+active → `None`; playing+ended → next song (wraps)
  and stays playing; paused+inactive → `None`; zero songs → `None`.
- `testSongs`: `SONG_COUNT` matches the array, names are the sorted ids,
  `SONGS[i].len` equals the emitted `<symbol>_LEN` and `sizeof` the array,
  every stream is ≥ 2 B, has a `0xC0`/`0xC1` magic, ends in `0x00`, and passes
  `walkStream()` — a record walk that enforces the decoder's framing
  (`<len>` includes itself, END last) and **every record ≤ 64 B** (the
  `ATM_FX_COMPACT_RING` bound, whose violation is runtime error 2). A loop
  stream's u24 `loop_start_rel` must land inside the file. Negative controls:
  ring 8 rejects every record, `nullptr`, 1 byte and a bad magic all fail.
- The template spark suite is unchanged.

## Gates

| Gate | rev1 | rev0 |
| --- | --- | --- |
| `make test` (demo) | 329 checks, 0 failures | (host, board-independent) |
| `make songs` twice | identical (`src/songs.h` unchanged) | — |
| `make build` | 17028 B / 50944 | 16992 B / 50944 |
| `make size` | ram 11752 / 18416 | ram 11752 / 18416 |
| binary extent | 17288 B (two save pages) | 17252 B |
| map `grep -c Audio.cpp` | 0 | 0 |
| map `atm_fx_compact` lines | 7 | 7 |
| `make emu` | 45.0 fps, 135 frames, audio peak 0.499 | 45.0 fps, 135 frames, 0.498 |
| `make emu-baseline` | `1655307200947deda3b56f3351dcfac1f449c3ec9cc5b352ab377e5729980685` | `e3efaaa7c634c1e8bf3a5a7ad25991ebdc2699df34511777116fe5c52a6961c3` |
| `make emu-check` | PASS | PASS |

Flash went 13760 → 17028 B (+3268 B: 2547 + 524 B of song data plus the table,
selection and the new layout). Both boards still have >33 KB flash and 6.6 KB
RAM free.

The two baselines now differ from each other (wave 3's constant screen hashed
the same on both boards). The captured frame lands on a song tick, so the four
bar heights depend on the instant the 3 s capture stops; each board is still
deterministic run to run, which is what `emu-check` pins.

Screens inspected (`make emu`, `--press`, `--shots`):

- boot: `SONG 1/2`, `CHORDLOOP`, `LOOP`, `PLAYING`, moving bars;
- `a@1.5`: `PAUSED (A)` in red, all four bars empty, name dimmed, `A:PLAY L/R:SONG`;
- `a@1.5` then `a@2.5`: playing again with bars and the gold name;
- `right@1`: `SONG 2/2`, `ONE SHOT`, `ONCE`, playing;
- 1 s later still `ONE SHOT`; after it ends the same frame shows `SONG 1/2`,
  `CHORDLOOP` again (auto-advance), on both boards.

## WAV measurements

8 s captures, `--wav`, `make wavpeak … LP=2000` (the bare pin is the 16 kHz
carrier; the guest starts ~0.73 s into the capture). `chordloop` is 5.12 s, so
the 5.0–7.5 s windows cover its second pass.

| Board | Window | Peak | RMS |
| --- | --- | --- | --- |
| Rev1 | 0.90–1.40 s | 0.130 | 0.045 |
| Rev1 | 2.00–2.50 s | 0.126 | 0.044 |
| Rev1 | 3.50–4.00 s | 0.121 | 0.047 |
| Rev1 | 5.00–5.50 s (loop) | 0.130 | 0.046 |
| Rev1 | 6.50–7.50 s | 0.128 | 0.047 |
| Rev0 | 0.90–1.40 s | 0.123 | 0.045 |
| Rev0 | 2.00–2.50 s | 0.128 | 0.044 |
| Rev0 | 3.50–4.00 s | 0.118 | 0.047 |
| Rev0 | 5.00–5.50 s (loop) | 0.126 | 0.046 |
| Rev0 | 6.50–7.50 s | 0.122 | 0.047 |

Bare pin, 0.90–1.40 s: Rev1 peak 0.274 / RMS 0.214, Rev0 0.273 / 0.168 — the
carrier, unchanged in character from wave 3.

The loop is constant music: peak 0.118–0.130 and RMS 0.044–0.047 across both
passes and the 5.12 s seam, with no dropout at the wrap (a failed loop would
leave the second pass silent).

### Auto-advance (10 s, `--press right@1`)

`--shots` plus a 10 ms band-limited envelope scan around the seam, both boards:

- 3 s frame: `SONG 2/2 ONE SHOT`; 4 s frame: `SONG 1/2 CHORDLOOP`.
- Rev1 envelope: 0.046–0.053 RMS up to 3.63 s, **0.022 at 3.68 s** (the END
  seam), then 0.048–0.057 from 3.70 s (the loop song). Rev0: same dip at
  3.68 s (0.027).
- 1.00 s press + 2.682 s of `one_shot` (1.92 s at tempo 50 + 0.762 s at tempo
  42) = 3.68 s, so the seam time also confirms the `set_tempo` command: at a
  constant 50 Hz the fanfare would have ended at 3.56 s.

The 0.64 s `fx/basic` restart cadence of wave 3 is gone; the finite song now
hands over to the next song once and the loop song plays on.

## Issues and open questions

1. **A loop costs two copies of the arrangement.** The upstream `0xC1` export
   writes the arrangement once as the restart intro (1264 B) and once as the
   loop region (1278 B), so `chordloop` (256 ticks, 114 passes) is 2547 B. That
   is fine for two songs (~3 KB of 33 KB free) but it is the number to watch:
   ~10 loop songs of this density would not fit. Shorter, sparser loops or the
   wave 6 SD backend are the answers.
2. **The loop region (1278 B) is 20× the ring.** `chordloop` only plays because
   `atmfx_config.h` sets `ATM_FX_COMPACT_LOOP`/`LOOP_STREAMING` 1 and the
   stream was exported with `--streaming-loops`. A build with streaming loops
   off would reject the 0xC1 region at `playFlash` and the demo would look
   silent-but-active; the `make songs` loop assertion is what keeps the two
   sides in step, not the compiler.
3. **`tick_rate 50` with `ticks_per_beat 4` is a 750 BPM notation.** The brief
   fixed that clock, so a "bar" is 16 ticks = 320 ms and the 16-bar loop is
   5.12 s. The music is written to the wall clock (8-tick notes = 160 ms), not
   to the reported BPM, which is why it sounds like a mid-tempo chiptune. The
   `one_shot` score uses `ticks_per_beat 8` for a 640 ms bar; nothing in the
   engine depends on the beat fields, only on `tick_rate`.
4. **Board baselines are no longer equal.** See the gates section; they are
   deterministic per board but react to which song tick the 3 s capture lands
   on, so a future emulator timing change will need a re-baseline even though
   the picture is "the same".
5. **`make songs` needs Python 3 and the upstream clone**; `make build` and
   `make test` do not. That is deliberate (the tool is upstream, unmodified,
   and only ever run from the demo's Makefile), but a CI without the sibling
   clone can only build, not regenerate.
6. **Nothing has been heard on hardware.** These are emulator pin captures; the
   Rev0 piezo vs Rev1 magnetic buzzer, the 16 kHz carrier at "silence", and
   clicks at the loop seam and at song changes are still device-only questions
   (unchanged from waves 0–3).
7. **No cue/SD/song-position display yet.** `atmfx::cue()` is unused by the
   demo and there is no `SET_CUE` in either song; a jukebox that reacts to the
   music (flashes, screen wipes) is wave 5's business.
