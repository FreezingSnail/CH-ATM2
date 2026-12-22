# CH-ATM

CH-ATM plays four-channel chiptunes on the CHGame buzzer from built-in
songs or a microSD card. The [sketch](ch-atm/ch-atm.ino) handles song
selection and display. The [CHAtm library](CHAtm/README.md) reads the
music, decodes it and mixes audio at 16 kHz.

## What it does

- On boot, mounts a FAT16/FAT32 card and scans `/CHATM/` for up to 16 `*.BIN`
  files (8.3 names). If at least one plays, the demo starts in SD mode;
  otherwise it plays the flash table.
- Flash songs: `CHORDLOOP` (2,547 B, looping) and `ONESHOT` (524 B, finite).
  A finite song that ends advances to the next song in its source; loop songs
  never end.
- The screen shows source (`SD`/`FLASH`), song number and name, `LOOP`/`ONCE`,
  `PLAYING`/`PAUSED`, and four live channel bars.
- A card read failure stops playback, shows `CARD ERROR` for about 1.5 s, and
  returns to the previous source (flash at boot).
- CHAtm owns the buzzer exclusively: this sketch makes no `audio::` calls, and
  `Audio.cpp` is absent from the link map.

| Button | Action |
| --- | --- |
| `A` | Pause / resume (stream position is preserved) |
| `LEFT` / `RIGHT` | Previous / next song in the active source, playing at once |
| `START` | Switch between SD and flash when both sources are available |

Hardware output: Rev1 uses TIM2 CH2 on PA1; Rev0 uses TIM1 CH2 on PB10. Both
use a 48 kHz PWM timer (`PSC 0`, `ARR 999`, silence duty 500) with a 16 kHz sample rate. This sketch requires the default `PERIPH=game`
menu because `PERIPH=full` defines the same timer vectors as CHAtm.

## Requirements

- The CHGame board package (`CHGame:ch32v` 0.4.1) and the area emulator, set
  up per the CHGame area's `docs/dev-flow.md`.
- The bundled `CHAtm/` library in this repository, linked by the Makefile.
- `make songs` also needs the read-only upstream ATMlib2FX clone at
  `../../arduboy/ATMlib2FX` (override with `ATMLIB2FX=<path>`). `make build`
  does not: the generated `ch-atm/src/songs.h` is committed.

## Commands

```sh
make test          # native C++ checks in tst/
make build         # Rev1 firmware -> dist/rev1/
make build BOARD=rev0
make size          # flash/RAM against 50944 B / 18416 B
make emu           # headless capture -> dist/<board>/emu.ppm
make emu-check     # determinism gate against tst/frame-<board>.sha256
make emu-baseline  # accept the current emulator frame after visual review
make gif           # headless capture -> dist/<board>/gameplay.gif
make run           # SDL emulator window
make upload        # flash over USB through the bootloader
make clean
make help
```

Full gate before a commit: `make test`, `make emu-check`, `make size`, and
`make build BOARD=rev0` (the project supports both boards).

### Songs and SD images

```sh
make songs         # regenerate ch-atm/src/songs.h from ch-atm/src/songs/*.json
make sd            # songs + build/sd/CHATM/*.BIN (uppercase 8.3 names)
make sd-empty      # empty CHATM card folder for fallback checks
make sd-bad        # one invalid CHATM file for the CARD ERROR panel
make sd-check      # 10 s headless SD run + audio-band WAV peak
```

`make songs` validates and exports each score with `atm-music`, then wraps the
stream with `tools/stream2h.c` into the committed `ch-atm/src/songs.h`. Streams use
`--ring 64` to match `ATM_COMPACT_RING` in
`CHAtm/src/chatm/chatm_config.h`; looping songs also use
`--streaming-loops`. `make sd` copies the results into `build/sd/CHATM/` as
8.3 names (`chordloop` → `CHORD.BIN`, `one_shot` → `ONESHOT.BIN`; other scores
use the first eight uppercase alphanumerics plus `.BIN`). `make sd-check`
mounts that folder and records a 10 s run, pressing `RIGHT` at 1 s to walk
`CHORDLOOP → ONESHOT → CHORDLOOP`, then prints the audio-band peak.

### A real SD card

1. Format the card **FAT32** (FAT16 also works). exFAT/NTFS is rejected and the
   demo stays in flash mode.
2. Create `CHATM` in the card root.
3. Copy `build/sd/CHATM/*.BIN` into it, keeping the uppercase 8.3 names. The
   boot scan lists at most 16 files, in directory order.
4. Insert the card and reset. The demo mounts it during `setup()` (about a
   second on a slow card), scans the folder once, and starts on the first
   file. Press `START` to return to flash; press it again to go back.

The card is read-only to this demo. Card calls run between `gfx_wait()` and
the next flush because SPI1 is shared with the LCD; a persistent 512 B block
cache keeps a 2.5 KB stream to roughly five block reads over its whole run.

### Headless emulator and audio

```sh
make emu EMU_SECONDS=6 EMU_PRESS='--press a@1.8:0.1'   # pause
make emu EMU_SECONDS=6 EMU_PRESS='--press right@1'    # next song
make sd-check SD_CHECK_PRESS='--press start@2:0.2'    # SD -> flash
```

The default headless mount is `build/no-sd`, an empty card folder, because
`chg_headless` has no `--no-sd` flag (the SDL front end does); override with
`EMU_SD=`. To capture the buzzer signal:

```sh
../emulator/build/chg_headless dist/rev1/ch-atm.ino.bin 8 build/audio.ppm \
  --board rev1 --wav build/audio.wav --sd build/sd
make wavpeak WAV=build/audio.wav FROM=0.75 TO=1.2 LP=2000
```

Without `LP`, the 16 kHz PWM carrier dominates the peak; `LP=2000` keeps the
audio-band envelope, where a centered duty (pause/stop) is near zero.

## Layout

```
ch-atm/ch-atm.ino          sketch: facade calls, song selection, frame loop
ch-atm/src/game.hpp           pure rules: state machine, sources, level mapping
ch-atm/src/render.hpp         device drawing
ch-atm/src/songs.h            GENERATED song table + stream arrays (committed)
ch-atm/src/songs/*.json       song scores (atmlib-score v1)
tools/stream2h.c       stream.bin -> C header (host C11, no dependencies)
tst/main.cpp           native C++ checks
tst/template_game.hpp  area template spark rules, host regression only
tst/wav_peak.cpp       WAV peak/RMS checker for headless captures
docs/                  historical development notes using earlier project names
Makefile               `--library CHAtm`; `make songs` regenerates songs.h
CHAtm/                 bundled CHAtm library source, examples, docs and tests
build/                 build tree and song/SD by-products (ignored)
dist/<board>/          .bin .hex .elf .map .chg, emu.ppm, gameplay.gif (ignored)
```

## Development notes

- [Wave 0/2 spike](docs/wave0-2-spike.md): raw-register PWM setup, both boards,
  and the WAV measurement method.
- [Wave 4 songs](docs/wave4-songs.md): JSON score pipeline and the two original
  songs.
- [Wave 6 SD jukebox](docs/wave6-sd.md): SD backend integration, card scan,
  jukebox rules and gates.
- Library-side notes: [`CHAtm/README.md`](CHAtm/README.md).

Save magic `ATMF` is reserved for this project; the demo stores no save data.

## Credits and license

The music engine and stream format come from
[ATMlib2FX](https://github.com/FreezingSnail/ATMlib2FX), which builds on
[ATMlib](https://github.com/T-arg/ATMlib) and
[Squawk](https://github.com/stg/Squawk), with contributions from Davey Taylor
(STG), Delio Brignoli, Jay Garcia, and Joeri Gantois (JO3RI). Original
ATM/ATMlib work is by TEAM a.r.g., Davey Taylor (STG), Joeri Gantois (JO3RI),
Delio Brignoli, and all other original ATMlib committers. The CHGame port lives
in the bundled CHAtm library (`CHAtm/`), under the same
BSD-3-Clause terms.

The CHGame platform and board libraries are by
[bateske/CHGame](https://github.com/bateske/CHGame); the emulator used for
headless verification is
[joyrider3774/chgame_emulator](https://github.com/joyrider3774/chgame_emulator).

Related repositories:

- [FreezingSnail/ATMlib2FX](https://github.com/FreezingSnail/ATMlib2FX) — upstream
  ATMlib2FX source, history, authoring tools and license.
- [T-arg/ATMlib](https://github.com/T-arg/ATMlib) — original ATMlib tracker
  music library and song bytecode.
- [stg/Squawk](https://github.com/stg/Squawk) — Davey Taylor's minimal 8-bit
  soft synth, the basis for ATMlib's synth engine.
- [bateske/CHGame](https://github.com/bateske/CHGame) — CHGame hardware board
  package, libraries, bootloaders and tools.
- [joyrider3774/chgame_emulator](https://github.com/joyrider3774/chgame_emulator)
  — SDL and headless CHGame emulator used by the verification targets.

This demo, its song pipeline and its two original songs were written for the
CHGame project. See [LICENSE](LICENSE) (BSD-3-Clause, copyright TEAM a.r.g.,
Davey Taylor and Joeri Gantois) and [NOTICE](NOTICE) for full acknowledgements
and scope.

## Native tracker authoring

This repository owns the C++17 optimizer in [tools/tracker](tools/tracker).
Call `chatm::tracker::finalizeNative` or `finalizeNativeBatch` from the host
compiler before writing a native full score. Pass the original bytes and a
playback verifier using [verifyMixerPair](tools/tracker/NativeVerifier.h).
The finalizer folds calls, merges duplicate patterns and extracts repeated
phrases automatically. Publish the returned bytes only on success.

Run `make tracker-test` for the native suite, also included in `make test`.
It uses the player and host oscillator stub from `CHATM_ROOT` (default
`CHAtm/`). No optimizer code is linked into the demo. The compact-stream
`make songs` workflow is unchanged.

With Coreward's music adapter available, run `make tracker-coreward-test`.
Override `COREWARD_ROOT` to point to its CHCrystalJam directory if needed.
This selects this checkout's optimizer, stages output under
`build/coreward/music`, checks regeneration and compares all twelve tracks
against the original scores with Coreward's vendored player. Device timing
still needs separate measurement.
