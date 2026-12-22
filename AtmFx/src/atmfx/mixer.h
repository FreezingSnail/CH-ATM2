/*
 * mixer.h - portable one-sample mixer math, extracted from the upstream
 * src/osc.c TIMER3 ISR (ATMlib2FX v1.2.4).
 *
 * The upstream ISR is hand-written AVR assembly; this header keeps the exact
 * arithmetic so host tests can prove it and the future CH32 ch_osc.cpp ISR can
 * use the same expression:
 *
 *   - channels 0..2 are square waves:
 *         phase accumulator += phase_increment        (16-bit, wraps)
 *         output = ((acc >> 8) < mod) ? +vol : -vol
 *   - channel 3 is LFSR noise:
 *         state <<= 1                                  (16-bit, wraps)
 *         new bit 0 = old bit 14 XOR old bit 13
 *         output = (new bit 15 == 0) ? +vol : -vol
 *     The state is osc_params_array[OSC_CH_THREE].phase_increment, exactly as
 *     upstream (a channel-3 note re-seeds it through the note table, which is
 *     what the upstream noise-retrigger effect relies on).
 *   - the output is DC_OFFSET + the four signed contributions, clamped to the
 *     PWM range [0, 2*DC_OFFSET).
 *
 * Upstream mixes the noise channel first, then channels 0..2; the order is
 * kept here (it only matters for the LFSR side effects).
 *
 * No hardware headers, so host tests and the device ISR both include it.
 */
#ifndef ATMFX_MIXER_H
#define ATMFX_MIXER_H

#include <stdint.h>

#include "osc_iface.h"

/* Upstream OSC_COMPARE_RESOLUTION_BITS/OSC_DC_OFFSET: a 10-bit PWM range with
 * 512 as silence. */
#define OSC_COMPARE_RESOLUTION_BITS (10)
#define OSC_DC_OFFSET (1u << (OSC_COMPARE_RESOLUTION_BITS - 1))
#define OSC_PWM_TOP (2u * OSC_DC_OFFSET - 1u)

/* Optional short accents, mixed without touching tracker voices. */
enum { ATMFX_ACCENT_CLICK, ATMFX_ACCENT_GEM, ATMFX_ACCENT_UNDO,
	ATMFX_ACCENT_WIN };
#ifdef __cplusplus
extern "C" {
#endif
extern volatile uint16_t atmfx_accent_samples;
extern volatile uint16_t atmfx_accent_phase;
extern volatile uint8_t atmfx_accent_kind;
#ifdef __cplusplus
}
#endif
static inline void atmfx_accent_start(uint8_t kind) {
	atmfx_accent_phase = 0;
	atmfx_accent_kind = kind;
	atmfx_accent_samples = kind == ATMFX_ACCENT_CLICK ? OSC_SAMPLERATE / 32 :
		kind == ATMFX_ACCENT_GEM ? OSC_SAMPLERATE / 20 : OSC_SAMPLERATE / 10;
}
static inline void atmfx_accent_stop(void) { atmfx_accent_samples = 0; }

/* Advance one square-wave channel and return its signed contribution. */
static inline int16_t atmfx_mix_square(const struct osc_params *params,
				       uint16_t *acc)
{
	*acc = (uint16_t)(*acc + params->phase_increment);
	return ((*acc >> 8) < params->mod) ? (int16_t)params->vol
					   : (int16_t)(-(int16_t)params->vol);
}

/* Advance the LFSR one step and return the signed noise contribution.
 * state is the live 16-bit LFSR; the caller stores it back. */
static inline int16_t atmfx_mix_noise(uint16_t *state, uint8_t vol)
{
	const uint16_t old = *state;
	/* shift-left; new LSB = old bit14 XOR old bit13 */
	const uint16_t next =
		(uint16_t)((uint16_t)(old << 1) |
			   (uint16_t)(((old >> 14) ^ (old >> 13)) & 1u));
	*state = next;
	return (next & 0x8000u) ? (int16_t)(-(int16_t)vol) : (int16_t)vol;
}

/* One mixed sample. `acc` is osc_pha_acc_array[]; `params` is
 * osc_params_array[]. Returns the PWM compare value 0..(2*DC_OFFSET-1). */
static inline uint16_t atmfx_mix_sample(struct osc_params *params, uint16_t *acc)
{
	int32_t sum = (int32_t)OSC_DC_OFFSET;

#if ATM_HAS_OSC_CH3 && ATM_HAS_NOISE
	sum += atmfx_mix_noise(&params[OSC_CH_THREE].phase_increment,
			       params[OSC_CH_THREE].vol);
#endif
#if ATM_HAS_OSC_CH0
	sum += atmfx_mix_square(&params[OSC_CH_ZERO], &acc[OSC_CH_ZERO]);
#endif
#if ATM_HAS_OSC_CH1
	sum += atmfx_mix_square(&params[OSC_CH_ONE], &acc[OSC_CH_ONE]);
#endif
#if ATM_HAS_OSC_CH2
	sum += atmfx_mix_square(&params[OSC_CH_TWO], &acc[OSC_CH_TWO]);
#endif
	if (atmfx_accent_samples) {
		const uint16_t phase = atmfx_accent_phase++;
		const uint16_t half_period = atmfx_accent_kind == ATMFX_ACCENT_CLICK ? 6 :
			atmfx_accent_kind == ATMFX_ACCENT_GEM ?
			(atmfx_accent_samples > OSC_SAMPLERATE / 40 ? 11 : 8) :
			atmfx_accent_kind == ATMFX_ACCENT_UNDO ?
			(atmfx_accent_samples > OSC_SAMPLERATE / 20 ? 9 : 12) :
			(atmfx_accent_samples > OSC_SAMPLERATE / 20 ? 12 : 9);
		sum += (phase / half_period) & 1u ? -30 : 30;
		--atmfx_accent_samples;
	}

	if (sum < 0) {
		sum = 0;
	} else if (sum > (int32_t)OSC_PWM_TOP) {
		sum = (int32_t)OSC_PWM_TOP;
	}
	return (uint16_t)sum;
}

/* Scale the unsigned 10-bit mix to ARR + 1 timer counts. At 48 kHz
 * the period is 1000 counts, so 512 maps to 500 (50% duty) and
 * 1023 maps to 999. Clamp out-of-range inputs to ARR. */
static inline uint16_t atmfx_pwm_duty(const uint16_t mix, const uint16_t period)
{
	const uint16_t top = (uint16_t)(period - 1u);
	const uint32_t duty = ((uint32_t)mix * (uint32_t)period) >>
			      OSC_COMPARE_RESOLUTION_BITS;
	return (uint16_t)(duty > top ? top : duty);
}

#endif /* ATMFX_MIXER_H */
