/*
 * backend_flash.h - flash-resident stream backend and the small C facade the
 * CHGame game code (and its emulator harness) uses.
 *
 * Wave 1 scope: one song in .rodata (CHGame `const` stays in flash and is read
 * normally; no PROGMEM). SD is phase 2 and will implement the same facade.
 *
 * Device integration note (wave 2/3): call atmfx_service() from the main loop
 * between gfx_wait() and the next flush, with sample interrupts enabled.
 * atmfx_play_flash() must also run outside the display DMA window; it prefills
 * the ring (a handful of memcpys from flash) before arming the tick callback.
 */
#ifndef ATMFX_BACKEND_FLASH_H
#define ATMFX_BACKEND_FLASH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Play (or replace with) a stream that lives at `base`/`len` in flash.
 * Streams shorter than 2 bytes, a NULL base, or a first byte that is not the
 * compact magic (0xC0 finite, 0xC1 loop) are rejected: the player stays
 * inactive rather than arming on bytes that cannot form a record. */
void atmfx_play_flash(const uint8_t *base, uint32_t len);
uint8_t atmfx_play_tracker(const uint8_t *score, uint32_t len);

/* Limit a looping score to a number of complete passes. Zero means unlimited. */
uint8_t atmfx_play_tracker_passes(const uint8_t *score, uint32_t len, uint8_t passes);

void atmfx_stop(void);
void atmfx_pause(void);
void atmfx_resume(void);
/* Foreground refill. Call between complete display transactions. */
void atmfx_service(void);
uint8_t atmfx_is_active(void);
uint8_t atmfx_is_paused(void);

#ifdef __cplusplus
}
#endif

#endif /* ATMFX_BACKEND_FLASH_H */
