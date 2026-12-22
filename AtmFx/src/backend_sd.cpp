/*
 * backend_sd.cpp - SD-card stream backend for AtmFx (wave 6).
 *
 * The portable half (cache, boundary handling, EOF zero-fill, magic check) is
 * plain C++ and is exercised by the host tests with an in-memory card. The
 * device half installs CHSd-backed read/open seams in atmfx_sd_init(); it is
 * compiled only for the CH32 build.
 *
 * RAM: one 512 B cache plus 16 runs (128 B), all in BSS. The cache is aligned
 * for fat::read(), which is allowed to take a 4-byte-aligned buffer.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "atmfx/atm_fx_compact.h"
#include "backend_sd.h"

#if defined(ARDUINO_ARCH_CH32) || defined(ATMFX_DEVICE_CH32)
#include <Arduino.h>
#include <CHGfx.h>
#include <Fat.h>
#include <SdSpi.h>
#define ATMFX_SD_DEVICE 1
#else
#define ATMFX_SD_DEVICE 0
#endif

namespace {

struct sd_state {
	alignas(4) uint8_t cache[ATMFX_SD_BLOCK_SIZE];
	struct atmfx_sd_run runs[ATMFX_SD_MAX_RUNS];
	uint32_t size;
	uint32_t cache_block; /* 0xFFFFFFFF: no block resident */
	uint8_t magic;
	uint8_t n_runs;
	uint8_t ready; /* a volume mounted at the last atmfx_sd_init() */
	uint8_t valid; /* geometry attached */
	uint8_t error; /* sticky read failure */
};

sd_state g;

atmfx_sd_read_fn g_read;
atmfx_sd_open_fn g_open;

/* play_file's validation is non-destructive: the geometry of a playing stream
 * is copied here before a candidate is attached and restored when the
 * candidate is rejected. The 512 B cache is disposable (it is invalidated on
 * restore, so the next fetch re-reads the old block). */
struct atmfx_sd_run g_prev_runs[ATMFX_SD_MAX_RUNS];

uint32_t blocks_for(uint32_t size)
{
	return size / ATMFX_SD_BLOCK_SIZE + (size % ATMFX_SD_BLOCK_SIZE != 0 ? 1u : 0u);
}

bool zero_request(uint8_t *dst, uint8_t from, uint8_t n)
{
	for (uint8_t i = from; i < n; ++i) {
		dst[i] = 0;
	}
	return false;
}

} // namespace

extern "C" void atmfx_sd_set_read(atmfx_sd_read_fn fn) { g_read = fn; }

extern "C" void atmfx_sd_set_open(atmfx_sd_open_fn fn) { g_open = fn; }

extern "C" bool atmfx_sd_ready(void) { return g.ready != 0; }

extern "C" bool atmfx_sd_attach(uint32_t size, const struct atmfx_sd_run *runs, uint8_t nRuns)
{
	g.valid = 0;
	g.error = 0;
	g.magic = 0;
	g.size = size;
	g.n_runs = nRuns;
	g.cache_block = 0xFFFFFFFFu;

	if (size < 2 || nRuns == 0 || nRuns > ATMFX_SD_MAX_RUNS || runs == nullptr) {
		return false;
	}

	uint32_t blocks = 0;
	for (uint8_t i = 0; i < nRuns; ++i) {
		if (runs[i].blocks == 0) {
			return false;
		}
		g.runs[i] = runs[i];
		blocks += runs[i].blocks;
	}
	if (blocks < blocks_for(size)) {
		return false; /* the extents cannot hold the declared size */
	}

	g.valid = 1;
	return true;
}

extern "C" void atmfx_sd_fetch(uint32_t offset, uint8_t *dst, uint8_t n)
{
	for (uint8_t i = 0; i < n; ++i) {
		const uint32_t at = offset + i;
		if (!g.valid || at < offset || at >= g.size) {
			dst[i] = 0;
			continue;
		}

		const uint32_t block = at / ATMFX_SD_BLOCK_SIZE;
		if (block != g.cache_block) {
			if (g_read == nullptr || !g_read(block, g.cache)) {
				g.cache_block = 0xFFFFFFFFu;
				g.error = 1;
				(void)zero_request(dst, i, n);
				return;
			}
			g.cache_block = block;
		}
		dst[i] = g.cache[at % ATMFX_SD_BLOCK_SIZE];
	}
}

extern "C" uint8_t atmfx_sd_magic(void) { return g.magic; }

extern "C" bool atmfx_sd_error(void) { return g.error != 0; }

extern "C" void atmfx_sd_clear_error(void) { g.error = 0; }

extern "C" bool atmfx_play_file(const char *name)
{
	if (name == nullptr || g_open == nullptr || g_read == nullptr) {
		return false;
	}

	/* Keep the playing stream intact if this candidate is rejected. */
	const uint32_t prev_size = g.size;
	const uint8_t prev_n_runs = g.n_runs;
	const uint8_t prev_valid = g.valid;
	const uint8_t prev_magic = g.magic;
	const uint8_t prev_error = g.error;
	for (uint8_t i = 0; i < g.n_runs && i < ATMFX_SD_MAX_RUNS; ++i) {
		g_prev_runs[i] = g.runs[i];
	}

	uint32_t size = 0;
	struct atmfx_sd_run runs[ATMFX_SD_MAX_RUNS];
	uint8_t nRuns = 0;
	if (!g_open(name, &size, runs, &nRuns)) {
		return false; /* the geometry was not touched */
	}

	const auto restore = [&]() {
		g.size = prev_size;
		g.n_runs = prev_n_runs;
		g.valid = prev_valid;
		g.magic = prev_magic;
		g.error = prev_error;
		g.cache_block = 0xFFFFFFFFu;
		for (uint8_t i = 0; i < prev_n_runs && i < ATMFX_SD_MAX_RUNS; ++i) {
			g.runs[i] = g_prev_runs[i];
		}
	};

	if (!atmfx_sd_attach(size, runs, nRuns)) {
		restore();
		return false;
	}

	/* Validate the magic before arming, exactly like atmfx_play_flash(). A
	 * failed first block leaves the previous source and player untouched. */
	uint8_t magic = 0;
	atmfx_sd_fetch(0, &magic, 1);
	if (g.error || (magic != 0xC0 && magic != 0xC1)) {
		restore();
		return false;
	}
	g.magic = magic;

	atm_fx_compact_play(0, size, atmfx_sd_fetch);
	return atm_fx_compact_is_active() != 0;
}

#if ATMFX_SD_DEVICE

static_assert(sizeof(struct atmfx_sd_run) == sizeof(fat::Run), "fat::Run layout");
static_assert(offsetof(struct atmfx_sd_run, lba) == offsetof(fat::Run, lba), "fat::Run lba");
static_assert(offsetof(struct atmfx_sd_run, blocks) == offsetof(fat::Run, blocks),
              "fat::Run blocks");

namespace {

bool fat_read_block(uint32_t block, uint8_t *dst)
{
	if (!g.valid || g.n_runs == 0) {
		return false;
	}
	const fat::Run *runs = reinterpret_cast<const fat::Run *>(g.runs);
	return fat::read(runs, g.n_runs, block, dst);
}

/* "CHORD.BIN" / "chord.bin" -> the 11-character FAT short name. */
bool to_83(const char *name, char out[11])
{
	char base[8];
	char ext[3];
	uint8_t nb = 0, ne = 0;
	bool dot = false;

	for (const char *p = name; *p != '\0'; ++p) {
		char c = *p;
		if (c == '.') {
			if (dot) {
				return false;
			}
			dot = true;
			continue;
		}
		if (c >= 'a' && c <= 'z') {
			c = (char)(c - 'a' + 'A');
		}
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
		                c == '_';
		if (!ok) {
			return false;
		}
		if (!dot) {
			if (nb == sizeof(base)) {
				return false;
			}
			base[nb++] = c;
		} else {
			if (ne == sizeof(ext)) {
				return false;
			}
			ext[ne++] = c;
		}
	}
	if (nb == 0) {
		return false;
	}

	memset(out, ' ', 11);
	memcpy(out, base, nb);
	memcpy(out + 8, ext, ne);
	return true;
}

bool fat_open_83(const char *name, uint32_t *size, struct atmfx_sd_run *runs, uint8_t *nRuns)
{
	if (!g.ready) {
		return false;
	}

	char want[11];
	if (!to_83(name, want)) {
		return false;
	}

	uint8_t *buf = gfx_chunkScratch();
	fat::File dir;
	if (fat::folder(ATMFX_SD_FOLDER, dir, buf) != fat::OK) {
		return false;
	}

	fat::File f;
	char found[11];
	if (fat::match(dir, want, 0, f, found, buf) != fat::OK) {
		return false;
	}

	fat::Run *fruns = reinterpret_cast<fat::Run *>(runs);
	const int8_t n = fat::runs(f, fruns, ATMFX_SD_MAX_RUNS, buf);
	if (n <= 0) {
		return false;
	}
	*size = f.size;
	*nRuns = (uint8_t)n;
	return true;
}

} // namespace

extern "C" bool atmfx_sd_init(void)
{
	g.ready = 0;
	g.valid = 0;
	g.error = 0;
	g.magic = 0;
	g.size = 0;
	g.n_runs = 0;
	g.cache_block = 0xFFFFFFFFu;

	if (!sd::init()) {
		return false;
	}
	const int8_t mounted = fat::mount(gfx_chunkScratch());
	if (mounted != fat::OK) {
		return false;
	}

	atmfx_sd_set_read(fat_read_block);
	atmfx_sd_set_open(fat_open_83);
	g.ready = 1;
	return true;
}

#else /* host / no CHSd */

extern "C" bool atmfx_sd_init(void) { return false; }

#endif /* ATMFX_SD_DEVICE */
