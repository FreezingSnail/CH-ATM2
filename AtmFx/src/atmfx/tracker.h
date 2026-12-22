/* Included by atm_synth.c to share the command interpreter and effects.
 * ATMlib2 full scores store absolute little-endian offsets into flash. */
struct tracker_frame {
	uint16_t pc;
	uint8_t pattern, repeats;
};

struct tracker_voice {
	struct tracker_frame stack[3];
	uint8_t depth, loop;
};

static struct {
	const uint8_t *score;
	uint16_t len;
	uint8_t passes_left;
	struct tracker_voice voice[OSC_CH_COUNT];
} tracker;

static uint16_t pattern_offset(const uint8_t *score, uint8_t index)
{
	const uint8_t *p = score + 2 + 2 * index;
	return p[0] | ((uint16_t)p[1] << 8);
}

static struct tracker_frame start_pattern(uint8_t index, uint8_t repeats)
{
	return (struct tracker_frame){pattern_offset(tracker.score, index), index, repeats};
}

/* Bound the work even for recursive or delay-free input. */
static bool tracker_step(uint8_t n, uint8_t *budget)
{
	struct tracker_voice *v = &tracker.voice[n];
	struct atm_channel_state *ch = &channels[n];
	process_fx(n, &atmlib_state, ch);
	while (!ch->delay) {
		struct tracker_frame *f = &v->stack[v->depth];
		if (!*budget || f->pc >= tracker.len) return false;
		--*budget;
		const uint8_t *p = tracker.score + f->pc;
		uint8_t size = atm_fx_compact_cmd_bytes(*p);
		struct atm_cmd_data cmd = {0};
		if (size > sizeof cmd || size > tracker.len - f->pc) return false;
		memcpy(&cmd, p, size);
		f->pc += size;

		if (cmd.id == ATM_CMD_P_U16_DELAY) {
			/* Already encoded as ticks minus one. Avoid overflowing the
			 * 16-bit counter when a delay spans 65536 ticks. */
			ch->delay = ((uint16_t)cmd.params[0] << 8) | cmd.params[1];
			return true;
		} else if (cmd.id == ATM_CMD_P_CALL || cmd.id == ATM_CMD_P_CALL_REPEAT) {
			uint8_t target = cmd.params[0];
			if (target >= tracker.score[1] || v->depth + 1u >= ARRAY_SIZE(v->stack))
				return false;
			v->stack[++v->depth] = start_pattern(target, cmd.params[1]);
		} else if (cmd.id == ATM_CMD_P_SET_LOOP_PATTERN) {
			if (cmd.params[0] >= tracker.score[1]) return false;
			v->loop = cmd.params[0];
		} else if (cmd.id == ATM_CMD_I_PATTERN_END && v->depth) {
			if (f->repeats) {
				--f->repeats;
				f->pc = pattern_offset(tracker.score, f->pattern);
			} else {
				--v->depth;
			}
		} else {
			apply_cmd(n, &cmd, &atmlib_state, ch);
		}
	}
	--ch->delay;
	return true;
}

static void tracker_tick(uint8_t slot, void *priv)
{
	(void)priv;
	uint8_t budget = 64;
	/* A global loop restarts on the same tick, with no silent gap. */
	for (unsigned pass = 0; pass < 2; ++pass) {
		for (uint8_t n = 0; n < OSC_CH_COUNT; ++n) {
			if ((atmlib_state.channel_active_mute & (0x10u << n)) &&
			    !tracker_step(n, &budget)) goto invalid;
		}
		if (atmlib_state.channel_active_mute & 0xF0) {
			if (!atmlib_state.tick_rate) goto invalid;
			osc_set_tick_rate(slot, atmlib_state.tick_rate);
			return;
		}
		/* Stop before re-triggering the opening notes. The foreground can
		 * load the next score on its next frame, outside the timer ISR. */
		if (tracker.passes_left && --tracker.passes_left == 0) {
			atm_fx_compact_stop();
			return;
		}
		for (uint8_t n = 0; n < OSC_CH_COUNT; ++n) {
			struct tracker_voice *v = &tracker.voice[n];
			if (v->loop == 255) continue;
			v->stack[0] = start_pattern(v->loop, 0);
			channels[n].delay = 0;
			atmlib_state.channel_active_mute |= 0x10u << n;
		}
		if (!(atmlib_state.channel_active_mute & 0xF0)) {
			atm_fx_compact_stop();
			return;
		}
	}
invalid:
	atmlib_state.error = 1;
	atm_fx_compact_stop();
}

uint8_t atmfx_play_tracker_passes(const uint8_t *score, uint32_t len, uint8_t passes)
{
	atm_fx_compact_stop();
	music_refill = NULL;
	if (!score || len < 2 || len > UINT16_MAX || score[0] != ATM_SCORE_FMT_FULL || !score[1])
		return 0;
	unsigned header = 2 + 2 * score[1];
	unsigned data = header + 1 + OSC_CH_COUNT;
	if (len <= data || score[header] != OSC_CH_COUNT) return 0;
	for (unsigned i = 0; i < score[1]; ++i) {
		unsigned off = pattern_offset(score, i);
		if (off < data || off >= len) return 0;
	}
	tracker.score = score;
	tracker.len = len;
	tracker.passes_left = passes;
	for (unsigned n = 0; n < OSC_CH_COUNT; ++n) {
		uint8_t entry = score[header + 1 + n];
		if (entry >= score[1]) return 0;
		struct tracker_voice *v = &tracker.voice[n];
		v->depth = 0;
		v->loop = 255;
		v->stack[0] = start_pattern(entry, 0);
	}
	atm_fx_compact_channels_init();
	atmlib_state.channel_active_mute = 0xF0;
	atmlib_state.cue = 0;
	atmlib_state.tick_rate = 25;
	osc_set_tick_rate(0, atmlib_state.tick_rate);
	ATM_FX_COMPACT_ATOMIC {
		atmlib_state.error = 0;
		atmlib_state.active = 1;
		music_tick = tracker_tick;
		osc_set_tick_callback(0, music_tick, NULL);
	}
	return 1;
}

uint8_t atmfx_play_tracker(const uint8_t *score, uint32_t len)
{
	return atmfx_play_tracker_passes(score, len, 0);
}
