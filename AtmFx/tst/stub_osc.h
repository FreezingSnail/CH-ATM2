/*
 * stub_osc.h - test controls for the host oscillator stub (stub_osc.c).
 *
 * The stub implements osc_iface.h in pure software: an explicit sample-step
 * hook that models the 16 kHz sample ISR, the AVR 8-sample tick prescaler and
 * the two callback slots. It also records how many times each slot's callback
 * actually fired, which lets the tempo tests measure the exact tick cadence.
 */
#ifndef ATMFX_STUB_OSC_H
#define ATMFX_STUB_OSC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Advance the emulated sample ISR by `samples` sample periods (16 kHz). */
void osc_stub_step_samples(uint32_t samples);

/* Sample interrupts elapsed since the last osc_reset()/reset_counts(). */
uint32_t osc_stub_sample_count(void);

/* Callback fires in slot `idx` since the last reset. */
uint32_t osc_stub_tick_count(uint8_t idx);

/* Live state, for assertions (the stub owns the arrays). */
struct osc_params; /* from osc_iface.h when included */
struct osc_params *osc_stub_params(void);
uint16_t *osc_stub_phase_acc(void);

/* Clear the sample/fire counters only (callback and rate state kept). */
void osc_stub_reset_counts(void);

#ifdef __cplusplus
}
#endif

#endif /* ATMFX_STUB_OSC_H */
