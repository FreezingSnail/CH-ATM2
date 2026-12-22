# AtmFx for CHGame

## CH32 speaker timing

Both boards use a 48 kHz PWM carrier. The timer counts 1000 clocks per
period and interrupts on every period. The mixer runs every third interrupt,
keeping the 16 kHz sample rate and 2 kHz tracker clock. Silence uses 50%
duty (500 counts). The higher carrier reduces audible switching noise.
Earlier hardware timing measurements predate this change.

## Choose one playback source

Call `atmfx::begin()` and use the row that fits the game. With the CHGame
default optimized build, the linker drops unused readers and decoders.
No configuration flag is needed.

| Game music | Calls after begin | Example |
| --- | --- | --- |
| Native tracker in game flash | `playTracker(&score, sizeof score)` | [Tracker](examples/Tracker/Tracker.ino) |
| Compact stream on microSD | `sdInit()`, `playFile("CHORD.BIN")`, regular `service()` | [SdPlayer](examples/SdPlayer/SdPlayer.ino) |
| Compact stream in game flash | `playFlash(song, sizeof song)`, regular `service()` | [FlashPlayer](examples/FlashPlayer/FlashPlayer.ino) |

Omit SD initialization and SD-specific calls in flash games. A runtime
selector or fallback that calls both players will include both, as in the
jukebox. Use `make link-check` or `make link-check BOARD=rev0` to build
the examples and inspect the symbols in the linked firmware.

## Native tracker

Use `atmfx::playTracker` to play four-channel ATMlib2 full scores directly
from game flash. Shared patterns stay compressed. The timer reads the
original score as it plays, with no SD access, heap allocation or foreground
refill. The [Tracker sketch](examples/Tracker/Tracker.ino) is a complete
audio-only example. Build it here with `make tracker` or
`make tracker BOARD=rev0`. Run host tests with `make test`.

Include `AtmFx.h` before the song header. Declare the score at file scope
as a constant byte array or an ATMlib2 score struct. CHGame keeps constant
data in flash and accepts the optional PROGMEM spelling.

```cpp
#include <AtmFx.h>
#include "song.h"

// In setup(), after chgame.boot() and gfx_begin()
atmfx::begin();
bool started = atmfx::playTracker(&score, sizeof score);
```

For an array named `song`, use `atmfx::playTracker(song, sizeof song)`.
Pass the size of the entire score. An optional third argument limits a looping
score to that many complete passes; zero (the default) loops without end.
Keep the score alive and unchanged until stopped.
AtmFx owns the buzzer. Use `pause()`, `resume()`, `stop()`, `isActive()`,
`isPaused()` and `cue()` in the atmfx namespace. Calling another player
replaces the song. A shared game loop can keep calling `atmfx::service()`
between display transfers. It does nothing during tracker playback.

The optional accent mixer adds short UI/game cues without changing tracker
voices or state. Call `atmfx_accent_start(ATMFX_ACCENT_CLICK)`,
`ATMFX_ACCENT_GEM`, `ATMFX_ACCENT_UNDO` or `ATMFX_ACCENT_WIN`, and
`atmfx_accent_stop()` to silence it. Accents play alongside either playback
source and never pause or replace the song.

## Host native score optimizer

`../tools/tracker/` contains a C++17 CHGame-only host finalizer for native full
scores. It does not touch Arduino sources, runtime playback, RAM, Arduboy,
compact streams or SD playback. Existing compiled C++ scores and newly emitted
native bytes both enter through `atmfx::tracker::finalizeNative` or
`finalizeNativeBatch` in `NativeOptimizer.h`; the caller supplies original
bytes and a playback verifier callback. `parseFullScore` and
`serializeFullScore` are the bounds-checked typed reader/writer.

The finalizer preserves the original as incumbent, then applies deterministic
duplicate-pattern canonicalization, adjacent call repeat folding (chunks up to
256 plays), repeated whole-command phrase extraction, and selective inlining
of pure leaf calls when a call-containing phrase would otherwise exceed the
two-call nesting limit. Candidate ordering is net serialized savings with
stable ties, and search work is bounded and
reported. Every accepted rewrite is reparsed, checked for recursion, call depth
(entry plus two calls) and the shared 64-command tick budget including
same-tick loop restart, then compared structurally by expanded command schedule
until finite stop or recurrence of complete scheduling state. Unsupported
layouts are preserved byte-for-byte. `NativeVerifier.h` provides the paired
host check against fresh player/oscillator state from the actual mixer and stub
oscillator; it compares every integer sample, all four channel volumes, cue
reads, rate, active/error transitions and stop timing, and is also rebuilt
against Coreward's vendored player for its acceptance run.

Run the library host tests with `make test` in this directory. From the
repository root, `make test` also runs the native optimizer suite
(`../tst/tracker_tests.cpp`) and the demo tests; `make tracker-test` runs the
optimizer suite alone. Coreward's `make music-generate` stages generated headers
in `build/music/`, `make music-check` verifies clean regeneration, and
`make build-candidate` / `make size-candidate` consume those headers in a
separate candidate artifact tree. Default firmware builds consume the
original arrays and invoke no optimizer.

Command-count limits do not prove device timing. Hardware qualification must
measure worst ISR cycles and missed sample deadlines on CHGame under gameplay
and forced peak ticks (16 kHz sample period = 62.5 us, zero missed deadlines,
margin recorded) before switching default firmware to generated headers. Until
then the candidate remains opt-in; this checkout records host results only.

## Score layout and limits

The header contains `ATM_SCORE_FMT_FULL` (0x03), a one-byte pattern count,
one absolute little-endian 16-bit offset per pattern, the channel count 4
and four entry pattern indices. Use the ATMlib2 command macros from
`AtmFx.h`. The original ATMlib v1 raw format uses a different encoding.

Each channel supports two nested calls beyond its entry pattern. The
player allows 64 commands across all channels per tick, including returns
and any same-tick loop restart. It stops on stack overflow, invalid targets,
out-of-bounds commands or exhausted tick budget. The return value reports
header acceptance. Commands are read during playback, so a truncated song
can start and then stop. Use trusted, compiled-in scores.

Compact streams still use `playFlash(bytes, length)` or `playFile("SONG.BIN")`
after `sdInit()` for microSD. Both require regular `service()` calls.
See the [jukebox](../README.md).
