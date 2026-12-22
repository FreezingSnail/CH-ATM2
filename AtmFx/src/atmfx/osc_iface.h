/*
 * osc_iface.h - the portable seam the ported ATMlib2FX core needs from the
 * oscillator/device layer.
 *
 * Extracted from upstream src/osc.h (v1.2.4). The ported core
 * (atm_synth.c + the included cmd_parse.c / atm_fx_compact.c fragments) only
 * uses:
 *
 *   - struct osc_params, osc_params_array[]
 *   - OSC_CH_COUNT, OSC_CH_THREE, OSC_MOD_MAX, OSC_PHASE_INC_MAX
 *   - osc_setup()
 *   - osc_set_tick_rate(0, rate)
 *   - osc_set_tick_callback(0, cb, priv)
 *
 * osc_pha_acc_array[] and the remaining declarations belong to the mixer
 * (mixer.h) and to the device backend. They live here so the host stub, the
 * portable mixer and the future ch_osc.cpp all agree on one definition.
 *
 * The device layer implements this header (wave 3: src/ch_osc.cpp, CH32 PWM +
 * 16 kHz sample ISR). tst/stub_osc.c is the host implementation: pure
 * software, 16 kHz sample ticks, the AVR 8-sample prescaler and two tick
 * callback slots, bit-for-bit the upstream bookkeeping.
 *
 * No hardware headers: safe for host tests and for inclusion from C++.
 */
#ifndef ATMFX_OSC_IFACE_H
#define ATMFX_OSC_IFACE_H

#include <stdbool.h>
#include <stdint.h>

#define OSC_SAMPLERATE (16000)
#define OSC_MOD_MIN (0)
#define OSC_MOD_MAX (255)
/* The sample ISR fires at OSC_SAMPLERATE Hz and the tick handlers run once
 * every OSC_ISR_PRESCALER_DIV sample interrupts, so the fastest tick rate is
 * OSC_SAMPLERATE/OSC_ISR_PRESCALER_DIV = 2000 Hz (same on AVR and CH32). */
#define OSC_ISR_PRESCALER_DIV (8)
#define OSC_TICKRATE_MAX (OSC_SAMPLERATE / OSC_ISR_PRESCALER_DIV)
/* Oscillator period is 2**16, so the phase increment max is 0x3FFF. */
#define OSC_PHASE_INC_MAX (0x3FFF)
#define OSC_TICK_CALLBACK_COUNT (2)

/* Compile-time mixer gating, matching upstream osc.h. Every channel defaults
 * on; a channel compiled out no longer advances its phase accumulator or adds
 * to the mixer sum, while its command processing is unchanged. */
#ifndef ATM_HAS_OSC_CH0
#define ATM_HAS_OSC_CH0 (1)
#endif
#ifndef ATM_HAS_OSC_CH1
#define ATM_HAS_OSC_CH1 (1)
#endif
#ifndef ATM_HAS_OSC_CH2
#define ATM_HAS_OSC_CH2 (1)
#endif
#ifndef ATM_HAS_OSC_CH3
#define ATM_HAS_OSC_CH3 (1)
#endif
#ifndef ATM_HAS_NOISE
#define ATM_HAS_NOISE (1)
#endif

enum osc_channels_e {
	OSC_CH_ZERO = 0,
	OSC_CH_ONE,
	OSC_CH_TWO,
	OSC_CH_THREE,
	OSC_CH_COUNT,
};

struct osc_params {
	uint8_t mod;
	uint8_t vol;
	uint16_t phase_increment;
};

#ifdef __cplusplus
extern "C" {
#endif

extern struct osc_params osc_params_array[OSC_CH_COUNT];
extern uint16_t osc_pha_acc_array[OSC_CH_COUNT];

typedef void (*osc_tick_callback)(const uint8_t cb_index, void *priv);

/* Initialise the oscillator layer (reset state + device timer/PWM). */
void osc_setup(void);

/* Reset the portable oscillator state: params (mod = 0x7F, channel 3
 * phase_increment = 1, the LFSR seed), phase accumulators and both callback
 * slots. Upstream keeps this static inside osc.c; it is part of the seam here
 * so the host stub and ch_osc.cpp can share the reset contract. */
void osc_reset(void);

/* Set the tick rate (Hz) of one callback slot. Upstream formula:
 *   div   = OSC_SAMPLERATE/OSC_ISR_PRESCALER_DIV/rate_hz - 1    (uint8_t)
 *   actual = OSC_SAMPLERATE/OSC_ISR_PRESCALER_DIV/(div + 1), i.e. 2000/(div+1)
 * So rate 128 -> div 14 -> 133.3 Hz (15 prescaler windows of 8 samples =
 * 120 samples per tick), rate 255 -> div 6 -> 285.7 Hz (56 samples), rate
 * 8 -> div 249 -> 8 Hz (2000 samples). Rates below 8 are accepted for parity
 * only (the uint8_t divider wraps). */
void osc_set_tick_rate(const uint8_t callback_idx, const uint16_t rate_hz);
void osc_set_tick_callback(const uint8_t callback_idx, const osc_tick_callback cb, const void *priv);
void osc_get_tick_callback(const uint8_t callback_idx, osc_tick_callback *cb, void **priv);

#ifdef __cplusplus
}
#endif

#endif /* ATMFX_OSC_IFACE_H */
