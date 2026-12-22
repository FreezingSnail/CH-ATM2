# AtmFx wave 1 — output

Port of ATMlib2FX v1.2.4 (upstream HEAD `8074e8b`, BSD-3) to the CHGame
(CH32X035). Wave 1 = portable playback core + host tests. No device timer, no
SD, no git operations.

Wave 3 (device oscillator + facade + demo) is in [output-wave3.md](output-wave3.md);
the open questions below are answered there.

## Files

```
AtmFx/
  library.properties                    name=AtmFx, architectures=ch32v, BSD-3-Clause
  LICENSE                               upstream BSD-3 text, verbatim
  NOTICE                                attribution (TEAM a.r.g., STG, JO3RI, Delio Brignoli)
  Makefile                              test (default), syntax, clean
  src/atmfx/
    atm_cmd_constants.h                 upstream, byte-identical
    cmd_parse.c                         upstream, byte-identical
    atm_synth.h                         ported (+config/compat/osc_iface includes, extern "C")
    atm_synth.c                         ported (PROGMEM/pgm_read_word removed)
    atm_fx_compact.h                    ported (+config/compat includes, CHUNK guard)
    atm_fx_compact.c                    ported (AVR atomic block -> compat.h)
    compat.h                            NEW  PROGMEM/pgm_read no-ops, ATM_FX_COMPACT_ATOMIC
    atmfx_config.h                      NEW  library defaults (ring 64, loops on)
    osc_iface.h                         NEW  portable seam extracted from osc.h
    mixer.h                             NEW  pure one-sample mixer math
    backend_flash.h / backend_flash.cpp NEW  fetch + play/stop/pause/resume/service facade
  tst/
    main.cpp                            C++17, framework-free, tests a-j
    stub_osc.c/.h                        software osc_iface: 16 kHz samples, 8-sample prescaler
    fixtures/
      basic_stream.bin   (269 B)   basic_stream_bin.h   (xxd -i)
      loop_stream.bin    ( 50 B)   loop_stream_bin.h
      stress_stream.bin  (101 B)   stress_stream_bin.h
      basic_review.json, basic_checksums.txt,
      loop_checksums.txt,
      stress_review.json, stress_checksums.txt
```

Fixture note: the prompt's paths (`fx/basic/stream.bin`, `fx/basic/report.json`)
do not exist in the upstream tree. The streams live under `expected/stream.bin`
and there is no `report.json`; the committed metadata is
`expected/review.json` + `expected/checksums.txt`, which are what got copied.
`loop/expected/` has only `checksums.txt`.

## Deviations from upstream (exact hunks)

`atm_cmd_constants.h`, `cmd_parse.c`: unchanged (`diff` empty).

### atm_synth.c — only the AVR access removed

```diff
 #include <string.h>
-#include <avr/pgmspace.h>
 
 #include "atm_synth.h"
@@
-const uint16_t noteTable[64] PROGMEM = {
+const uint16_t noteTable[64] = {
@@
-	return pgm_read_word(&noteTable[(note_idx) & 0x3F]);
+	return noteTable[(note_idx) & 0x3F];
```

Effect math, `MAX_VOLUME 127`, the note table values and both included
fragments (`cmd_parse.c`, `atm_fx_compact.c`) are untouched.

### atm_synth.h — seam swap + C++ linkage

```diff
-#include "osc.h"
+/* Port additions: library config defaults and the AVR->CH32 shims must be
+ * established before any downstream header is parsed (see output.md). */
+#include "atmfx_config.h"
+#include "compat.h"
+#include "osc_iface.h"
 #include "atm_cmd_constants.h"
@@
 struct atm_cmd_data;
 
+#ifdef __cplusplus
+extern "C" {
+#endif
+
 extern struct atm_synth_state atmlib_state;
@@
 struct atm_cmd_data {
 	uint8_t id;
 	uint8_t params[3];
 };
 
+#ifdef __cplusplus
+}
 #endif
+
+#endif
```

The `extern "C"` guard is required because `backend_flash.cpp` (C++) calls the
C-linked core; upstream never mixed TUs (only `.c` included the header).

### atm_fx_compact.h

```diff
 #include <stdint.h>
 
-/* Music ring size (power of two). 32-byte target; judged by the spike. */
+/* Port addition: the library config and the AVR->CH32 shims are pulled in
+ * here (and not only from atm_synth.h) so every translation unit that sees
+ * struct atm_fx_compact_state agrees on ATM_FX_COMPACT_RING and the other
+ * layout-affecting macros. See output.md. */
+#include "atmfx_config.h"
+#include "compat.h"
+
+/* Music ring size (power of two). 32-byte target; judged by the spike.
+ * (Library default is set in atmfx_config.h; this guard keeps the upstream
+ * standalone behaviour when the header is used outside the library.) */
 #ifndef ATM_FX_COMPACT_RING
 #define ATM_FX_COMPACT_RING (32)
 #endif
@@
-/* Largest foreground FX fetch per transaction (direct into the ring). */
-#define ATM_FX_COMPACT_CHUNK (16)
+/* Largest foreground FX fetch per transaction (direct into the ring).
+ * (Port: upstream defines this unconditionally; the guard is added so the
+ * library config can override it. See output.md.) */
+#ifndef ATM_FX_COMPACT_CHUNK
+#define ATM_FX_COMPACT_CHUNK (16)
+#endif
```

`ATM_FX_COMPACT_CHUNK` was the only listed knob upstream forced
unconditionally (`RING`/`LOOP`/`LOOP_STREAMING`/`DIAG`/`LOOP_MAX_REGION` were
already `#ifndef`). Header inclusion of the config also guarantees the C and
C++ TUs agree on `sizeof(struct atm_fx_compact_state)`; without it
`backend_flash.cpp` would see ring 32 while the core used 64.

### atm_fx_compact.c — atomic block replaced

```diff
 /* Replacement/pause critical sections. The timer consumer and the foreground
  * control API share the ring descriptor; the control API runs its mutation
- * between complete ticks. On AVR use an interrupt-restoring atomic block; on a
- * host build (the trace harnesses) the single-threaded shim needs nothing. */
-#if defined(__AVR__)
-#include <util/atomic.h>
-#define ATM_FX_COMPACT_ATOMIC ATOMIC_BLOCK(ATOMIC_RESTORESTATE)
-#else
-#define ATM_FX_COMPACT_ATOMIC if (1)
-#endif
+ * between complete ticks. ATM_FX_COMPACT_ATOMIC is provided by compat.h: a
+ * single-statement no-op on the single-threaded host build (the trace
+ * harnesses) and an mstatus save/restore on the CH32 device build. */
```

Everything else in the decoder (record framing, preflight, ring defaults,
pinned/streaming loops, underrun freeze, pause/resume, error codes) is
upstream verbatim.

### New files (not upstream)

* `compat.h`: `PROGMEM`, `pgm_read_*` no-ops (each `#ifndef`-guarded, so the
  CH32 core's own definitions win). Atomics:
  host `#define ATM_FX_COMPACT_ATOMIC if (1)`;
  CH32 (`ARDUINO_ARCH_CH32` or `ATMFX_DEVICE_CH32`)
  `for (mstatus = __get_MSTATUS(), once = (__disable_irq(), 1u); once; once = (__set_MSTATUS(mstatus), 0u))`
  after `#include <Arduino.h>` (the CHGame core's `core_riscv.h`).
  `TODO(wave 2/3)`: verify on device. The section does not nest (same caveat
  as upstream `ATOMIC_BLOCK`); `atm_fx_compact_stop()` can be called from the
  tick ISR, where mstatus is saved with `MIE` already clear, so the restore is
  a no-op there.
* `atmfx_config.h`: `ATM_FX_COMPACT_RING 64`, `LOOP 1`, `LOOP_STREAMING 1`,
  `DIAG 0`, `CHUNK 16`, `LOOP_MAX_REGION 0xFFFF`. Upstream defaults were
  ring 32, loop 0, streaming = loop, diag 0.
* `osc_iface.h`: `OSC_SAMPLERATE 16000`, `OSC_ISR_PRESCALER_DIV 8`,
  `OSC_TICKRATE_MAX 2000`, `OSC_PHASE_INC_MAX 0x3FFF`, `OSC_MOD_MAX 255`,
  `OSC_TICK_CALLBACK_COUNT 2`, `enum osc_channels_e`, `struct osc_params`,
  `osc_params_array[]`, `osc_pha_acc_array[]`, `osc_tick_callback`,
  `osc_setup`, `osc_reset`, `osc_set_tick_rate`, `osc_set_tick_callback`,
  `osc_get_tick_callback`, plus the `ATM_HAS_OSC_CH0..3`/`ATM_HAS_NOISE` gates.
  Only `osc_setup`, `osc_set_tick_rate(0,…)` and `osc_set_tick_callback(0,…)`
  are used by the ported core; the rest is the mixer/device contract.
  `osc_reset` became public (upstream: `static` in osc.c) so the stub and
  `ch_osc.cpp` share one reset contract.
* `mixer.h`: `atmfx_mix_square`, `atmfx_mix_noise`, `atmfx_mix_sample`
  (`OSC_DC_OFFSET 512`, `OSC_PWM_TOP 1023`). Noise first, then channels 0-2,
  exactly the upstream ISR order. LFSR state is
  `osc_params_array[OSC_CH_THREE].phase_increment` (upstream); `acc[3]` is
  unused, matching upstream. Output clamped to `[0, 1023]`.
* `backend_flash.*`: `atm_fx_compact_fetch` reads `{base, len}` and returns 0
  outside it (also guards `offset + i` overflow). `atmfx_play_flash` is a port
  addition in one respect: it rejects `NULL`, `len < 2` and a first byte that
  is not `0xC0`/`0xC1`, leaving the player inactive. Upstream skips byte 0
  without validating it, so a 1-byte `{0x00}` stream would arm and then freeze
  on underrun forever. The decoder API itself is unchanged and can still be
  called directly with an unvalidated stream.
* `tst/`: `main.cpp` (C++17), `stub_osc.c` (C11), `Makefile`,
  fixtures (xxd -i headers, no Python).

## Tests

Command: `cd AtmFx && make test`

```
a_decode_basic       PASS
b_loop               PASS
c_pause_resume       PASS
d_underrun           PASS
e_malformed          PASS
f_mixer              PASS
g_tempo              PASS
h_fetch_bounds       PASS
i_cue                PASS
j_stress_fixture     PASS

10/10 tests passed, 1225 checks, 0 failures
```

(191 checks at wave 1; wave 3 added the PWM-mapping and rate-0 checks to
`f_mixer`/`g_tempo` — see [output-wave3.md](output-wave3.md).)

Mapping to the brief:

| Req | Test | What is proven |
| --- | --- | --- |
| a | `a_decode_basic` | after the first tick: `tick_rate 50`; ch0 vol 80/mod 127/note 25; ch1 80/127/37; ch2 64/200/13; ch3 vol 90/note 10; live `osc_params_array` and phase increments (noteTable: 1072/2143/536/451). Finite run completes: `is_active()==0`, `error==0`, `channel_active_mute & 0x0F == 0`; `service()` after the end is a no-op. |
| b | `b_loop` | `loopable`, 22-byte region pinned; 2000 ticks with `active==1`, `error==0` every tick (>1000 wraps); decoder signature repeats with the loop's real 2-tick period (the region's first record has gap 0, so it chains with the next record in the same tick). |
| c | `c_pause_resume` | after 5 ticks, pause: all live vols 0, `is_paused`, still active; 3200 samples (10 music periods at tempo 50) leave the full decoder/osc state byte-identical; resume restores the live vols and the next tick advances. |
| d | `d_underrun` | no `service()`: the tick freezes with `active==1`, `error==0`; 10 more ticks leave decoder, `atmlib_state`, `osc_params_array` and `osc_pha_acc_array` byte-identical; `service()` grows the ring and the next tick progresses. |
| e | `e_malformed` | `{0x00}` 1-byte stream: inactive; len 65 > ring 64: `error==2`, inactive; finite record len 5 with bitmap 0: `error==1`, inactive. |
| f | `f_mixer` | silence = 512; `(acc>>8) < mod` selects ±vol across the threshold; 16-bit acc wrap; 4×127 → 1020; out-of-spec 4×255 clamps to 1023; LFSR seed 0x0001 gives the hand-computed 16-sign golden (+×13, −, +, +) and the matching state chain. |
| g | `g_tempo` | `osc_set_tick_rate` 128 → 120 samples, 255 → 56, 8 → 2000 (first fire at the first 8-sample boundary); in-stream `SET_TEMPO 128` changes the very next interval to 120 samples and `SET_CUE` appears on the tick after that. |
| h | `h_fetch_bounds` | fetch at/after `len` returns 0 (canary byte past the stream never leaks); partial fetch returns the last byte then 0; `len 0`, `len 1`, `NULL`, bad magic all leave the player inactive and never tick. |
| i | `i_cue` | hand-built `SET_CUE(0x77, 5)` record: `atm_synth_get_cue()` = 0 before the tick, 5 after, then 0 (read clears). |
| j | `j_stress_fixture` | upstream `stress` stream (tempo 255) runs 2000 ticks with `error==0`. |

Determinism: the binary was run twice; identical output (191 checks, 0
failures). No randomness, no wall-clock dependency.

### Ground truth used for `fx/basic` record 0

```
1B 00 0F | ch0 07 72 32 74 50 76 7F 19 | ch1 05 74 50 76 7F 25
           ch2 05 74 40 76 C8 0D | ch3 03 74 5A 0A
```
`72 32` SET_TEMPO 50, `74 50` SET_VOLUME 80, `76 7F` SET_MOD 127, `19` note
25; `25` = note 37; `40` = vol 64, `C8` = mod 200, `0D` = note 13; `5A` = vol
90, `0A` = note 10.

`fx/loop` region (offset 27, 22 bytes) records: len 5 gap 0 bitmap 0x11
(`ARPEGGIO_OFF`, restart mask 1), len 11 gap 1 (tempo/vol/mod/note), len 6
gap 1 (`SET_VOLUME 0`). The gap-0 record is chained into the same tick as its
successor by the upstream loop path, hence the 2-tick steady state.

## Build warnings remaining

1 warning, upstream source, left verbatim in `cmd_parse.c` (the brief says
verbatim):

```
src/atmfx/cmd_parse.c:149:10: warning: enumeration values
'ATM_CMD_NP_SET_LOOP_PATTERN' and 'ATM_CMD_NP_CALL' not handled in switch
[-Wswitch]
```

`process_np_cmd` intentionally ignores those ids (pattern traversal was
resolved offline; the compact stream never emits them). Silencing it would
mean adding `default:`/case labels to a verbatim file, so it stays. Nothing
else warns under `-Wall -Wextra` (C11) or `-Wall -Wextra` (C++17).

No device build was attempted (wave 1 is host-only; the CH32 toolchain is not
exercised here).

## Notes for the device build (wave 2/3)

* Call `atmfx_play_flash()` only outside a display DMA window; it prefills the
  ring with a few memcpys from flash and then arms the tick callback.
* Call `atmfx_service()` in the main loop **between `gfx_wait()` and the next
  flush**, with sample interrupts enabled. Never from the audio ISR.
* The facade is silent about failure: `atmfx_play_flash` with a bad pointer,
  length or magic leaves the player inactive (`atmfx_is_active()==0`).

## Open questions for wave 2/3

1. **PWM mapping vs `docs/atmfx-port.md`.** `mixer.h` returns the AVR compare
   value 0..1023 (silence 512). The plan's `duty = 1500 + mix*5/2` assumes a
   *signed* mix and a different full scale (508*2.5 = 1270 vs 512*2.93 =
   1500). Wave 3 must pick one: `duty = mix * 3000 / 1024` (full scale,
   silence 1500) or feed the signed sum to the documented formula. The test
   golden is 0..1023, so either mapping is a linear scale at the ISR. Also
   confirm the 10-bit silence value survives the 3000-count period (it must
   be recomputed, not copied).
2. **Verify the CH32 atomic path** (`compat.h`): `ARDUINO_ARCH_CH32` +
   `<Arduino.h>` + `__get_MSTATUS/__set_MSTATUS/__disable_irq` compiles with
   the CHGame core 0.4.1; and confirm the ISR context (`stop()` from the tick)
   plus the non-nesting caveat.
3. **`osc_setup()` ownership.** `atm_synth_setup()` calls `osc_setup()`,
   which upstream also configures PWM/timer. `ch_osc.cpp` must implement the
   whole `osc_iface.h`, but decide whether `AtmFx.h`'s `begin()` calls
   `atm_synth_setup()` or `ch_osc` initialises itself and `atm_synth_setup()`
   becomes a no-op beyond the channel pointers. Mixing both would reconfigure
   the timer mid-song.
4. **18-bit / timer details.** The ISR must run `osc_tick_handler`'s
   two-slot, 8-sample prescaler exactly (first fire on the first boundary,
   reload the preset *after* the callback returns so an in-stream `SET_TEMPO`
   applies to the interval that just started — wave 1 pins that behaviour).
5. **`osc_set_tick_rate(0, 0)`** divides by zero upstream. `atm_synth_set_tempo`
   clamps 0→1, but a direct seam call with 0 traps. Decide whether `ch_osc`
   guards it.
6. **Ring 64 and song authoring.** The library default is 64 while upstream
   authoring defaults to 32; streams must be built with `--ring 64`
   (`ATM_FX_COMPACT_RING` must match on both sides) or the decoder rejects
   records > ring with error 2. `ATM_FX_COMPACT_CHUNK` is now overridable if
   the flash/SD fetch wants larger transactions.
7. **Facade for games.** No `src/AtmFx.h` C++ class was written (layout doc
   lists it for wave 3). `backend_flash.h` is the C API; wave 3 can wrap it
   without changing the decoder.
8. **Fixture licensing.** The upstream example songs copied into
   `tst/fixtures/` have no separate licence statement; they are test vectors
   only and are not linked into any game.
