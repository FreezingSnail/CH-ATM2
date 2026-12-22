/*
 * backend_flash.cpp - byte source + facade for a stream held in flash.
 *
 * flash_fetch() reads the stream descriptor. Every byte outside [0, len) is
 * returned as 0 (the same convention as the upstream host harness), so a
 * truncated or malformed stream can never read past the buffer.
 */
#include <stdint.h>

#include "atm_fx_compact.h"
#include "backend_flash.h"

namespace {

struct flash_stream {
	const uint8_t *base;
	uint32_t len;
};

flash_stream g_stream = {nullptr, 0};

void flash_fetch(uint32_t offset, uint8_t *dst, uint8_t n)
{
	for (uint8_t i = 0; i < n; ++i) {
		const uint32_t at = offset + i;
		if (g_stream.base == nullptr || at < offset || at >= g_stream.len) {
			dst[i] = 0;
		} else {
			dst[i] = g_stream.base[at];
		}
	}
}

} // namespace

extern "C" void atmfx_play_flash(const uint8_t *base, uint32_t len)
{
	atm_fx_compact_stop();

	g_stream.base = base;
	g_stream.len = (base != nullptr) ? len : 0;

	if (g_stream.base == nullptr || g_stream.len < 2) {
		return;
	}

	const uint8_t magic = base[0];
	if (magic != 0xC0 && magic != 0xC1) {
		return;
	}

	atm_fx_compact_play(0, g_stream.len, flash_fetch);
}

extern "C" void atmfx_stop(void)
{
	atm_fx_compact_stop();
}

extern "C" void atmfx_pause(void)
{
	atm_fx_compact_pause();
}

extern "C" void atmfx_resume(void)
{
	atm_fx_compact_resume();
}

extern "C" void atmfx_service(void)
{
	atm_fx_compact_service();
}

extern "C" uint8_t atmfx_is_active(void)
{
	return atm_fx_compact_is_active();
}

extern "C" uint8_t atmfx_is_paused(void)
{
	return atm_fx_compact_is_paused();
}
