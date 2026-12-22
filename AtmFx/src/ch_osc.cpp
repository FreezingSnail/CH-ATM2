/*
 * ch_osc.cpp - CH32X035 implementation of src/atmfx/osc_iface.h.
 *
 * The buzzer timer generates 48 kHz PWM. Every third update interrupt
 * mixes one 16 kHz sample, holding its duty for three carrier periods:
 *
 *   Rev1: TIM2 CH2 on PA1, TIM2_UP_IRQHandler       (PIN_BUZZER)
 *   Rev0: TIM1 CH2 on PB10 (TIM1 partial remap 1), TIM1_UP_IRQHandler
 *
 * PSC = 0 (48 MHz counts), ARR = 999 (1000 counts = 48 kHz), silence as the
 * centred duty 500. Register order, the forced-low channel before the pin's
 * alternate function and "MOE on, CC2E alone" follow the board package's
 * Audio.cpp, and the exact register tables are the wave 0/2 spike's
 * (docs/wave0-2-spike.md). No TIM3: the output timer's divided update interrupt is
 * the sample clock on both boards.
 *
 * PERIPH constraint: `periph=full` compiles the core's HardwareTimer.cpp,
 * which defines TIM1_UP_IRQHandler / TIM2_UP_IRQHandler itself and collides
 * with this file at link time. AtmFx therefore requires the default
 * `periph=game` menu (TIM_MODULE_ONLY). It does not use the core's timer API.
 *
 * Run/idle policy: osc_setup() starts the timer and its update interrupt and
 * they stay on for the lifetime of the sketch. A stopped or paused score is
 * silent because the mixer runs with vol 0 (duty 500, a centred square, no
 * DC), not because the sample clock stops: freezing the carrier at the last
 * played duty would leave an arbitrary DC level on the buzzer. The music
 * tick callback (osc_set_tick_callback) is the only part that comes and goes,
 * exactly as the portable core expects.
 *
 * The tick bookkeeping is bit-for-bit tst/stub_osc.c (wave 1 pins it): the
 * 8-sample prescaler starts reloaded, a slot with counter 0 fires on the
 * first boundary, and the preset is reloaded AFTER the callback returns, so
 * an in-stream SET_TEMPO applies to the interval that just started.
 */
#include <Arduino.h>

#include <string.h>

#include "atmfx/compat.h"
#include "atmfx/mixer.h"
#include "atmfx/osc_iface.h"

volatile uint16_t atmfx_accent_samples;
volatile uint16_t atmfx_accent_phase;
volatile uint8_t atmfx_accent_kind;

#if !defined(ARDUINO_ARCH_CH32)
#error "ch_osc.cpp is the CH32 device backend; host builds link tst/stub_osc.c"
#endif

namespace {

/* Three PWM cycles per sample, independent of timer repetition counter support. */
constexpr uint16_t PWM_PERIOD = (uint16_t)(48000000u / (3u * OSC_SAMPLERATE));
constexpr uint16_t PWM_TOP = (uint16_t)(PWM_PERIOD - 1u);
/* OSC_DC_OFFSET (512) through atmfx_pwm_duty(): the centred duty. */
constexpr uint16_t PWM_SILENCE = (uint16_t)((OSC_DC_OFFSET * PWM_PERIOD) >>
					    OSC_COMPARE_RESOLUTION_BITS);

static_assert(PWM_PERIOD == 1000, "48 kHz from 48 MHz is 1000 counts");
static_assert(PWM_SILENCE == 500, "silence is the centred half period");

/* CHCTLR1 for channel 2: OC2M = 100 (forced low) / 110 (PWM1), OC2PE set. */
constexpr uint16_t CH2_FORCED_LOW = 0x4800;
constexpr uint16_t CH2_PWM1 = 0x6800;

#if defined(ARDUINO_CHGAME_REV1)
#define ATMFX_BUZZ TIM2
#define ATMFX_BUZZ_IRQn TIM2_UP_IRQn
#else
#define ATMFX_BUZZ TIM1
#define ATMFX_BUZZ_IRQn TIM1_UP_IRQn
/* GPIOB CFGHR is write-only; the core keeps a shadow in the variant. */
extern "C" volatile uint32_t CFGHR_tmpB;
#endif

/* Tick slots. Volatile: the foreground writes them, the sample ISR reads
 * them, and with LTO the compiler must not cache either side. */
volatile uint8_t cb_counter[OSC_TICK_CALLBACK_COUNT];
volatile uint8_t cb_preset[OSC_TICK_CALLBACK_COUNT];
osc_tick_callback volatile cb_fn[OSC_TICK_CALLBACK_COUNT];
void *volatile cb_priv[OSC_TICK_CALLBACK_COUNT];

/* Samples left until the next music-tick boundary (16 kHz / 8 = 2 kHz). */
volatile uint8_t g_prescaler;

/* Timer + pin. Called once from osc_setup(); the timer then runs forever. */
void hw_init()
{
#if defined(ARDUINO_CHGAME_REV1)
	RCC->APB2PCENR |= RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOA;
	RCC->APB1PCENR |= RCC_APB1Periph_TIM2;
	/* The buzzer MOSFET is fed from VSYS: latch the pin low before its
	 * alternate function takes over, never high. */
	GPIOA->BCR = 1u << 1;
	AFIO->PCFR1 &= ~(7u << 18); /* TIM2 remap 000: CH2 on PA1 */
#else
	RCC->APB2PCENR |= RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOB |
			  RCC_APB2Periph_TIM1;
	GPIOB->BCR = 1u << 10; /* piezo pin low first */
	/* TIM1 partial remap 1: CH2 on PB10 (the buzzer), CH1 stays PB9 (the
	 * backlight, which this file never enables). */
	AFIO->PCFR1 = (AFIO->PCFR1 & ~(7u << 15)) | (1u << 15);
#endif

	ATMFX_BUZZ->CTLR1 = 0;
	ATMFX_BUZZ->CTLR2 = 0;
	ATMFX_BUZZ->SMCFGR = 0;
	ATMFX_BUZZ->DMAINTENR = 0;
	ATMFX_BUZZ->CCER = 0;
	ATMFX_BUZZ->CHCTLR1 = CH2_FORCED_LOW; /* low until the PWM mode is set */
	ATMFX_BUZZ->CHCTLR2 = 0;
	ATMFX_BUZZ->PSC = 0;      /* 48 MHz counts */
	ATMFX_BUZZ->RPTCR = 0;
	ATMFX_BUZZ->ATRLR = PWM_TOP;   /* 1000 counts per carrier cycle */
	ATMFX_BUZZ->CH2CVR = PWM_SILENCE;
	ATMFX_BUZZ->CNT = 0;
	ATMFX_BUZZ->BDTR = 0x8000; /* MOE only: no break, no dead time */
	ATMFX_BUZZ->CCER = 0x10;   /* CC2E alone */
	ATMFX_BUZZ->SWEVGR = 1;    /* load the preloads */
	ATMFX_BUZZ->INTFR = 0;

	/* The pin to the timer last, after its channel drives low. */
#if defined(ARDUINO_CHGAME_REV1)
	GPIOA->CFGLR = (GPIOA->CFGLR & ~(15u << 4)) | (11u << 4); /* PA1: AF PP */
#else
	{
		const uint32_t cfg = (CFGHR_tmpB & ~(15u << 8)) | (11u << 8);
		CFGHR_tmpB = cfg;
		GPIOB->CFGHR = cfg; /* PB10: AF push-pull */
	}
#endif

	ATMFX_BUZZ->CNT = PWM_TOP; /* PWM1 starts just before an update, low */
	ATMFX_BUZZ->CHCTLR1 = CH2_PWM1;
	ATMFX_BUZZ->DMAINTENR = 0x0001; /* interrupt on each PWM period */
	NVIC_SetPriority(ATMFX_BUZZ_IRQn, 0);
	NVIC_EnableIRQ(ATMFX_BUZZ_IRQn);
	ATMFX_BUZZ->CTLR1 = 0x81; /* ARPE + CEN */
}

/* One sample (62.5 us): mix, map to the 1000-count period, then run the
 * 2 kHz tick slots. The duty goes out first so the tick callback's work
 * lands inside the sample that just started, like the AVR ISR. */
inline void sample_tick()
{
	const uint16_t mix = atmfx_mix_sample(osc_params_array, osc_pha_acc_array);
	ATMFX_BUZZ->CH2CVR = atmfx_pwm_duty(mix, PWM_PERIOD);

	if (--g_prescaler != 0) {
		return;
	}
	g_prescaler = OSC_ISR_PRESCALER_DIV;

	for (uint8_t n = 0; n < OSC_TICK_CALLBACK_COUNT; ++n) {
		if (cb_counter[n] != 0) {
			cb_counter[n]--;
			continue;
		}
		const osc_tick_callback f = cb_fn[n];
		if (f) {
			f(n, cb_priv[n]);
		}
		/* Reload after the callback, so a rate change made inside it
		 * applies to the interval that just started (stub/upstream
		 * order, pinned by the wave 1 tempo test). */
		cb_counter[n] = cb_preset[n];
	}
}

} // namespace

/* The oscillator state the portable core and mixer.h share. The host stub
 * owns its copies; on the device this file does. */
struct osc_params osc_params_array[OSC_CH_COUNT];
uint16_t osc_pha_acc_array[OSC_CH_COUNT];

extern "C" void osc_reset(void)
{
	memset(osc_params_array, 0, sizeof(osc_params_array));
	memset(osc_pha_acc_array, 0, sizeof(osc_pha_acc_array));
	for (uint8_t n = 0; n < OSC_TICK_CALLBACK_COUNT; ++n) {
		cb_counter[n] = 0;
		cb_preset[n] = 0;
		cb_fn[n] = NULL;
		cb_priv[n] = NULL;
	}
	for (uint8_t n = 0; n < OSC_CH_COUNT; ++n) {
		osc_params_array[n].mod = 0x7F; /* 50% pulse width */
	}
	osc_params_array[OSC_CH_THREE].phase_increment = 0x0001; /* LFSR seed */
	g_prescaler = OSC_ISR_PRESCALER_DIV;

	/* Silence now, so a reset outside play cannot leave a stale duty. */
	ATMFX_BUZZ->CH2CVR = PWM_SILENCE;
}

extern "C" void osc_setup(void)
{
	hw_init();
	osc_reset();
}

extern "C" void osc_set_tick_rate(const uint8_t callback_idx,
				  const uint16_t rate_hz)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	/* rate 0 would divide by zero; clamp like atm_synth_set_tempo(). */
	const uint16_t rate = rate_hz == 0 ? 1 : rate_hz;
	/* Upstream formula, including its uint8_t truncation (rates below 8
	 * wrap; kept for parity with the AVR build). */
	cb_preset[callback_idx] =
		(uint8_t)(OSC_SAMPLERATE / OSC_ISR_PRESCALER_DIV / rate - 1);
}

extern "C" void osc_set_tick_callback(const uint8_t callback_idx,
				      const osc_tick_callback cb,
				      const void *priv)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	cb_fn[callback_idx] = cb;
	cb_priv[callback_idx] = (void *)priv;
	if (cb) {
		cb_counter[callback_idx] = 0; /* trigger on the next boundary */
	}
}

extern "C" void osc_get_tick_callback(const uint8_t callback_idx,
				      osc_tick_callback *cb, void **priv)
{
	if (callback_idx >= OSC_TICK_CALLBACK_COUNT) {
		return;
	}
	if (cb) {
		*cb = cb_fn[callback_idx];
	}
	if (priv) {
		*priv = cb_priv[callback_idx];
	}
}

#if defined(ARDUINO_CHGAME_REV1)
extern "C" void TIM2_UP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void TIM2_UP_IRQHandler(void)
#else
extern "C" void TIM1_UP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void TIM1_UP_IRQHandler(void)
#endif
{
	ATMFX_BUZZ->INTFR = 0;
	static uint8_t remaining;
	if (remaining) {
		--remaining;
		return;
	}
	remaining = 2;
	sample_tick();
}
