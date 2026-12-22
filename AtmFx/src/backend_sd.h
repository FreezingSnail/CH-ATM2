/*
 * backend_sd.h - SD-card stream backend for AtmFx (wave 6).
 *
 * Same facade shape as src/atmfx/backend_flash.h: a stream source, a play call
 * and the shared stop/pause/resume/service/is_active entry points. The decoder
 * reads through the SD callback installed by atmfx_play_file().
 *
 * Timing contract (CHSd bus rule):
 *   - atmfx_sd_init() runs sd::init() (up to ~1 s) and fat::mount(), both over
 *     SPI1, which the panel shares. Call it once at boot, after gfx_begin()
 *     and before the first flush, where gfx_chunkScratch() is free. It does
 *     not draw and does not touch the framebuffer.
 *   - atmfx_play_file() and every ring refill through service() may read one
 *     512-byte block per miss: ~0.5 ms of bytes plus the card's access time,
 *     ~1.5 ms typical, up to the card's own worst case on a cold block. Call
 *     both only between gfx_wait() and the next gfx_flushAsync(), with the
 *     sample interrupt enabled. play_file prefills the ring, so it can block
 *     for one block read; service() blocks only when the cached block is not
 *     the one the stream needs next.
 *   - A failed block read (card removed, broken chain) latches
 *     atmfx_sd_error(); the fetch zero-fills the rest of that request (the
 *     same rule as the flash backend at EOF) and the demo must stop and show
 *     its card-error state. Read failures are sticky until the next
 *     play_file() or atmfx_sd_clear_error().
 *
 * Memory: one persistent 512 B cache and a 16-run extents list (128 B) live in
 * BSS. This cache must NOT be gfx_chunkScratch(): drawing clobbers it.
 *
 * Host testability: the two card operations are function pointers. On the
 * device, atmfx_sd_init() installs the FAT-backed pair; a host test installs
 * an in-memory pair with the same contract. atmfx_sd_attach() is the portable
 * geometry seam used by play_file() and by the host tests.
 */
#ifndef ATMFX_BACKEND_SD_H
#define ATMFX_BACKEND_SD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ATMFX_SD_BLOCK_SIZE 512u
#define ATMFX_SD_MAX_RUNS 16u

/* The folder on the card, as an 11-character FAT short name (8 + 3, padded). */
#define ATMFX_SD_FOLDER "ATMFX      "

/* One run of consecutive card blocks that holds part of the file. The layout
 * matches CHSd's fat::Run (two uint32_t fields); backend_sd.cpp asserts that
 * before casting for fat::read(). */
struct atmfx_sd_run {
	uint32_t lba;
	uint32_t blocks;
};

/* Read block `block` (0 = the file's first 512 bytes) into `dst`.
 * true: the 512 bytes arrived. false: past the end or the card did not
 * deliver (sticky error; call atmfx_sd_init() before trusting reads again). */
typedef bool (*atmfx_sd_read_fn)(uint32_t block, uint8_t *dst);

/* Resolve an 8.3 name ("CHORD.BIN") to a size and its extents. The name is
 * accepted with an optional dot and in either case. true: the file exists and
 * `runs`/`nRuns` are filled. A file needing more than ATMFX_SD_MAX_RUNS
 * extents is refused (false), not silently truncated: a freshly formatted
 * card or a smaller file avoids it, and the demo reports it as CARD ERROR. */
typedef bool (*atmfx_sd_open_fn)(const char *name, uint32_t *size,
                                 struct atmfx_sd_run *runs, uint8_t *nRuns);

/* Device: sd::init() + fat::mount(), using gfx_chunkScratch(). Installs the
 * FAT-backed read/open pair and returns true when a FAT16/FAT32 volume
 * mounted. false: no card, exFAT/NTFS, or no readable volume; the player then
 * keeps using the flash backend. Safe to call again after a failure. */
bool atmfx_sd_init(void);

/* True when a card mounted at the last atmfx_sd_init(). */
bool atmfx_sd_ready(void);

/* Install the card seams (device init does this; host tests do it directly). */
void atmfx_sd_set_read(atmfx_sd_read_fn fn);
void atmfx_sd_set_open(atmfx_sd_open_fn fn);

/* Attach the file geometry to the persistent cache and reject sizes below 2 B
 * or more runs than ATMFX_SD_MAX_RUNS. Resets the cache, error and magic.
 * play_file() calls this after open; host tests use it directly. */
bool atmfx_sd_attach(uint32_t size, const struct atmfx_sd_run *runs,
                     uint8_t nRuns);

/* Play an 8.3 file from the card through the shared decoder. Resolves via the
 * open seam (fat::open on the device), validates the first byte (0xC0/0xC1),
 * switches the fetch source to SD and calls the same play path as
 * atmfx_play_flash(). Returns false for NULL, a missing card/file, exFAT, a
 * file shorter than 2 B, an unreadable first block or a bad magic; the
 * previous source and player are left alone in that case. */
bool atmfx_play_file(const char *name);

/* Decoder byte source while SD is active. `offset` is relative to the stream
 * start. Reads through the cache, handles requests that cross a block
 * boundary and zero-fills past EOF. */
void atmfx_sd_fetch(uint32_t offset, uint8_t *dst, uint8_t n);

/* First byte of the attached file (0xC0 finite, 0xC1 loop, 0 = none). */
uint8_t atmfx_sd_magic(void);

/* Sticky read failure of the active stream since the last attach/clear. A
 * play_file() that is rejected (missing file, short file, unreadable first
 * block, bad magic) restores the previous stream's state and reports through
 * its return value, so this flag is not disturbed by a failed candidate. */
bool atmfx_sd_error(void);
void atmfx_sd_clear_error(void);

#ifdef __cplusplus
}
#endif

#endif /* ATMFX_BACKEND_SD_H */
