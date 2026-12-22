# AtmFx wave 3 — output

Date: 2026-11-29. Wave 3 of [the AtmFx port](../../docs/atmfx-port.md): the CH32
device oscillator (`src/ch_osc.cpp`), the `AtmFx.h` C++ facade, the `compat.h`
device-atomic decision, and the demo sketch (repository root (`..`)) rewired from the
raw-register spike to the library. No git operations.

## Files

```
AtmFx/
  library.properties             includes=AtmFx.h,atmfx/backend_flash.h
  src/AtmFx.h                    NEW  namespace atmfx: begin/playFlash/service/
                                      stop/pause/resume/isActive/isPaused/cue/
                                      channelVolume
  src/ch_osc.cpp                 NEW  CH32 PWM + 16 kHz ISR, both boards
  src/atmfx/compat.h             CHANGED  device atomics without Arduino.h
  src/atmfx/mixer.h              CHANGED  + atmfx_pwm_duty() (10-bit -> period)
  tst/stub_osc.c                 CHANGED  osc_set_tick_rate(0, ...) clamps to 1
  tst/main.cpp                   CHANGED  f_mixer + g_tempo cover the two above
ch-atm-fx/
  Makefile                       CHANGED  --library $(AREA)/AtmFx
  ch-atm-fx.ino                  REWRITTEN  facade only; spike mixer/ISR deleted
  src/game.hpp                   REWRITTEN  pure player state machine + levels
  src/render.hpp                 REWRITTEN  title/state/4 bar visualiser
  src/song_basic.h               NEW  fx/basic stream (269 B) as flash data
  tst/main.cpp                   CHANGED  rules tests; spike tests deleted
  tst/wav_peak.cpp               CHANGED  optional TONE=<Hz> Goertzel probe
  tst/frame-rev{0,1}.sha256      NEW BASELINE (screen changed on purpose)
```

## Device oscillator (`src/ch_osc.cpp`)

Same register tables as the wave 0/2 spike, now in the library:

| | Rev1 | Rev0 |
| --- | --- | --- |
| Timer / channel | TIM2 CH2 | TIM1 CH2 (partial remap 1) |
| Pin | PA1 (AF PP) | PB10 (AF PP, via `CFGHR_tmpB`) |
| Update vector | `TIM2_UP_IRQHandler` | `TIM1_UP_IRQHandler` |
| Clock/enables | `APB2 AFIO|GPIOA`, `APB1 TIM2` | `APB2 AFIO|GPIOB|TIM1` |

Both: `PSC=0`, `ARR=2999` (3000 counts = 16 kHz), `CH2CVR=1500` at rest,
`CHCTLR1` forced-low (`0x4800`) until the pin is in alternate function, then
PWM1 (`0x6800`), `BDTR=0x8000` (MOE), `CCER=0x10` (CC2E alone), `SWEVGR=1`,
`INTFR=0`, `CTLR1=0x81` (ARPE+CEN), NVIC priority 0. The sample ISR clears
`INTFR`, mixes one sample, writes `CH2CVR`, then runs the 2 kHz tick slots.
No TIM3: the output timer's own update interrupt is the sample clock.

**Run/idle policy (decision).** `osc_setup()` starts the timer and its update
interrupt, and they stay on for the sketch's life. `stop()`/`pause()` are
silent because the mixer runs with `vol = 0` (duty 1500), not because the
carrier freezes: freezing it at the last played duty would hold an arbitrary
DC level on the buzzer (and on Rev1 a high level through the MOSFET). The only
thing that comes and goes is the music tick callback, exactly as the portable
core expects. Cost of always-on: the 16 kHz ISR is 0x168 B of code (Rev1),
0x16a B (Rev0), a few hundred cycles per 3000-cycle sample budget.

**Tick bookkeeping** is the stub's, not its loop structure:

- `g_prescaler` starts at `OSC_ISR_PRESCALER_DIV` (8) after reset, so the first
  boundary is 8 samples out — the same steady-state phase the host stub models.
- A slot with counter 0 fires on the boundary; otherwise the counter decrements.
- `osc_set_tick_callback(cb != NULL)` sets that slot's counter to 0 ("ASAP",
  first boundary).
- The preset is reloaded **after** the callback returns, so an in-stream
  `SET_TEMPO` applies to the interval that just started (wave 1 test `g`).
- `osc_set_tick_rate` clamps 0 → 1 first (both here and in `tst/stub_osc.c`),
  then uses upstream's `div = 2000/rate - 1` with its uint8_t truncation.

`osc_params_array[]` / `osc_pha_acc_array[]` are defined here on the device
(the stub owns them on the host); every other `osc_iface.h` symbol is defined
with C linkage, so `atm_synth.c` (C) links against this C++ file.

The RX channels/tick slots are `volatile`: the foreground writes them, the ISR
reads them, and the build is LTO (`-flto -flto-partition=one`).

## Duty mapping (open question 1 → closed)

`mixer.h` returns the AVR 10-bit compare value (silence 512). The device maps
it linearly onto the 3000-count period:

```
duty = mix * 3000 / 1024        (atmfx_pwm_duty(), clamped to 2999)
```

| mix | duty |
| --- | --- |
| 0 | 0 |
| 1 | 2 |
| 512 (silence) | **1500** exactly |
| 1020 (= 4×127, loudest in-spec chord) | 2988 |
| 1023 (out of spec) | 2997 |
| 1024+ | clamped to 2999 |

The task text guessed 1023 → 2998; the integer arithmetic gives 2997 (the last
two counts of the period are unreachable, which is harmless). No offset term
and no `*5/2`: that formula in `docs/atmfx-port.md` assumed the *signed* sum.
The doc is fixed and `f_mixer` pins the table plus monotonicity over all 1024
inputs.

## `compat.h`: what the device build actually needed

The wave 1 note ("`<Arduino.h>` in the C path may break C compilation") is
**not** what 0.4.1 does: `cores/arduino/Arduino.h` guards its C++ content and
`-include Arduino.h` in a `-std=gnu99` compile of `atm_synth.c` with the CH32
toolchain succeeds (verified with `riscv-none-embed-gcc … -fsyntax-only`,
exit 0). So the old macro would have compiled.

It was replaced anyway, for two real reasons:

1. **C-safety without a dependency.** The ported core is C; the device atomic
   must not require a C++-oriented core header, whatever a future core version
   does with it. `compat.h` now uses only `<stdint.h>` + GNU inline asm.
2. **Save/restore, not fixed values.** `__disable_irq()`/`__enable_irq()` write
   constant words (`0x6000`/`0x6088`) to CSR `0x800`; they cannot restore a
   state that was already disabled, and `atm_fx_compact_stop()` runs from the
   2 kHz tick ISR as well as from foreground code. The new helpers do what the
   core's own `chgame/Save.cpp` does:

   ```c
   csrr %0, 0x800                  // save
   csrw 0x800, saved & ~0x88       // mask (mstatus.MIE|MPIE in the core/emulator view)
   csrw 0x800, saved               // restore
   ```

   `0x88` is `Save.cpp`'s mask for its flash critical section; the emulator
   maps CSR `0x800` onto `mstatus.MIE|MPIE`, so a nested call inside the ISR
   (MIE clear, MPIE set) reads back and restores "still disabled".

Proof in the device binary (Rev1, `tst/../dist` ELF):

```
000035fc <atm_fx_compact_stop>:
  35fc: csrr a4,0x800
  3600: andi a5,a4,-137          ; saved & ~0x88
  3604: csrw 0x800,a5
  ...
  361c: csrw 0x800,a4            ; restore
```

and the emulator run exercises all three paths: foreground stop/play (auto
restart every 0.64 s), pause/resume (A), and `stop()` from the tick ISR at the
stream's END record — no trap, audio continues.

## `osc_setup()` ownership (open question 3 → closed)

`atmfx::begin()` calls `atm_synth_setup()` exactly once (a function-local
`static bool`). That call resets the engine, calls `osc_setup()` — which on the
device configures the timer/PWM and starts the 16 kHz interrupt, then resets
the oscillator state — and wires `channels[n].dst_osc_params`. `ch_osc.cpp`
never calls `atm_synth_setup()` and nothing calls `osc_setup()` again, so the
timer is configured once. A game must not call `audio::begin/sfx` in a sketch
that links AtmFx (verified: `Audio.cpp` count 0 in both maps).

## Facade (`src/AtmFx.h`)

`namespace atmfx`: `begin()`, `playFlash(const uint8_t *, uint32_t) -> bool`,
`service()`, `stop()`, `pause()`, `resume()`, `isActive()`, `isPaused()`,
`cue()` (read-and-clear), plus `channelVolume(ch)` for a visualiser. All thin
wrappers over `backend_flash` / `atm_synth`; the header documents when each is
legal (`playFlash` outside the display DMA window; `service()` between
`gfx_wait()` and the next flush, interrupts on; `begin()` once, after
`chgame.boot()`/`gfx_begin()`). `playFlash` returns false when the stream is
rejected (NULL / < 2 B / not 0xC0-0xC1).

## Demo (`ch-atm-fx`)

The spike's inline mixer, register code and ISR are gone; the sketch is now
the device boundary only:

- boot: `atmfx::begin()`, `atmfx::playFlash(fx_basic_stream, FX_BASIC_BYTES)`
  (269 B, 0.64 s, tempo 50, the upstream `fx/basic` fixture copied into
  `src/song_basic.h`).
- loop: A toggles pause/resume (via `game::pressA`), a finished stream
  restarts while the phase is Playing (`game::wantsRestart(st, isActive())`),
  `atmfx::service()` after `gfx_wait()`, then 4 bars from the live
  `osc_params_array[].vol` values.
- `src/game.hpp` stays pure: `Phase{Boot,Playing,Paused}`,
  `Action{None,Pause,Resume}`, `Levels`/`levelsFrom()`/`barPixels()`; `render.hpp`
  draws title, `BASIC 0.64S`, PLAYING/PAUSED panel, CHANNELS bars, A hint.
- Makefile: `--library "$(AREA)/AtmFx"`. Note for wave 4+: the brief said
  `--libraries`; arduino-cli treats that value as a *collection* of libraries
  and then picked `AtmFx/src` as the library (`name=src`) and linked nothing.
  `--library` takes the library root directly and works.

## Tests

```
AtmFx:   make test  -> 10/10 tests passed, 1225 checks, 0 failures
         make syntax-> 1 upstream -Wswitch warning (cmd_parse.c:149), unchanged
ch-atm-fx: make test -> PASS: 262 checks, 0 failures
```

What changed in the tests (all permanent, co-located, no scripting language):

- `AtmFx/tst/main.cpp` `f_mixer`: the duty table above, the two clamps, and
  monotonicity over every 10-bit input (1008 extra checks).
- `AtmFx/tst/main.cpp` `g_tempo`: `osc_set_tick_rate(0, 0)` behaves as rate 1
  (preset 207, one fire per 208 boundaries) — the same guard as `ch_osc.cpp`.
- `ch-atm-fx/tst/main.cpp`: spike mixer/progression tests deleted; new tests
  for boot/pause/resume/A-toggle, auto-restart (playing only), level clamping,
  bar rounding, and a FNV-1a identity check that `song_basic.h` is the
  committed fixture byte for byte. Template spark suite kept.

## Device build and size

`arduino-cli` 1.2.0, `CHGame:ch32v` 0.4.1, menus
`opt=oslto,rtlib=nano,periph=game,usb=serial`.

```
rev1: size: flash=13760/50944 (37184 free)  ram=11752/18416 (6664 free)
      size: binary extent=14020 bytes; saving: two pages
rev0: size: flash=13720/50944 (37224 free)  ram=11752/18416 (6664 free)
      size: binary extent=13980 bytes; saving: two pages
```

Against the spike (flash 10036 / 9896, ram 11500 / 11508) the engine costs
~3.7 KB flash and ~250 B RAM (ring 64, descriptor, 4 channel states, osc state,
tick slots). Both boards leave >37 KB flash and >6.6 KB RAM.

The device build compiles the ported C core with `riscv-none-embed-gcc
-std=gnu99`: `atm_synth.c` (with `cmd_parse.c` and `atm_fx_compact.c` inside),
`ch_osc.cpp`, `backend_flash.cpp`. Warnings with `--warnings all`: only the
known upstream `-Wswitch` in `cmd_parse.c:149` (left verbatim by design).
Nothing from `compat.h` or `ch_osc.cpp` warns.

Map check (both boards): `grep -c Audio.cpp` → **0**; `atm_fx_compact_*`
symbols present (7 lines: fetch/stop/fill/walk/tick_handler/rodata/bss);
`atm_synth.c`'s `atm_synth_setup` inlined away by LTO; the real vector is
`TIM2_UP_IRQHandler` on Rev1 (0x168 B) and `TIM1_UP_IRQHandler` on Rev0
(0x16a B), the other timer's vector is the core's default stub.

## Headless emulator

```
rev1: game 45.0 fps, guest 15.21 MIPS, frames 136, audio peak 0.479
rev0: game 45.0 fps, guest 15.21 MIPS, frames 135, audio peak 0.479
```

`make emu-baseline` (new baseline; the screen changed on purpose) then
`make emu-check` pass on both boards:

- `tst/frame-rev1.sha256` = `b270b41cc9171fda2051bd731cb451314be6ddf96ebb0d724555ef3f19930c03`
- `tst/frame-rev0.sha256` = `b270b41cc9171fda2051bd731cb451314be6ddf96ebb0d724555ef3f19930c03`
  (same picture: the layout is board-independent)

A-press runs, visually checked: `a@1` → PAUSED panel, red border, all bars
empty, hint `A: RESUME`; `a@1` + `a@2.5` → PLAYING again with bars.

## WAV measurements

6 s captures, `--wav`, band-limited with `make wavpeak … LP=2000` (the bare pin
is the 16 kHz carrier). The emulator starts the guest about 0.73 s into the
capture (the template binary shows the same 16 frames at 1 s), so windows
begin after that; before it the file is the DC-blocked startup.

| Board | Window | Filter | Peak | RMS |
| --- | --- | --- | --- | --- |
| Rev1 | 0.75–1.20 s, playing | LP 2 kHz | **0.170** | 0.050 |
| Rev1 | 0.75–1.20 s, playing | bare pin | 0.290 | 0.203 |
| Rev1 | 2.50–6.00 s, A@1.8 paused | LP 2 kHz | **0.005** | 0.004 |
| Rev1 | 2.50–6.00 s, A@1.8 paused | bare pin | 0.250 | 0.188 |
| Rev0 | 0.75–1.20 s, playing | LP 2 kHz | **0.170** | 0.049 |
| Rev0 | 0.75–1.20 s, playing | bare pin | 0.276 | 0.175 |
| Rev0 | 2.50–6.00 s, A@1.8 paused | LP 2 kHz | **0.006** | 0.004 |
| Rev0 | 2.50–6.00 s, A@1.8 paused | bare pin | 0.250 | 0.181 |

Pause/resume round trip (Rev1, `a@1` + `a@2.5`): band peak 0.369 in
0.20–0.90 s, **0.005** in 1.20–2.40 s (paused), **0.171** in 3.00–5.90 s
(resumed) — the saved/restored volumes and the resumed tick cadence are real.
The audio-band peak drops 30x on pause; the bare pin only moves 0.29 → 0.25,
i.e. the centred "silence" is still a 16 kHz full-scale square (spike risk 1).

Pitch check (`tst/wav_peak.cpp` gained an optional Goertzel probe,
`TONE=<Hz>`, on the same filtered window): the emulated device binary puts its
energy on the note table's frequencies and nowhere else.

| Probe | Rev1 playing | Rev0 playing | Rev1 paused |
| --- | --- | --- | --- |
| 130.81 Hz (note 13) | 0.009 | — | — |
| 261.63 Hz (note 25) | 0.016 | 0.015 | 0.000 |
| 329.63 Hz (note 29) | 0.009 | — | — |
| 392.00 Hz (note 31) | 0.019 | 0.018 | — |
| 659.26 Hz (note 39) | 0.012 | — | — |
| 440 Hz (not in the stream) | 0.001 | 0.001 | — |
| 1000 Hz (not in the stream) | 0.001 | — | — |

So the 16 kHz sample clock, the `6 * (1000/rate)`-quantized tick and the
`noteTable` phase increments produce the intended pitches on the device build,
not just in the host tests. Frequencies above 392 Hz fade because the 2 kHz
two-pole window used for the probe (and a real transducer) attenuates them.

## Remaining risks / open questions

1. **Nothing has been heard on hardware.** All audio numbers here are the
   emulator's pin signal; the transducer, the Rev0 piezo vs Rev1 magnetic
   buzzer, loudness and clicks are device-only questions.
2. **Carrier audibility at "silence"** (spike risk 1, unchanged): duty 1500 is
   a 50% square, not a DC level. Options remain a higher carrier at the same
   sample rate, an RC stage, or a forced-low rest that contradicts the
   "centred duty" decision.
3. **ISR jitter vs DMA/USB** (spike risk 3) is not modelled by the emulator.
   The always-on 16 kHz ISR is a little more busy now than the spike's
   (mixer + tick + decoder), priority 0.
4. **`periph=full` link collision** (spike risk 2) is now an AtmFx requirement
   rather than a spike note: the library defines the timer vectors.
5. **`ATM_FX_COMPACT_RING` 64** must match the stream build (`--ring 64`);
   the demo's copied fixture is 269 B in 27-byte records, so it is not
   affected, but wave 4's song pipeline must keep the two in step.
6. **Facade `playFlash` return value** is `isActive()` after the call; it does
   not distinguish "rejected stream" from "already ended" (a 2-byte stream
   arms and stays active). Games that care can read `atm_fx_compact_state.error`.
7. **`service()` ordering** matters and is easy to get wrong: calling it before
   `gfx_wait()` would race the display DMA (CHSd/CHGfx bus rule). The demo is
   the reference; a library example should say so too (wave 5).
