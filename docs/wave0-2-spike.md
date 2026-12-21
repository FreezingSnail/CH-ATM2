# ch-atm-fx — ATMlib2FX output spike: results

Date: 2026-11-28. Wave 0/2 of the AtmFx port (`../../docs/atmfx-port.md` in the
CHGame workspace): a
four-voice, 16 kHz software mixer on the CHGame buzzer, using raw timer
registers and no `audio::` code. This de-risks the output stage before the
`AtmFx/` library is wired in.

> **Superseded by wave 3.** The spike code described here was replaced by the
> AtmFx library (`../../AtmFx/output-wave3.md`); the register tables, map check and
> WAV method below are still the reference for the output stage.

Built with `CHGame:ch32v` 0.4.1 and the default FQBN menus:
`opt=oslto,rtlib=nano,periph=game,usb=serial`.

## Register setup

The buzzer timer is both the PWM carrier and the sample clock. `PSC = 0`
(48 MHz counts), `ARR = 2999` (3000 counts = 16 kHz), `CCR = 1500` at rest.
This differs from `Audio.cpp`'s `PSC = 47` / 1 MHz tone path on purpose; the
enable/disable discipline (MOE, CC2E alone, pin latch low first, alternate
function last) follows
`libraries/CHGame/src/chgame/Audio.cpp`.

### Rev1 — TIM2 CH2 / PA1 (`TIM2_UP_IRQHandler`)

| Step | Register / action |
| --- | --- |
| clocks | `RCC->APB2PCENR \|= AFIO \| GPIOA`; `RCC->APB1PCENR \|= TIM2` |
| safe level | `GPIOA->BCR = 1 << 1`; PA1's output latch low |
| remap | `AFIO->PCFR1 &= ~(7 << 18)` — TIM2 remap 000, CH2 on PA1 |
| reset | `CTLR1=0`, `CTLR2=0`, `SMCFGR=0`, `DMAINTENR=0`, `CCER=0` |
| channel | `CHCTLR1 = 0x4800` (OC2M=100 forced low, OC2PE), `CHCTLR2=0` |
| time base | `PSC=0`, `RPTCR=0`, `ATRLR=2999`, `CH2CVR=1500`, `CNT=0` |
| advanced timer | `BDTR=0x8000` (MOE, no break/dead time), `CCER=0x10` (CC2E) |
| preload | `SWEVGR=1`, `INTFR=0` |
| pin | `GPIOA->CFGLR` nibble 4 = `11` (PA1 AF push-pull, after forced-low) |
| start low | `CNT=2999` then `CHCTLR1=0x6800` (OC2M=110 PWM1, OC2PE) |
| interrupt | `DMAINTENR=0x0001` (UIE); `NVIC_SetPriority(TIM2_UP_IRQn, 0)`, `NVIC_EnableIRQ` |
| run | `CTLR1=0x81` (ARPE + CEN) |
| ISR | `TIM2->INTFR=0`, mix one sample, `TIM2->CH2CVR=duty` |

### Rev0 — TIM1 CH2 / PB10 (`TIM1_UP_IRQHandler`)

The same timer registers on TIM1, with:

| Step | Register / action |
| --- | --- |
| clocks | `RCC->APB2PCENR \|= AFIO \| GPIOB \| TIM1` |
| safe level | `GPIOB->BCR = 1 << 10` |
| remap | `AFIO->PCFR1 = (PCFR1 & ~(7 << 15)) \| (1 << 15)` — TIM1 partial remap 1, CH2 on PB10 |
| pin | `CFGHR_tmpB` nibble 8 = `11` (PB10 AF push-pull), written through the core's write-only shadow |
| interrupt | `NVIC_SetPriority(TIM1_UP_IRQn, 0)`, `NVIC_EnableIRQ`; `TIM1_UP_IRQHandler` |

TIM1 is not used by CHGfx on Rev0 (the backlight is always on there) and the
core's `tone()` is TIM3 on both variants; on Rev1 TIM1 is left completely
alone (backlight/LED).

## Mixer

At each 16 kHz update:

- Three square voices with 16-bit phase accumulators:
  `phase += inc; (phase >> 8) < 128 ? +vol : -vol`.
- One LFSR noise voice: shift left; new LSB = old bit 14 XOR old bit 13;
  `+vol` when the new bit 15 is clear, else `-vol`.
- `mix = sum(voices)`, `duty = 1500 + mix * 5 / 2`, clamped to `0..2999`;
  `CCR` has preload enabled (one sample of latency accepted).
- Demo volumes: squares 60 each, noise 24; full chord `mix = 204`,
  duty 2010/990. Rest and mute use `duty = 1500`.
- No floating point, no division in the ISR path beyond the constant
  `*5/2` and the 8-bit phase compare.

Pitch is computed in the rules layer as a `uint16_t`:
`phaseInc(hz) = hz * 65536 / 16000`.

Test program: three-note triads on the square voices, with the LFSR as the
fourth voice — C major 262/330/392 Hz, A minor 220/262/330, F major
175/220/262, G major 196/247/294. Each chord plays 0.5 s, then 0.25 s of
rest; the 3 s progression loops. A toggles mute. The screen is a static
title plus the current chord and PLAY/REST/MUTED state.

## Fallback decision

Used the output timer's own update interrupt on both boards. No TIM3
fallback was needed: 6 s headless captures on both boards show no dropped
sample clock and the expected chord/rest envelope. A separate TIM3 interrupt
remains the fallback if the device shows jitter or a duty written too late.

One build constraint this exposed: with `PERIPH=full`, the core's
`HardwareTimer.cpp` defines the same `TIM1_UP_IRQHandler` /
`TIM2_UP_IRQHandler` vectors, so the sketch would fail to link. The default
`PERIPH=game` (`-DTIM_MODULE_ONLY`) compiles that wrapper out and leaves the
vectors free. The AtmFx library's future `ch_osc.cpp` has the same constraint.

## Map-file audio check

Both maps (`dist/rev1/...map`, `dist/rev0/...map`):

- `grep -c Audio.cpp` → **0** in both. `Audio.cpp.o` is not an archive member
  pulled in, and no `audio::` symbol is linked.
- `osSystickHandler` itself does not survive LTO as a symbol; the core's weak
  hook is `noOsSystickHandler` in `core.a(clock.c.o)`
  (`.text.noOsSystickHandler`), reached from `SysTick_Handler`. There is no
  definition from `Audio.cpp`.
- The spike's own vector is present: `TIM2_UP_IRQHandler` at `0x4df2`
  (Rev1), `TIM1_UP_IRQHandler` at `0x4d56` (Rev0).

## Tests

`make test`: **2152 checks, 0 failures**. Covered:

- output geometry (48 MHz / 16 kHz / ARR 2999 / center 1500)
- phase increments for every chord tone
- duty scaling and both clamp limits (the template's clamp-test slot)
- square pulse compare at 128/255 and negative volume
- LFSR golden steps `0xACE1 → 0x59C3 → 0xB387 → 0x670F`, sign and non-zero
- chord/rest timing, wrap at 3.0 s, chord names
- `mixAt()` for play, rest and mute
- mute toggle not disturbing the progression
- the template's original spark rules, retained in `src/template_game.hpp`
  as a host regression (firmware does not include them)

## Size

Rev1:

```
size: flash=10036/50944 (40908 free)  ram=11500/18416 (6916 free)
size: binary extent=10296 bytes; saving: two pages
```

Rev0:

```
size: flash=9896/50944 (41048 free)  ram=11508/18416 (6908 free)
size: binary extent=10156 bytes; saving: two pages
```

## Emulator gate

`make emu` (3 s, no input): 45 fps, display on, `audio peak 0.498` on Rev1
and `0.499` on Rev0, board rev1/rev0. That number is the DC-blocker's
first-sample transient, not the chord level; windowed numbers are below.

`make emu-baseline` then `make emu-check` passed on both boards:

- Rev1 `tst/frame-rev1.sha256` = `883f6afe8245d0e3436e8137191430ae2d094bfb1bc898040c2ab493bb4b514c`
- Rev0 `tst/frame-rev0.sha256` = `3ecd65f84c25fcbe568e5262bb0d0ebb5b123c8fea471131d9aadf5f34db700a`

## WAV measurements

Captured with:

```sh
chg_headless dist/rev1/ch-atm-fx.ino.bin 6 build/rev1-play.ppm --board rev1 \
  --wav build/rev1-play.wav
chg_headless dist/rev1/ch-atm-fx.ino.bin 6 build/rev1-mute.ppm --board rev1 \
  --press a@1.8:0.1 --wav build/rev1-mute.wav
# the same two runs with --board rev0
```

`make wavpeak WAV=... FROM=... TO=... LP=2000` isolates the audio-band
envelope. Without `LP`, the 16 kHz PWM carrier dominates the raw pin signal.

| Board | Window | Filter | Peak | RMS |
| --- | --- | --- | --- | --- |
| Rev1 | 0.75–1.20 s, chord | LP 2 kHz | 0.090 | 0.040 |
| Rev1 | 1.25–1.45 s, rest | LP 2 kHz | 0.007 | 0.004 |
| Rev1 | 2.50–6.00 s, muted (A@1.8) | LP 2 kHz | 0.006 | 0.004 |
| Rev1 | 0.75–1.20 s, chord | bare pin | 0.279 | 0.174 |
| Rev1 | 2.50–6.00 s, muted | bare pin | 0.250 | 0.184 |
| Rev0 | 0.75–1.20 s, chord | LP 2 kHz | 0.092 | 0.040 |
| Rev0 | 1.25–1.45 s, rest | LP 2 kHz | 0.006 | 0.004 |
| Rev0 | 2.50–6.00 s, muted (A@1.8) | LP 2 kHz | 0.006 | 0.004 |
| Rev0 | 0.75–1.20 s, chord | bare pin | 0.261 | 0.193 |
| Rev0 | 2.50–6.00 s, muted | bare pin | 0.250 | 0.182 |

Audio-band peak drops by about 15x after the mute press (0.090 → 0.006 on
Rev1, 0.092 → 0.006 on Rev0), and the rest gaps are equally low. The un-muted
headless `audio peak` line stays at 0.498–0.499 because it includes the
startup transient and, without filtering, the carrier.

`chg_headless --wav` works (tools/headless.c) although the usage text does not
list the flag.

## Risks for wave 2

1. **Center duty is not electrical silence.** At 1500/3000 the output is a
   full-scale 16 kHz square, not a constant level. The bare-pin WAV peak
   barely moves on mute (0.279 → 0.250); only the audio-band envelope goes to
   zero. A real magnetic buzzer (Rev1) may filter the carrier mechanically, a
   piezo (Rev0) much less so. Measure both on hardware. If the carrier is
   audible, options are a higher carrier with the same 16 kHz sample rate
   (24/32 kHz), a two-stage RC, or forcing the output low in rests (which
   contradicts the "duty 1500 is silence" decision in the design doc).
2. **`PERIPH=full` link collision.** `HardwareTimer.cpp` defines the same
   timer vectors unless `TIM_MODULE_ONLY` is set. `AtmFx/src/ch_osc.cpp` must
   either require `PERIPH=game`, hook the core's timer API, or choose another
   interrupt source.
3. **ISR timing vs DMA/USB.** The emulator does not model bus contention or
   interrupt latency. The mixer runs at priority 0; verify on the device that
   the 62.5 µs budget holds while CHGfx's DMA and USB run.
4. **No 2 kHz music tick yet.** The spike steps chords from `millis()`; the
   library still needs the divide-by-8 tick from the 16 kHz ISR to reproduce
   AVR tempo.
5. **No click/phase policy.** Chord changes and unmute step the duty with no
   ramp; the phase accumulators freeze while muted. Listen for clicks on
   hardware.
6. **Gain/volume calibration.** 2.5x and 60/60/60/24 were chosen for a clear
   WAV; transducer loudness and headroom need a device pass. 32 kHz quality
   remains a later option.
7. **Rev0 TIM1 ownership.** CHGfx does not touch TIM1 and `tone()` is TIM3,
   but any future TIM1 use on Rev0 now conflicts with the buzzer.
