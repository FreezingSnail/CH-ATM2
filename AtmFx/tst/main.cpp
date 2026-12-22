/*
 * main.cpp - permanent host tests for the AtmFx wave 1 core.
 *
 * Framework-free C++17 harness (see AGENTS.md: native tests, no scripting
 * language, no temp dirs). The ported core is C (gcc -std=c11); this file and
 * backend_flash.cpp are C++.
 *
 * Tests:
 *   a decode_basic    first record ground truth + finite completion
 *   b loop            pinned loop wrap, 2000 ticks, periodic state
 *   c pause_resume    live volumes muted/restored, position frozen
 *   d underrun        ring starvation freezes the tick, no error, service resumes
 *   e malformed       short/oversize/bitmap-0 rejection
 *   f mixer           DC offset, square threshold, clamp, LFSR golden signs
 *   g tempo           divider quantization + mid-stream SET_TEMPO tick
 *   h fetch_bounds    fetch past the stream returns 0, bad streams rejected
 *   i cue             SET_CUE latches then clears
 *   j stress_fixture  upstream stress stream plays clean (extra fixture smoke)
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "atm_fx_compact.h"
#include "AtmFx.h"
#include "atm_synth.h"
#include "backend_flash.h"
#include "backend_sd.h"
#include "mixer.h"
#include "stub_osc.h"

#include "fixtures/basic_stream_bin.h"
#include "fixtures/loop_stream_bin.h"
#include "fixtures/stress_stream_bin.h"

/* Defined in atm_synth.c (upstream keeps it file-global, not in the header).
 * Declared here only so the decoder test can read the channel note fields. */
extern "C" struct atm_channel_state channels[OSC_CH_COUNT];

namespace {

int g_checks = 0;
int g_failures = 0;
const char *g_test = "";

#define CHECK(cond)                                                            \
	do {                                                                   \
		++g_checks;                                                    \
		if (!(cond)) {                                                 \
			++g_failures;                                          \
			std::printf("  FAIL [%s] %s:%d: %s\n", g_test, __FILE__, \
				    __LINE__, #cond);                          \
		}                                                              \
	} while (0)

#define CHECK_EQ(actual, expected)                                             \
	do {                                                                   \
		++g_checks;                                                    \
		const long long a_ = (long long)(actual);                      \
		const long long e_ = (long long)(expected);                    \
		if (a_ != e_) {                                                \
			++g_failures;                                          \
			std::printf("  FAIL [%s] %s:%d: %s == %s (%lld != %lld)\n", \
				    g_test, __FILE__, __LINE__, #actual, #expected, \
				    a_, e_);                                   \
		}                                                              \
	} while (0)

/* Advance sample by sample until the music callback (slot 0) fires again.
 * Returns false if it never fires within 20000 samples (~10 s at a 5 Hz
 * tick), which means the player is unregistered (paused/stopped). */
bool next_music_tick()
{
	const uint32_t before = osc_stub_tick_count(0);
	for (int i = 0; i < 20000; ++i) {
		osc_stub_step_samples(1);
		if (osc_stub_tick_count(0) != before) {
			return true;
		}
	}
	return false;
}

/* Service the ring, then run exactly one music tick. */
void music_ticks_serviced(int n)
{
	for (int i = 0; i < n; ++i) {
		atmfx_service();
		(void)next_music_tick();
	}
}

/* Decoder state snapshot: everything the tick can move. */
struct DecoderSig {
	uint8_t head;
	uint8_t tail;
	uint8_t active;
	uint8_t paused;
	uint8_t error;
	uint8_t cam;          /* atmlib_state.channel_active_mute */
	uint16_t gap;
	uint32_t next_offset;

	bool operator==(const DecoderSig &o) const
	{
		return head == o.head && tail == o.tail && active == o.active &&
		       paused == o.paused && error == o.error && cam == o.cam &&
		       gap == o.gap && next_offset == o.next_offset;
	}
};

DecoderSig snapshot()
{
	DecoderSig s;
	s.head = atm_fx_compact_state.head;
	s.tail = atm_fx_compact_state.tail;
	s.active = atmlib_state.active;
	s.paused = atmlib_state.paused;
	s.error = atmlib_state.error;
	s.cam = atmlib_state.channel_active_mute;
	s.gap = atm_fx_compact_state.gap;
	s.next_offset = atm_fx_compact_state.next_offset;
	return s;
}

/* Full reset between tests: stop the player, restore oscillator defaults
 * (mod 0x7F, LFSR seed, callbacks cleared), clear channel/decoder leftovers. */
void reset_all()
{
	atm_fx_compact_stop();
	osc_reset();
	atmlib_state.error = 0;
	atmlib_state.tick_rate = 0;
	atmlib_state.channel_active_mute = 0;
	atmlib_state.cue = 0;
	std::memset(channels, 0, sizeof(struct atm_channel_state) * OSC_CH_COUNT);
}

/* ---- a: decode the basic fixture -------------------------------------- */

void test_decode_basic()
{
	reset_all();
	atmfx_play_flash(basic_stream_bin, basic_stream_bin_len);
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmlib_state.error, 0);

	/* First music tick: the 8-sample prescaler boundary after play(). */
	CHECK(next_music_tick());

	/* First record of fx/basic:
	 *   0x1B 0x00 0x0F
	 *   ch0: 07 72 32 74 50 76 7F 19   SET_TEMPO 50, VOL 80, MOD 127, NOTE 25
	 *   ch1: 05 74 50 76 7F 25         VOL 80, MOD 127, NOTE 37
	 *   ch2: 05 74 40 76 C8 0D         VOL 64, MOD 200, NOTE 13
	 *   ch3: 03 74 5A 0A               VOL 90, NOTE 10
	 */
	CHECK_EQ(atmlib_state.tick_rate, 50);

	CHECK_EQ(channels[0].note, 25);
	CHECK_EQ(channels[0].vol, 80);
	CHECK_EQ(channels[0].mod, 127);
	CHECK_EQ(channels[1].note, 37);
	CHECK_EQ(channels[1].vol, 80);
	CHECK_EQ(channels[1].mod, 127);
	CHECK_EQ(channels[2].note, 13);
	CHECK_EQ(channels[2].vol, 64);
	CHECK_EQ(channels[2].mod, 200);
	CHECK_EQ(channels[3].note, 10);
	CHECK_EQ(channels[3].vol, 90);

	/* Live oscillator params (read back through the stub seam). */
	const struct osc_params *live = osc_stub_params();
	CHECK_EQ(live[0].vol, 80);
	CHECK_EQ(live[0].mod, 127);
	CHECK_EQ(live[1].vol, 80);
	CHECK_EQ(live[1].mod, 127);
	CHECK_EQ(live[2].vol, 64);
	CHECK_EQ(live[2].mod, 200);
	CHECK_EQ(live[3].vol, 90);
	CHECK_EQ(live[3].mod, 127);

	/* Note -> phase increment goes through the ported noteTable. */
	CHECK_EQ(live[0].phase_increment, 1072); /* note 25 */
	CHECK_EQ(live[1].phase_increment, 2143); /* note 37 */
	CHECK_EQ(live[2].phase_increment, 536);  /* note 13 */
	CHECK_EQ(live[3].phase_increment, 451);  /* note 10 */

	/* Finite stream: run to completion with the foreground serviced. */
	for (int i = 0; i < 4000 && atmfx_is_active(); ++i) {
		music_ticks_serviced(1);
	}
	CHECK(atmfx_is_active() == 0);
	CHECK_EQ(atmlib_state.error, 0);
	CHECK_EQ(atmlib_state.channel_active_mute & 0x0F, 0);

	/* service() after the stream ended is a no-op. */
	const DecoderSig before = snapshot();
	atmfx_service();
	CHECK(before == snapshot());
}

/* ---- b: loop fixture -------------------------------------------------- */

void test_loop()
{
	reset_all();
	atmfx_play_flash(loop_stream_bin, loop_stream_bin_len);
	CHECK(atmfx_is_active() != 0);
	CHECK(atm_fx_compact_state.loopable != 0);
	CHECK_EQ(atm_fx_compact_state.loop_bytes, 22);

	int violations = 0;
	for (int i = 0; i < 2000; ++i) {
		music_ticks_serviced(1);
		if (!atmfx_is_active() || atmlib_state.error != 0) {
			++violations;
		}
	}
	CHECK_EQ(violations, 0);
	CHECK_EQ(atmlib_state.error, 0);

	/* Steady state of the pinned region. Record framing inside the region:
	 *   0x1B len 5, gap 0, bitmap 0x11  (ch0: ARPEGGIO_OFF, restart mask 1)
	 *   0x20 len 11, gap 1, bitmap 0x01 (ch0: SET_TEMPO 50, VOL 80, MOD 127, NOTE 25)
	 *   0x2B len 6, gap 1, bitmap 0x01  (ch0: SET_VOLUME 0)
	 * The gap of 0 on the first record means it is chained into the same tick
	 * as the next record, so the loop consumes two records per tick pair:
	 *   tick A: record 1 + record 2 (same tick), gap 0
	 *   tick B: record 3, gap 0, loop_remaining 0
	 *   tick C: wrap, record 1 + record 2, ...
	 * The decoder state therefore repeats with a 2-tick period. */
	CHECK(atm_fx_compact_state.loop_pinned != 0);
	CHECK_EQ(atm_fx_compact_state.next_offset,
		 atm_fx_compact_state.stream_end);

	DecoderSig s[7];
	for (int i = 0; i < 7; ++i) {
		music_ticks_serviced(1);
		s[i] = snapshot();
	}
	CHECK(s[0] == s[2]);
	CHECK(s[1] == s[3]);
	CHECK(s[2] == s[4]);
	CHECK(s[3] == s[5]);
	CHECK(s[4] == s[6]);
	CHECK(!(s[0] == s[1])); /* the two phases really differ */
}

/* ---- c: pause/resume -------------------------------------------------- */

void test_pause_resume()
{
	reset_all();
	atmfx_play_flash(basic_stream_bin, basic_stream_bin_len);
	for (int i = 0; i < 5; ++i) {
		CHECK(next_music_tick());
	}
	CHECK(atmfx_is_active() != 0);
	CHECK(atmfx_is_paused() == 0);

	uint8_t live_vol[OSC_CH_COUNT];
	for (uint8_t i = 0; i < OSC_CH_COUNT; ++i) {
		live_vol[i] = osc_params_array[i].vol;
	}
	const DecoderSig before_pause = snapshot();

	atmfx_pause();
	CHECK(atmfx_is_paused() != 0);
	CHECK(atmfx_is_active() != 0); /* a paused player is still active */
	for (uint8_t i = 0; i < OSC_CH_COUNT; ++i) {
		CHECK_EQ(osc_params_array[i].vol, 0);
	}

	/* Position and tick state are frozen: ten music periods change nothing
	 * (the callback is unregistered, so only the sample clock runs). */
	const DecoderSig paused = snapshot();
	osc_stub_step_samples(8 * 40 * 10);
	CHECK(paused == snapshot());

	atmfx_resume();
	CHECK(atmfx_is_paused() == 0);
	for (uint8_t i = 0; i < OSC_CH_COUNT; ++i) {
		CHECK_EQ(osc_params_array[i].vol, live_vol[i]);
	}

	/* ... and playback continues from the preserved position. */
	const DecoderSig resumed = snapshot();
	CHECK(next_music_tick());
	CHECK(!(resumed == snapshot()));
	CHECK_EQ(atmlib_state.error, 0);
	(void)before_pause;
}

/* ---- d: underrun ------------------------------------------------------ */

void test_underrun()
{
	reset_all();
	atmfx_play_flash(basic_stream_bin, basic_stream_bin_len);
	CHECK(atmfx_is_active() != 0);

	/* Never call service(): the ring drains, then the tick must freeze. */
	DecoderSig prev = snapshot();
	int stable = 0;
	for (int i = 0; i < 500 && stable < 4; ++i) {
		CHECK(next_music_tick());
		const DecoderSig now = snapshot();
		if (now == prev) {
			++stable;
		} else {
			stable = 0;
		}
		prev = now;
	}
	CHECK(stable >= 4);
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmlib_state.error, 0);

	const DecoderSig frozen = snapshot();
	const struct atm_synth_state synth0 = atmlib_state;
	struct osc_params osc0[OSC_CH_COUNT];
	uint16_t acc0[OSC_CH_COUNT];
	std::memcpy(osc0, osc_params_array, sizeof(osc0));
	std::memcpy(acc0, osc_pha_acc_array, sizeof(acc0));

	for (int i = 0; i < 10; ++i) {
		CHECK(next_music_tick());
	}
	CHECK(frozen == snapshot());
	CHECK(std::memcmp(&synth0, &atmlib_state, sizeof(synth0)) == 0);
	CHECK(std::memcmp(osc0, osc_params_array, sizeof(osc0)) == 0);
	CHECK(std::memcmp(acc0, osc_pha_acc_array, sizeof(acc0)) == 0);
	CHECK_EQ(atmlib_state.error, 0);

	/* A foreground service refills the ring and progression resumes. */
	const uint8_t tail_before = atm_fx_compact_state.tail;
	atmfx_service();
	CHECK(atm_fx_compact_state.tail != tail_before);

	const DecoderSig resumed = snapshot();
	CHECK(next_music_tick());
	CHECK(!(resumed == snapshot()));
	CHECK_EQ(atmlib_state.error, 0);
}

/* ---- e: malformed input ----------------------------------------------- */

void test_malformed()
{
	/* 1-byte stream: not even a magic byte, rejected up front. */
	static const uint8_t one_byte[1] = {0x00};
	reset_all();
	atmfx_play_flash(one_byte, 1);
	CHECK(atmfx_is_active() == 0);
	osc_stub_step_samples(400);
	CHECK(atmfx_is_active() == 0);

	/* Record length byte larger than the ring: error 2 (oversize). */
	static const uint8_t oversize[2] = {0xC0, 65};
	reset_all();
	atmfx_play_flash(oversize, 2);
	CHECK(atmfx_is_active() != 0);
	CHECK(next_music_tick());
	CHECK_EQ(atmlib_state.error, 2);
	CHECK(atmfx_is_active() == 0);

	/* Finite record with an empty channel bitmap: error 1 (malformed). */
	static const uint8_t zero_bitmap[6] = {0xC0, 5, 0, 0, 0, 0};
	reset_all();
	atmfx_play_flash(zero_bitmap, 6);
	CHECK(atmfx_is_active() != 0);
	CHECK(next_music_tick());
	CHECK_EQ(atmlib_state.error, 1);
	CHECK(atmfx_is_active() == 0);
}

/* ---- f: mixer math ---------------------------------------------------- */

void test_mixer()
{
	struct osc_params p[OSC_CH_COUNT];
	uint16_t acc[OSC_CH_COUNT];

	auto params_reset = [&]() {
		std::memset(p, 0, sizeof(p));
		std::memset(acc, 0, sizeof(acc));
		for (int i = 0; i < OSC_CH_COUNT; ++i) {
			p[i].mod = OSC_MOD_MAX;
		}
	};

	/* All volumes 0: the output is exactly the DC offset. */
	params_reset();
	atmfx_accent_stop();
	CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET);

	/* Accents mix independently of the tracker voices. */
	static const struct {
		uint8_t kind;
		uint16_t samples;
	} accents[] = {
		{ATMFX_ACCENT_CLICK, OSC_SAMPLERATE / 32},
		{ATMFX_ACCENT_GEM, OSC_SAMPLERATE / 20},
		{ATMFX_ACCENT_UNDO, OSC_SAMPLERATE / 10},
		{ATMFX_ACCENT_WIN, OSC_SAMPLERATE / 10},
	};
	for (const auto &a : accents) {
		params_reset();
		atmfx_accent_start(a.kind);
		CHECK_EQ(atmfx_accent_samples, a.samples);
		CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET + 30);
		for (uint16_t i = 1; i < a.samples; ++i) {
			const uint16_t out = atmfx_mix_sample(p, acc);
			CHECK(out == OSC_DC_OFFSET + 30 || out == OSC_DC_OFFSET - 30);
		}
		CHECK_EQ(atmfx_accent_samples, 0);
		CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET);
		CHECK_EQ(acc[0], 0);
	}

	/* Square wave: (acc >> 8) < mod selects +vol, else -vol. */
	params_reset();
	p[0].mod = 10;
	p[0].vol = 80;
	acc[0] = 0x0900; /* 9 < 10 */
	CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET + 80);

	params_reset();
	p[0].mod = 10;
	p[0].vol = 80;
	acc[0] = 0x0A00; /* 10 is not < 10 */
	CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET - 80);

	/* Phase accumulator arithmetic wraps at 16 bits. */
	params_reset();
	p[0].mod = 255;
	p[0].vol = 127;
	p[0].phase_increment = 0xFFFF;
	acc[0] = 0x0001;
	CHECK_EQ(atmfx_mix_sample(p, acc), OSC_DC_OFFSET + 127);
	CHECK_EQ(acc[0], 0);

	/* Four voices at volume 127, all positive: 512 + 4*127 = 1020. */
	params_reset();
	for (int i = 0; i < 3; ++i) {
		p[i].vol = 127;
	}
	p[3].vol = 127;
	p[3].phase_increment = 0x0001; /* next LFSR step has bit15 clear */
	CHECK_EQ(atmfx_mix_sample(p, acc), 1020);
	CHECK_EQ(p[3].phase_increment, 0x0002);

	/* Out-of-spec volumes still clamp to the PWM range [0, 1024). */
	params_reset();
	for (int i = 0; i < 4; ++i) {
		p[i].vol = 255;
	}
	p[3].phase_increment = 0x0001;
	CHECK_EQ(atmfx_mix_sample(p, acc), OSC_PWM_TOP);

	/* LFSR golden signs. Hand-computed once for seed 0x0001:
	 *   state s (16-bit); s <<= 1; new bit0 = old bit14 XOR old bit13;
	 *   output is -vol when the new bit15 is set, +vol otherwise.
	 *
	 *   step  old state  new bit0   new state  sign
	 *    1    0x0001     0          0x0002     +
	 *    2    0x0002     0          0x0004     +
	 *    3    0x0004     0          0x0008     +
	 *    4    0x0008     0          0x0010     +
	 *    5    0x0010     0          0x0020     +
	 *    6    0x0020     0          0x0040     +
	 *    7    0x0040     0          0x0080     +
	 *    8    0x0080     0          0x0100     +
	 *    9    0x0100     0          0x0200     +
	 *   10    0x0200     0          0x0400     +
	 *   11    0x0400     0          0x0800     +
	 *   12    0x0800     0          0x1000     +
	 *   13    0x1000     0          0x2000     +
	 *   14    0x2000     1          0x4001     +   (bit13 = 1, bit14 = 0)
	 *   15    0x4001     1          0x8003     -   (bit14 = 1)
	 *   16    0x8003     0          0x0006     +
	 */
	static const int golden[16] = {
		+1, +1, +1, +1, +1, +1, +1, +1,
		+1, +1, +1, +1, +1, +1, -1, +1,
	};
	static const uint16_t golden_state[16] = {
		0x0002, 0x0004, 0x0008, 0x0010, 0x0020, 0x0040, 0x0080, 0x0100,
		0x0200, 0x0400, 0x0800, 0x1000, 0x2000, 0x4001, 0x8003, 0x0006,
	};
	uint16_t state = 0x0001;
	for (int i = 0; i < 16; ++i) {
		params_reset();
		p[3].vol = 90;
		p[3].phase_increment = state;
		const uint16_t out = atmfx_mix_sample(p, acc);
		const int sign = (out > OSC_DC_OFFSET) ? +1 : -1;
		CHECK_EQ(sign, golden[i]);
		state = p[3].phase_increment;
		CHECK_EQ(state, golden_state[i]);
	}

	/* CH32 at 48 kHz. Adjacent 10-bit inputs can share a timer count. */
	CHECK_EQ(atmfx_pwm_duty(OSC_DC_OFFSET, 1000), 500);
	CHECK_EQ(atmfx_pwm_duty(0xFFFF, 1000), 999);
	for (uint16_t m = 0; m <= OSC_PWM_TOP; ++m) {
		CHECK_EQ(atmfx_pwm_duty(m, 1000), (m * 1000u) / 1024u);
	}

	/* Retain coverage of the original 3000-count period.
	 * duty = mix * 3000 / 1024 (silence 512 -> 1500, no offset term). */
	CHECK_EQ(atmfx_pwm_duty(0, 3000), 0);
	CHECK_EQ(atmfx_pwm_duty(OSC_DC_OFFSET, 3000), 1500); /* silence */
	CHECK_EQ(atmfx_pwm_duty(1, 3000), 2);
	CHECK_EQ(atmfx_pwm_duty(1020, 3000), 2988); /* loudest real chord */
	CHECK_EQ(atmfx_pwm_duty(OSC_PWM_TOP, 3000), 2997); /* truncated */
	CHECK_EQ(atmfx_pwm_duty(OSC_PWM_TOP + 1, 3000), 2999); /* = ARR */
	CHECK_EQ(atmfx_pwm_duty(0xFFFF, 3000), 2999);          /* guard */
	/* 2**10 compares span the period monotonically (no dead step). */
	for (uint16_t m = 1; m <= OSC_PWM_TOP; ++m) {
		CHECK(atmfx_pwm_duty((uint16_t)(m - 1), 3000) <=
		      atmfx_pwm_duty(m, 3000));
	}
}

/* ---- g: tempo quantization -------------------------------------------- */

int g_cb_fires = 0;

void counting_cb(const uint8_t, void *)
{
	++g_cb_fires;
}

void test_tempo()
{
	/* Plain callback cadence on the seam: 8 * (2000 / rate) samples. */
	reset_all();
	g_cb_fires = 0;
	osc_set_tick_rate(0, 128); /* 2000/128 = 15 -> 15*8 = 120 */
	osc_set_tick_callback(0, counting_cb, nullptr);
	osc_stub_step_samples(8);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(119);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(1);
	CHECK_EQ(g_cb_fires, 2);

	reset_all();
	g_cb_fires = 0;
	osc_set_tick_rate(0, 255); /* 2000/255 = 7 -> 56 */
	osc_set_tick_callback(0, counting_cb, nullptr);
	osc_stub_step_samples(8);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(55);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(1);
	CHECK_EQ(g_cb_fires, 2);

	reset_all();
	g_cb_fires = 0;
	osc_set_tick_rate(0, 8); /* 2000/8 = 250 -> 2000 */
	osc_set_tick_callback(0, counting_cb, nullptr);
	osc_stub_step_samples(8);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(1999);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(1);
	CHECK_EQ(g_cb_fires, 2);

	/* rate 0 is clamped to 1 (2000/1 = 2000 -> 1999, truncated to a uint8_t
	 * 207) instead of dividing by zero; ch_osc.cpp uses the same guard. */
	CHECK_EQ((uint8_t)(OSC_TICKRATE_MAX / 1 - 1), 207);
	reset_all();
	g_cb_fires = 0;
	osc_set_tick_rate(0, 0);
	osc_set_tick_callback(0, counting_cb, nullptr);
	osc_stub_step_samples(8);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(8 * 207);
	CHECK_EQ(g_cb_fires, 1);
	osc_stub_step_samples(8);
	CHECK_EQ(g_cb_fires, 2);

	/* SET_TEMPO in the stream applies to the interval that starts on the tick
	 * that ran the command (upstream reloads the preset after the callback). */
	static const uint8_t tempo_stream[] = {
		0xC0,
		0x06, 0x00, 0x01, 0x02, 0x72, 0x80, /* ch0: SET_TEMPO 128 */
		0x06, 0x00, 0x01, 0x02, 0x77, 0x05, /* ch0: SET_CUE 5 */
		0x00,                               /* END */
	};
	reset_all();
	atmfx_play_flash(tempo_stream, sizeof(tempo_stream));
	CHECK(atmfx_is_active() != 0);

	osc_stub_step_samples(8);
	CHECK_EQ(osc_stub_tick_count(0), 1);
	CHECK_EQ(atmlib_state.tick_rate, 128);

	osc_stub_step_samples(119);
	CHECK_EQ(osc_stub_tick_count(0), 1);
	CHECK_EQ(atm_synth_get_cue(), 0);

	osc_stub_step_samples(1);
	CHECK_EQ(osc_stub_tick_count(0), 2);
	CHECK_EQ(atm_synth_get_cue(), 5);
}

/* ---- h: fetch bounds -------------------------------------------------- */

void test_fetch_bounds()
{
	/* A complete one-record stream (magic + 6 bytes) followed by a canary
	 * byte that is outside the declared length. */
	uint8_t buf[8] = {0xC0, 0x06, 0x00, 0x01, 0x02, 0x77, 0x05, 0xAA};
	uint8_t out[4];

	reset_all();
	atmfx_play_flash(buf, 7);
	CHECK(atmfx_is_active() != 0);

	std::memset(out, 0xA5, sizeof(out));
	atm_fx_compact_fetch(7, out, 4); /* one past the end */
	CHECK_EQ(out[0], 0);
	CHECK_EQ(out[1], 0);
	CHECK_EQ(out[2], 0);
	CHECK_EQ(out[3], 0);

	std::memset(out, 0xA5, sizeof(out));
	atm_fx_compact_fetch(6, out, 2); /* last byte, then out of range */
	CHECK_EQ(out[0], 0x05);
	CHECK_EQ(out[1], 0);

	std::memset(out, 0xA5, sizeof(out));
	atm_fx_compact_fetch(0, out, 3);
	CHECK_EQ(out[0], 0xC0);
	CHECK_EQ(out[1], 0x06);
	CHECK_EQ(out[2], 0x00);

	atmfx_stop();
	CHECK(atmfx_is_active() == 0);

	/* Rejected up front, so no fetch can walk off the buffer. */
	reset_all();
	atmfx_play_flash(buf, 0);
	CHECK(atmfx_is_active() == 0);
	atmfx_play_flash(buf, 1);
	CHECK(atmfx_is_active() == 0);
	atmfx_play_flash(nullptr, 0);
	CHECK(atmfx_is_active() == 0);

	static const uint8_t no_magic[2] = {0x00, 0x01};
	atmfx_play_flash(no_magic, 2);
	CHECK(atmfx_is_active() == 0);
	osc_stub_step_samples(400);
	CHECK(atmfx_is_active() == 0);
}

/* ---- i: cue ----------------------------------------------------------- */

void test_cue()
{
	static const uint8_t cue_stream[] = {
		0xC0,
		0x06, 0x00, 0x01, 0x02, 0x77, 0x05, /* ch0: SET_CUE 5 */
		0x00,
	};
	reset_all();
	atmfx_play_flash(cue_stream, sizeof(cue_stream));
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atm_synth_get_cue(), 0); /* not applied before the first tick */

	CHECK(next_music_tick());
	CHECK_EQ(atm_synth_get_cue(), 5);
	CHECK_EQ(atm_synth_get_cue(), 0); /* read clears */
}

/* ---- j: extra fixture smoke ------------------------------------------- */

void test_stress_fixture()
{
	reset_all();
	atmfx_play_flash(stress_stream_bin, stress_stream_bin_len);
	CHECK(atmfx_is_active() != 0);

	int violations = 0;
	for (int i = 0; i < 2000; ++i) {
		music_ticks_serviced(1);
		if (atmlib_state.error != 0) {
			++violations;
		}
	}
	CHECK_EQ(violations, 0);
	CHECK_EQ(atmlib_state.error, 0);
}

/* ---- k/l/m: SD backend ------------------------------------------------ */

namespace sdtest {

constexpr uint32_t CARD_BLOCKS = 8;
uint8_t card[CARD_BLOCKS * ATMFX_SD_BLOCK_SIZE];
uint32_t reads[CARD_BLOCKS];
uint32_t fail_block = 0xFFFFFFFFu;
uint32_t file_size = 0;
uint32_t bad_size = 100;
bool open_ok = true;
bool corrupt_next = false;

bool read_block(uint32_t block, uint8_t *dst)
{
	if (block >= CARD_BLOCKS) {
		return false;
	}
	++reads[block];
	if (block == fail_block) {
		return false;
	}
	std::memcpy(dst, card + block * ATMFX_SD_BLOCK_SIZE, ATMFX_SD_BLOCK_SIZE);
	if (block == 0 && corrupt_next) {
		dst[0] = 0x42; /* a candidate file with no compact magic */
		corrupt_next = false;
	}
	return true;
}

bool open_file(const char *name, uint32_t *size, struct atmfx_sd_run *runs, uint8_t *nRuns)
{
	if (!open_ok) {
		return false;
	}
	const bool bad = name != nullptr && name[0] == 'B';
	const uint32_t sz = bad ? bad_size : file_size;
	if (bad) {
		corrupt_next = true;
	}
	runs[0].lba = 0;
	runs[0].blocks = (sz + ATMFX_SD_BLOCK_SIZE - 1) / ATMFX_SD_BLOCK_SIZE;
	*size = sz;
	*nRuns = 1;
	return true;
}

uint32_t total_reads()
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < CARD_BLOCKS; ++i) {
		n += reads[i];
	}
	return n;
}

void clear_reads() { std::memset(reads, 0, sizeof(reads)); }

uint8_t card_byte(uint32_t at) { return (uint8_t)(at * 37u + 11u); }

void reset(uint32_t size)
{
	std::memset(card, 0, sizeof(card));
	for (uint32_t i = 0; i < sizeof(card); ++i) {
		card[i] = card_byte(i);
	}
	std::memset(reads, 0, sizeof(reads));
	fail_block = 0xFFFFFFFFu;
	open_ok = true;
	corrupt_next = false;
	file_size = size;
	atmfx_sd_set_read(read_block);
	atmfx_sd_set_open(open_file);
}

} // namespace sdtest

/* Cache, block boundary, EOF and the block-read count. */
void test_sd_fetch()
{
	using namespace sdtest;
	const uint32_t size = 3 * ATMFX_SD_BLOCK_SIZE;
	reset(size);
	struct atmfx_sd_run run = {0, 3};
	CHECK(atmfx_sd_attach(size, &run, 1));
	CHECK(!atmfx_sd_error());

	uint8_t out[16];

	/* First fetch: block 0 is a miss. */
	atmfx_sd_fetch(0, out, 8);
	CHECK_EQ(total_reads(), 1);
	for (uint8_t i = 0; i < 8; ++i) {
		CHECK_EQ(out[i], card_byte(i));
	}

	/* Still block 0: cache hit, no second read. */
	atmfx_sd_fetch(8, out, 8);
	CHECK_EQ(total_reads(), 1);
	CHECK_EQ(out[0], card_byte(8));
	CHECK_EQ(out[7], card_byte(15));

	/* 16-byte fetch across the 512-byte boundary: 12 bytes from block 0,
	 * 4 from block 1. Exactly one new read. */
	atmfx_sd_fetch(500, out, 16);
	CHECK_EQ(total_reads(), 2);
	for (uint8_t i = 0; i < 12; ++i) {
		CHECK_EQ(out[i], card_byte(500 + i));
	}
	for (uint8_t i = 0; i < 4; ++i) {
		CHECK_EQ(out[12 + i], card_byte(512 + i));
	}

	/* Block 2, then an EOF request that starts in a cached block. */
	atmfx_sd_fetch(1024, out, 8);
	CHECK_EQ(total_reads(), 3);
	CHECK_EQ(out[0], card_byte(1024));

	std::memset(out, 0xA5, sizeof(out));
	atmfx_sd_fetch(size - 6, out, 8);
	CHECK_EQ(total_reads(), 3); /* block 2 is resident */
	for (uint8_t i = 0; i < 6; ++i) {
		CHECK_EQ(out[i], card_byte(size - 6 + i));
	}
	CHECK_EQ(out[6], 0);
	CHECK_EQ(out[7], 0);

	/* Fully past EOF: zero, no read. */
	std::memset(out, 0xA5, sizeof(out));
	atmfx_sd_fetch(size, out, 8);
	CHECK_EQ(total_reads(), 3);
	for (uint8_t i = 0; i < 8; ++i) {
		CHECK_EQ(out[i], 0);
	}

	/* Offset wrap cannot pass the bounds check. */
	std::memset(out, 0xA5, sizeof(out));
	atmfx_sd_fetch(0xFFFFFFFEu, out, 4);
	for (uint8_t i = 0; i < 4; ++i) {
		CHECK_EQ(out[i], 0);
	}

	/* Geometry rejections. */
	struct atmfx_sd_run short_run = {0, 1};
	CHECK(!atmfx_sd_attach(1, &run, 1));
	CHECK(!atmfx_sd_attach(0, &run, 1));
	CHECK(!atmfx_sd_attach(1024, &short_run, 1)); /* one block for 1024 B */
	CHECK(!atmfx_sd_attach(1024, nullptr, 1));
	CHECK(!atmfx_sd_attach(1024, &run, 0));
	CHECK(!atmfx_sd_attach(1024, &run, ATMFX_SD_MAX_RUNS + 1));
	struct atmfx_sd_run zero_run = {0, 0};
	CHECK(!atmfx_sd_attach(1024, &zero_run, 1));

	/* A read failure zero-fills the request and latches the error. */
	CHECK(atmfx_sd_attach(size, &run, 1));
	fail_block = 1;
	std::memset(out, 0xA5, sizeof(out));
	atmfx_sd_fetch(ATMFX_SD_BLOCK_SIZE, out, 4);
	CHECK(atmfx_sd_error());
	for (uint8_t i = 0; i < 4; ++i) {
		CHECK_EQ(out[i], 0);
	}
	fail_block = 0xFFFFFFFFu;
	atmfx_sd_clear_error();
	CHECK(!atmfx_sd_error());
	atmfx_sd_fetch(0, out, 4);
	CHECK_EQ(out[0], card_byte(0));
}

/* play_file error paths, and a failed SD play leaves a flash stream alone. */
void test_sd_play_errors()
{
	using namespace sdtest;

	reset(0);
	CHECK(!atmfx_play_file("EMPTY.BIN"));
	reset(1);
	CHECK(!atmfx_play_file("SHORT.BIN"));

	reset(100);
	card[0] = 0x42;
	CHECK(!atmfx_play_file("BAD.BIN"));
	CHECK(atmfx_is_active() == 0);

	reset(100);
	card[0] = 0xC0;
	fail_block = 0;
	CHECK(!atmfx_play_file("NOREAD.BIN"));
	CHECK(atmfx_is_active() == 0);
	/* The failure is the return value; a rejected candidate does not poison
	 * the active stream's sticky error state. */
	CHECK(!atmfx_sd_error());
	fail_block = 0xFFFFFFFFu;

	reset(100);
	card[0] = 0xC0;
	card[1] = 0x00; /* magic + END: a valid empty finite stream */
	CHECK(atmfx_play_file("OK.BIN"));
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmfx_sd_magic(), 0xC0);

	/* A flash play after a successful SD play takes the source back. */
	atmfx_play_flash(basic_stream_bin, basic_stream_bin_len);
	CHECK(atmfx_is_active() != 0);
	CHECK(next_music_tick());
	CHECK_EQ(channels[0].note, 25);
	CHECK_EQ(channels[0].vol, 80);
	CHECK_EQ(atmlib_state.error, 0);
	atmfx_stop();

	open_ok = false;
	CHECK(!atmfx_play_file("NONE.BIN"));
	open_ok = true;
	CHECK(!atmfx_play_file(nullptr));

	/* A rejected card file must not disturb the flash player or source. */
	reset_all();
	atmfx_play_flash(basic_stream_bin, basic_stream_bin_len);
	CHECK(atmfx_is_active() != 0);
	CHECK(next_music_tick());
	reset(100);
	card[0] = 0x42;
	CHECK(!atmfx_play_file("BAD.BIN"));
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmlib_state.error, 0);
	CHECK(next_music_tick());
	CHECK_EQ(atmlib_state.error, 0);
	atmfx_stop();

	/* A rejected candidate must not disturb a playing SD stream either: the
	 * geometry is restored and the cache is re-read on the next service. */
	reset(0);
	std::memcpy(card, basic_stream_bin, basic_stream_bin_len);
	file_size = basic_stream_bin_len;
	reset_all();
	CHECK(atmfx_play_file("GOOD.BIN"));
	CHECK(atmfx_is_active() != 0);
	CHECK(next_music_tick());
	CHECK_EQ(channels[0].note, 25);
	CHECK(!atmfx_play_file("BAD.BIN")); /* other file, corrupt first byte */
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmlib_state.error, 0);
	CHECK(next_music_tick());
	CHECK_EQ(atmlib_state.error, 0);
	atmfx_stop();
}

/* A 0xC1 stream larger than the ring: the streaming loop wraps from the end
 * of block 1 back into block 0, so the cache has to re-read an earlier block. */
void test_sd_loop_wrap()
{
	using namespace sdtest;
	const uint32_t records = 100;
	const uint32_t size = 4 + records * 6 + 1; /* 605: header, records, END */
	reset(size);
	card[0] = 0xC1;
	card[1] = 4; /* loop_start_rel = 4: region = 600 > ring 64 */
	card[2] = 0;
	card[3] = 0;
	uint32_t at = 4;
	for (uint32_t i = 0; i < records; ++i) {
		card[at + 0] = 6; /* len */
		card[at + 1] = 1; /* gap: one record per tick */
		card[at + 2] = 1; /* bitmap: ch0 */
		card[at + 3] = 2; /* group: two command bytes */
		card[at + 4] = 0x72; /* SET_TEMPO */
		card[at + 5] = 50;
		at += 6;
	}
	CHECK_EQ(at, size - 1);
	card[size - 1] = 0x00; /* END */

	reset_all();
	CHECK(atmfx_play_file("LOOP.BIN"));
	CHECK(atmfx_is_active() != 0);
	CHECK_EQ(atmfx_sd_magic(), 0xC1);
	clear_reads();

	uint32_t prev = atm_fx_compact_state.next_offset;
	bool wrapped = false;
	for (int i = 0; i < 600 && !wrapped; ++i) {
		music_ticks_serviced(1);
		const uint32_t now = atm_fx_compact_state.next_offset;
		if (now < prev) {
			wrapped = true;
		}
		prev = now;
		if (atmlib_state.error != 0) {
			break;
		}
	}
	CHECK(wrapped);
	CHECK_EQ(atmlib_state.error, 0);
	CHECK(atmfx_is_active() != 0);
	CHECK(reads[1] > 0); /* streamed past the first block */
	CHECK(reads[0] > 0); /* and re-read it at the wrap */
	CHECK_EQ(atmfx_sd_magic(), 0xC1);
	atmfx_stop();
}

void test_tracker()
{
	// Two voices share a nested phrase. Pattern 3 ends the other voices.
	static const uint8_t song[] = {
		3,4, 15,0, 21,0, 24,0, 31,0, 4, 0,0,3,3,
		ATM_CMD_M_SET_TEMPO(50), ATM_CMD_M_CALL_REPEAT(1,2), ATM_CMD_I_STOP,
		ATM_CMD_M_CALL(2), ATM_CMD_I_RETURN,
		ATM_CMD_M_SET_VOLUME(64), ATM_CMD_M_CUE(7), ATM_CMD_I_NOTE_C4,
		ATM_CMD_M_DELAY_TICKS(2), ATM_CMD_I_RETURN,
		ATM_CMD_I_STOP
	};
	CHECK(atmfx::playTracker(song, sizeof song));
	CHECK(next_music_tick());
	CHECK_EQ(atmlib_state.tick_rate, 50);
	CHECK_EQ(atmfx::cue(), 7);
	CHECK_EQ(channels[1].note, ATM_CMD_I_NOTE_C4);
	CHECK_EQ(atmfx::channelVolume(0), 64);
	CHECK_EQ(atmfx::channelVolume(2), 0);
	atmfx::pause();
	CHECK(atmfx::isPaused());
	CHECK_EQ(atmfx::channelVolume(0), 0);
	CHECK(!next_music_tick());
	atmfx::resume();
	CHECK_EQ(atmfx::channelVolume(0), 64);
	CHECK(next_music_tick());
	CHECK_EQ(atmfx::cue(), 0);
	CHECK(next_music_tick());
	CHECK_EQ(atmfx::cue(), 7);
	CHECK(next_music_tick());
	CHECK(atmfx::isActive());
	CHECK(next_music_tick());
	CHECK(!atmfx::isActive());
	CHECK_EQ(atmlib_state.error, 0);
	CHECK_EQ(atmfx::channelVolume(0), 0);

	struct Score {
		uint8_t fmt, count;
		uint16_t offsets[1];
		uint8_t voices, entries[4], pattern[6];
	};
	static const PROGMEM Score loop = {
		ATM_SCORE_FMT_FULL, 1, {offsetof(Score, pattern)}, 4, {0,0,0,0},
		{ATM_CMD_M_SET_LOOP_PATTERN(0), ATM_CMD_M_CUE(5),
		 ATM_CMD_M_DELAY_TICKS(1), ATM_CMD_I_STOP}
	};
	const auto reads = sdtest::total_reads();
	CHECK(atmfx::playTracker(&loop, sizeof loop));
	for (int i = 0; i < 20; ++i) {
		atmfx::service();
		CHECK(next_music_tick());
		CHECK_EQ(atmfx::cue(), 5);
	}
	CHECK_EQ(sdtest::total_reads(), reads);
	CHECK(atmfx::playFlash(basic_stream_bin, sizeof basic_stream_bin));
	CHECK(next_music_tick());
	CHECK_EQ(atmfx::channelVolume(0), 80);
	CHECK(atmfx::playTracker(&loop, sizeof loop));
	CHECK(next_music_tick());
	CHECK_EQ(atmfx::cue(), 5);
	atmfx::stop();
	CHECK(!next_music_tick());

	static const uint8_t long_delay[] = {
		3,1, 9,0, 4,0,0,0,0, ATM_CMD_P_U16_DELAY,255,255, ATM_CMD_I_STOP
	};
	CHECK(atmfx::playTracker(long_delay, sizeof long_delay));
	CHECK(next_music_tick());
	CHECK_EQ(channels[0].delay, 65535);
	CHECK(next_music_tick());
	CHECK_EQ(channels[0].delay, 65534);
	atmfx::stop();
}

void test_tracker_passes()
{
	struct Score {
		uint8_t fmt, count;
		uint16_t offsets[1];
		uint8_t voices, entries[4], pattern[6];
	};
	static const PROGMEM Score loop = {
		ATM_SCORE_FMT_FULL, 1, {offsetof(Score, pattern)}, 4, {0,0,0,0},
		{ATM_CMD_M_SET_LOOP_PATTERN(0), ATM_CMD_M_CUE(5),
		 ATM_CMD_M_DELAY_TICKS(1), ATM_CMD_I_STOP}
	};

	CHECK(atmfx::playTracker(&loop, sizeof loop, 1));
	CHECK(next_music_tick());
	CHECK(atmfx::isActive());
	CHECK_EQ(atmfx::cue(), 5);
	CHECK(next_music_tick());
	CHECK(!atmfx::isActive());

	CHECK(atmfx::playTracker(&loop, sizeof loop, 2));
	for (int i = 0; i < 2; ++i) {
		CHECK(next_music_tick());
		CHECK(atmfx::isActive());
		CHECK_EQ(atmfx::cue(), 5);
	}
	CHECK(next_music_tick());
	CHECK(!atmfx::isActive());

	CHECK(atmfx::playTracker(&loop, sizeof loop));
	for (int i = 0; i < 4; ++i) {
		CHECK(next_music_tick());
		CHECK(atmfx::isActive());
		CHECK_EQ(atmfx::cue(), 5);
	}
	atmfx::stop();
}

void test_tracker_errors()
{
	uint8_t song[] = {3,1, 9,0, 4,0,0,0,0, ATM_CMD_P_CALL,0};
	CHECK(!atmfx::playTracker(nullptr, sizeof song));
	for (unsigned len = 0; len <= 9; ++len)
		CHECK(!atmfx::playTracker(song, len));
	for (int pos : {0,1,2,4,8}) {
		const auto saved = song[pos];
		song[pos] = 255;
		CHECK(!atmfx::playTracker(song, sizeof song));
		CHECK(!atmfx::isActive());
		song[pos] = saved;
	}
	// Missing operand, recursive call, invalid target and oversized command.
	for (int i = 0; i < 4; ++i) {
		if (i == 2) song[10] = 1;
		if (i == 3) song[9] = 0xff;
		CHECK(atmfx::playTracker(song, sizeof song - (i == 0)));
		CHECK(next_music_tick());
		CHECK(!atmfx::isActive());
		CHECK_EQ(atmlib_state.error, 1);
	}
}

struct TestCase {
	const char *name;
	void (*fn)();
};

const TestCase kTests[] = {
	{"a_decode_basic", test_decode_basic},
	{"b_loop", test_loop},
	{"c_pause_resume", test_pause_resume},
	{"d_underrun", test_underrun},
	{"e_malformed", test_malformed},
	{"f_mixer", test_mixer},
	{"g_tempo", test_tempo},
	{"h_fetch_bounds", test_fetch_bounds},
	{"i_cue", test_cue},
	{"j_stress_fixture", test_stress_fixture},
	{"k_sd_fetch", test_sd_fetch},
	{"l_sd_play_errors", test_sd_play_errors},
	{"m_sd_loop_wrap", test_sd_loop_wrap},
	{"n_tracker", test_tracker},
	{"n_tracker_passes", test_tracker_passes},
	{"o_tracker_errors", test_tracker_errors},
};

} // namespace

int main()
{
	int passed = 0;
	for (const TestCase &t : kTests) {
		g_test = t.name;
		const int before = g_failures;
		t.fn();
		const bool ok = (g_failures == before);
		std::printf("%-20s %s\n", t.name, ok ? "PASS" : "FAIL");
		if (ok) {
			++passed;
		}
	}
	std::printf("\n%d/%d tests passed, %d checks, %d failures\n",
		    passed, (int)(sizeof(kTests) / sizeof(kTests[0])), g_checks,
		    g_failures);
	return g_failures == 0 ? 0 : 1;
}
