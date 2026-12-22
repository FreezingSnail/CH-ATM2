/*
 * stub_osc.c - host implementation of osc_iface.h.
 *
 * Mirrors the software-visible part of upstream src/osc.c exactly:
 *
 *   - osc_params_array / osc_pha_acc_array live here (the device layer owns
 *     the real ones in wave 3).
 *   - osc_reset() reproduces upstream osc_reset(): params cleared, mod = 0x7F
 *     (50% duty), channel 3 phase_increment = 1 (LFSR seed), callbacks cleared.
 *   - osc_set_tick_rate() uses the upstream divider formula
 *         div = OSC_SAMPLERATE/OSC_ISR_PRESCALER_DIV/rate_hz - 1
 *     stored in a uint8_t, so rate 255 -> 6, rate 8 -> 249.
 *   - osc_set_tick_callback() triggers the callback ASAP by zeroing the
 *     callback's prescaler counter (upstream behaviour), so the first tick
 *     lands on the first 8-sample prescaler boundary.
 *   - the sample ISR decrements the 8-sample prescaler counter every sample;
 *     each time it underflows, a tick-prescaler counter is decremented and the
 *     callback fires when that counter reaches zero, then reloads its preset.
 *
 * Boot-phase note: on AVR osc_int_count starts at 0 in .bss, so the very first
 * prescaler boundary can be up to 256 samples late. The stub models the
 * steady-state "already reloaded" phase (boundary every 8 samples from the
 * start) so the tests are deterministic; that is the phase every subsequent
 * boundary uses on hardware too.
 */
#include <string.h>

#include "osc_iface.h"
#include "stub_osc.h"

volatile uint16_t atmfx_accent_samples;
volatile uint16_t atmfx_accent_phase;
volatile uint8_t atmfx_accent_kind;

struct callback_info {
	uint8_t callback_prescaler_counter;
	uint8_t callback_prescaler_preset;
	osc_tick_callback cb;
	void *priv;
};

struct osc_params osc_params_array[OSC_CH_COUNT];
uint16_t osc_pha_acc_array[OSC_CH_COUNT];

static struct callback_info osc_cb[OSC_TICK_CALLBACK_COUNT];
static uint8_t osc_prescaler;       /* samples until the 2000 Hz boundary */
static uint32_t osc_sample_count;
static uint32_t osc_tick_count[OSC_TICK_CALLBACK_COUNT];

void osc_stub_reset_counts(void)
{
	osc_sample_count = 0;
	memset(osc_tick_count, 0, sizeof(osc_tick_count));
}

uint32_t osc_stub_sample_count(void)
{
	return osc_sample_count;
}

uint32_t osc_stub_tick_count(uint8_t idx)
{
	return idx < OSC_TICK_CALLBACK_COUNT ? osc_tick_count[idx] : 0;
}

struct osc_params *osc_stub_params(void)
{
	return osc_params_array;
}

uint16_t *osc_stub_phase_acc(void)
{
	return osc_pha_acc_array;
}

void osc_reset(void)
{
	memset(osc_params_array, 0, sizeof(osc_params_array));
	memset(osc_pha_acc_array, 0, sizeof(osc_pha_acc_array));
	memset(osc_cb, 0, sizeof(osc_cb));
	for (uint8_t i = 0; i < OSC_CH_COUNT; i++) {
		/* set modulation to 50% duty cycle */
		osc_params_array[i].mod = 0x7F;
	}
	osc_params_array[OSC_CH_THREE].phase_increment = 0x0001; /* Seed LFSR */
	osc_prescaler = OSC_ISR_PRESCALER_DIV;
	osc_stub_reset_counts();
}

void osc_setup(void)
{
	osc_reset();
}

void osc_set_tick_rate(const uint8_t callback_idx, const uint16_t rate_hz)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	/* Upstream divides by rate_hz, so 0 would trap. Wave 3 clamps 0 to 1 here
	 * and in ch_osc.cpp so the host stub and the device agree
	 * (atm_synth_set_tempo already clamps 0 to 1). Upstream's uint8_t
	 * truncation is kept: rates below 8 wrap. */
	const uint16_t rate = rate_hz == 0 ? 1 : rate_hz;
	const uint8_t div =
		(uint8_t)(OSC_SAMPLERATE / OSC_ISR_PRESCALER_DIV / rate - 1);
	osc_cb[callback_idx].callback_prescaler_preset = div;
}

void osc_set_tick_callback(const uint8_t callback_idx, const osc_tick_callback cb, const void *priv)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	osc_cb[callback_idx].cb = cb;
	osc_cb[callback_idx].priv = (void *)priv;
	if (cb) {
		/* trigger callback ASAP */
		osc_cb[callback_idx].callback_prescaler_counter = 0;
	}
}

void osc_get_tick_callback(const uint8_t callback_idx, osc_tick_callback *cb, void **priv)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	if (cb) {
		*cb = osc_cb[callback_idx].cb;
	}
	if (priv) {
		*priv = osc_cb[callback_idx].priv;
	}
}

void osc_stub_step_samples(uint32_t samples)
{
	while (samples--) {
		osc_sample_count++;
		if (--osc_prescaler != 0) {
			continue;
		}
		osc_prescaler = OSC_ISR_PRESCALER_DIV;

		for (uint8_t n = 0; n < OSC_TICK_CALLBACK_COUNT; n++) {
			struct callback_info *cbi = &osc_cb[n];
			if (cbi->callback_prescaler_counter != 0) {
				cbi->callback_prescaler_counter--;
				continue;
			}
			if (cbi->cb) {
				osc_tick_count[n]++;
				cbi->cb(n, cbi->priv);
			}
			/* Reload after the callback, so a rate change made inside it
			 * applies to the interval that just started (upstream order). */
			cbi->callback_prescaler_counter =
				cbi->callback_prescaler_preset;
		}
	}
}
