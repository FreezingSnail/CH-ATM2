/*
 * AtmFx.h - C++ facade over the AtmFx flash and SD players.
 *
 * Thin, game-facing wrappers over src/atmfx/backend_flash.{h,cpp} plus the
 * engine setup call. Nothing here is needed to use the C API directly; this
 * exists so a sketch does not have to spell out the C names, and so the
 * ownership rules below live in one documented place.
 *
 * Ownership (wave 1 open questions 3 and 7, resolved in wave 3):
 *   - begin() calls atm_synth_setup() exactly once. That call resets the
 *     engine and calls the oscillator's osc_setup(): on the device,
 *     src/ch_osc.cpp configures the buzzer timer/PWM and starts the 16 kHz
 *     sample interrupt; osc_setup() also resets the oscillator state.
 *     atm_synth_setup() then wires the four channel slots to their osc
 *     params. ch_osc.cpp never calls atm_synth_setup() and nothing calls
 *     osc_setup() again, so the timer is configured once per sketch.
 *   - AtmFx takes the buzzer exclusively: do not call audio::begin(), audio::
 *     sfx() or any other audio:: entry point in a sketch that links AtmFx.
 *
 * When each call is legal:
 *   - begin(): once, after chgame.boot()/gfx_begin() (it programs the buzzer
 *     timer and enables its interrupt; it does not touch the display).
 *   - playFlash(): any time outside a display DMA window (it prefills the
 *     ring with a few memcpys from flash, then arms the music tick). Calling
 *     it while a song plays atomically replaces it.
 *   - sdInit()/playFile(): sdInit() once at boot after gfx_begin(), before the
 *     first flush (it uses gfx_chunkScratch() for the mount). playFile() may
 *     read one 512 B block (~1.5 ms typical) and must run between gfx_wait()
 *     and the next flush, with interrupts enabled, like service().
 *   - service(): between gfx_wait() and the next gfx_flushAsync(), with
 *     interrupts enabled. It only refills the ring; the music tick consumes
 *     it from the 2 kHz interrupt.
 *   - stop()/pause()/resume(): any foreground time, also outside the DMA
 *     window in practice (stop mutes through the live oscillator params).
 *     pause() keeps the position and live state; a paused player is still
 *     active (isActive() stays true).
 *   - cue(): read-and-clear, so call it once per frame at most and cache it.
 *   - isActive()/isPaused(): cheap state reads, safe in the frame loop.
 */
#ifndef ATMFX_H
#define ATMFX_H

#include <stdint.h>

#include "atmfx/atm_synth.h"
#include "atmfx/backend_flash.h"
#include "atmfx/osc_iface.h"
#include "backend_sd.h"

namespace atmfx {

/* Configure the buzzer/PWM and reset the engine. Idempotent: only the first
 * call does anything. Must run before playFlash(). */
inline void begin() {
    static bool started = false;
    if (started)
        return;
    started = true;
    atm_synth_setup();
}

/* Play `len` bytes of a compact stream (magic 0xC0 finite / 0xC1 loop) that
 * live in flash. Replaces any current song. Returns false when the stream is
 * rejected (NULL, shorter than 2 bytes, wrong first byte): the player then
 * stays inactive instead of arming on bytes that cannot form a record. */
inline bool playFlash(const uint8_t *stream, uint32_t len) {
    atmfx_play_flash(stream, len);
    return atmfx_is_active() != 0;
}

/* Four-channel ATMlib2 full score in game flash. Keep the bytes alive
 * through playback. Header errors return false, command errors stop playback. */
inline bool playTracker(const void *score, uint32_t len, uint8_t passes = 0) {
    return atmfx_play_tracker_passes(static_cast<const uint8_t *>(score), len, passes) != 0;
}

/* Mount the card and install the SD seams. Once at boot, after gfx_begin(),
 * before the first flush (gfx_chunkScratch() is used for the mount). Returns
 * false when no FAT16/FAT32 volume mounted (no card, exFAT/NTFS, no volume);
 * the flash backend keeps working. ~1 s with a slow card, ~15 ms with none. */
inline bool sdInit() { return atmfx_sd_init(); }

/* True when a volume mounted at sdInit(). */
inline bool sdReady() { return atmfx_sd_ready(); }

/* Play an 8.3 file ("CHORD.BIN") from /ATMFX/ on the card. Same decoder and
 * same stop/pause/resume/service calls as playFlash; the fetch source is
 * switched to SD. Call it between gfx_wait() and the next flush: it can block
 * for one 512 B block read (~1.5 ms typical). Returns false for a missing
 * card/file, a file shorter than 2 B, an unreadable first block or a bad
 * magic; the previous player/source is left alone. */
inline bool playFile(const char *name) { return atmfx_play_file(name); }

/* First byte of the file attached by the last successful playFile (0xC0
 * finite, 0xC1 loop, 0 without one). */
inline uint8_t sdMagic() { return atmfx_sd_magic(); }

/* A block read failed since the last playFile()/sdClearError(). The demo stops
 * and shows its card-error state; the fetch has zero-filled that request. */
inline bool sdError() { return atmfx_sd_error(); }
inline void sdClearError() { atmfx_sd_clear_error(); }

/* Foreground ring refill. See the timing rule above. */
inline void service() { atmfx_service(); }

inline void stop() { atmfx_stop(); }
inline void pause() { atmfx_pause(); }
inline void resume() { atmfx_resume(); }

/* Armed or paused. A finished finite stream is inactive. */
inline bool isActive() { return atmfx_is_active() != 0; }
inline bool isPaused() { return atmfx_is_paused() != 0; }

/* Most recent cue byte from the stream (read clears). 0 when none. */
inline uint8_t cue() { return atm_synth_get_cue(); }

/* Live channel volume 0..127 as the mixer sees it (0 when silent or paused).
 * For a visualiser: read after gfx_wait() so the frame is drawn from one
 * sample of state. Channel 3 is the LFSR noise voice. */
inline uint8_t channelVolume(uint8_t channel) {
    return channel < OSC_CH_COUNT ? osc_params_array[channel].vol : 0;
}

} // namespace atmfx

#endif /* ATMFX_H */
