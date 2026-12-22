/*
 * atm_fx_compact.c - compact directly-consumed FX music stream.
 * Pause/replacement semantics and global-loop support are included.
 *
 * This file is #included by src/atm_synth.c (after the static effect/command
 * helpers and after src/cmd_parse.c) so it can reuse process_fx(), apply_cmd()
 * and the shared channel/oscillator arrays.
 * The whole body is guarded so a standalone compile (arduino-cli compiles every
 * .c in src/) produces nothing, exactly like src/cmd_parse.c.
 *
 * Record framing (research/fx/fx-architecture-decision.md):
 *   0xC0 magic, then  <len> <gap> <bitmap> <per-channel len+cmds>  ... 0x00 END
 * See src/atm_fx_compact.h and docs/fx/integration.md.
 */
#ifdef ATM_FX_COMPACT_IMPL

#define ATM_FX_COMPACT_MASK (ATM_FX_COMPACT_RING - 1)

#if ATM_FX_COMPACT_LOOP && ATM_FX_COMPACT_LOOP_STREAMING
/* Compile-time-folded predicate: true only in a streaming-enabled loop build. */
#define ATM_FX_COMPACT_STREAMING (atm_fx_compact_state.loop_streaming)
#else
#define ATM_FX_COMPACT_STREAMING (0)
#endif

/* Replacement/pause critical sections. The timer consumer and the foreground
 * control API share the ring descriptor; the control API runs its mutation
 * between complete ticks. ATM_FX_COMPACT_ATOMIC is provided by compat.h: a
 * single-statement no-op on the single-threaded host build (the trace
 * harnesses) and an mstatus save/restore on the CH32 device build. */

struct atm_fx_compact_state atm_fx_compact_state;
/* Remember the selected decoder while pause unregisters its callback. */
static osc_tick_callback music_tick;
/* Only the selected play entry point references its decoder and storage.
 * The common controls must not retain the ring, reader or SD cache. */
static void (*music_refill)(void);
static atmfx_reader compact_reader;

void atm_fx_compact_fetch(uint32_t offset, uint8_t *dst, uint8_t n)
{
	if (compact_reader) compact_reader(offset, dst, n);
	else memset(dst, 0, n);
}

/* Byte length of one command, matching the original encoding. */
static uint8_t atm_fx_compact_cmd_bytes(const uint8_t id)
{
	if (id < ATM_CMD_BLK_DELAY)       return 1;
	if (id < ATM_CMD_BLK_IMMEDIATE)   return 1;
	if (id < ATM_CMD_BLK_1_PARAMETER) return 1;
	if (id < ATM_CMD_BLK_N_PARAMETER) return 2;
	return (uint8_t)(1 + (((id >> 4) & 0x07) + 1));
}

static void atm_fx_compact_channels_init(void)
{
	for (uint8_t n = 0; n < OSC_CH_COUNT; n++) {
		struct atm_channel_state *ch = &channels[n];
		memset(ch, 0, sizeof(*ch));
#if ATM_HAS_FX_NOTE_RETRIG
		ch->arpCount = 0x80;
#endif
		ch->mod = 0x7F;
		ch->dst_osc_params = &osc_params_array[n];
	}
}

/* Read one byte from the pinned record, offset from the consumer head. */
static inline __attribute__((always_inline)) uint8_t
atm_fx_compact_read(const uint8_t off)
{
	return atm_fx_compact_state.buf[
		(uint8_t)(atm_fx_compact_state.head + off) & ATM_FX_COMPACT_MASK];
}

/* One tick with no commands: effects advance, no delays to count down. */
static void atm_fx_compact_run_effects(void)
{
	for (uint8_t ch_index = 0; ch_index < OSC_CH_COUNT; ch_index++) {
		process_fx(ch_index, &atmlib_state, &channels[ch_index]);
	}
	osc_set_tick_rate(0, atmlib_state.tick_rate);
}

/* Walk the pinned record from the current head. When apply == 0 this only
 * preflights structure (no effect/command/oscillator mutation); when apply != 0
 * it runs effects and commands in the original channel order. Returns the
 * record length, or a negative error code. */
static int16_t atm_fx_compact_walk(const uint8_t apply, uint16_t *gap_out,
				   uint8_t *restart_out)
{
	const uint8_t len = atm_fx_compact_read(0);
	uint8_t pos = 1;
	uint16_t gap;

	const uint8_t b0 = atm_fx_compact_read(pos++);
	if (b0 < 0x80) {
		gap = b0;
	} else if (b0 != 0xFF) {
		gap = (uint16_t)(((uint16_t)(b0 & 0x7F) << 8) |
			atm_fx_compact_read(pos++));
	} else {
		gap = (uint16_t)(((uint16_t)atm_fx_compact_read(pos) << 8) |
			atm_fx_compact_read((uint8_t)(pos + 1)));
		pos = (uint8_t)(pos + 2);
	}
	if (pos >= len) return -1;

	const uint8_t raw = atm_fx_compact_read(pos++);
	const uint8_t bitmap = raw & 0x0F;
	if (restart_out) *restart_out = (uint8_t)(raw >> 4);
	if (raw & 0xF0) {
#if ATM_FX_COMPACT_LOOP
		/* Loop streams use bits 4..7 as the all-stopped restart mask. */
		if (!atm_fx_compact_state.loopable) return -1;
#else
		return -1;
#endif
	}
	if (bitmap == 0) {
#if ATM_FX_COMPACT_LOOP
		/* Loop streams may carry an effect-only pass (no groups): its
		 * per-channel process_fx above is the original's extra pass. */
		if (!atm_fx_compact_state.loopable) return -1;
#else
		return -1;
#endif
	}

	for (uint8_t ch_index = 0; ch_index < OSC_CH_COUNT; ch_index++) {
		struct atm_channel_state *ch = &channels[ch_index];

		if (apply) {
			process_fx(ch_index, &atmlib_state, ch);
		}

		if (bitmap & (1u << ch_index)) {
			if (pos >= len) return -1;
			const uint8_t glen = atm_fx_compact_read(pos++);
			if (glen == 0) return -1;
			const uint8_t end = (uint8_t)(pos + glen);
			if (end > len || end < pos) return -1;
			while (pos < end) {
				const uint8_t id = atm_fx_compact_read(pos);
				const uint8_t sz = atm_fx_compact_cmd_bytes(id);
				if ((uint8_t)(pos + sz) > end ||
				    (uint8_t)(pos + sz) < pos) {
					return -1;
				}
				if (apply) {
					struct atm_cmd_data cmd;
					cmd.id = id;
					cmd.params[0] = sz > 1 ? atm_fx_compact_read((uint8_t)(pos + 1)) : 0;
					cmd.params[1] = sz > 2 ? atm_fx_compact_read((uint8_t)(pos + 2)) : 0;
					cmd.params[2] = sz > 3 ? atm_fx_compact_read((uint8_t)(pos + 3)) : 0;
					apply_cmd(ch_index, &cmd, &atmlib_state, ch);
				}
				pos = (uint8_t)(pos + sz);
			}
		}

		if (apply) {
			osc_set_tick_rate(0, atmlib_state.tick_rate);
		}
	}

	if (pos != len) return -1;
	if (gap_out) *gap_out = gap;
	return (int16_t)len;
}

/* Refill the ring as far as the stream allows, directly into the ring. The
 * producer is foreground only; the timer never calls this. */
static void atm_fx_compact_fill(void)
{
	for (;;) {
		const uint8_t used = (uint8_t)(
			atm_fx_compact_state.tail - atm_fx_compact_state.head);
		const uint8_t space = (uint8_t)(ATM_FX_COMPACT_RING - used);
		if (space == 0) {
			break;
		}
#if ATM_FX_COMPACT_LOOP
		if (ATM_FX_COMPACT_STREAMING &&
		    atm_fx_compact_state.next_offset >=
				atm_fx_compact_state.stream_end - 1) {
			/* Streaming loop (region larger than the ring): the END
			 * byte is the loop boundary and is consumed here, in the
			 * foreground, so the timer only ever sees loop records.
			 * Re-point the producer at the loop start and keep
			 * fetching; the ring write order is unchanged, so the
			 * consumer sees the same record sequence as the pinned
			 * wrap (the restart pass stays in its original tick). */
			atm_fx_compact_state.next_offset =
				atm_fx_compact_state.loop_start;
		}
#endif
		if (atm_fx_compact_state.next_offset >= atm_fx_compact_state.stream_end) {
			break;
		}

		const uint8_t off =
			(uint8_t)(atm_fx_compact_state.tail & ATM_FX_COMPACT_MASK);
		uint8_t n = (uint8_t)(ATM_FX_COMPACT_RING - off);
		if (n > space) {
			n = space;
		}
		if (n > ATM_FX_COMPACT_CHUNK) {
			n = ATM_FX_COMPACT_CHUNK;
		}
		uint32_t rem;
#if ATM_FX_COMPACT_LOOP
		if (ATM_FX_COMPACT_STREAMING) {
			/* Never fetch the trailing END byte into the ring. */
			rem = (atm_fx_compact_state.stream_end - 1) -
				atm_fx_compact_state.next_offset;
		} else
#endif
		{
			rem = atm_fx_compact_state.stream_end -
				atm_fx_compact_state.next_offset;
		}
		if ((uint32_t)n > rem) {
			n = (uint8_t)rem;
		}
		if (n == 0) {
			break;
		}

		atm_fx_compact_fetch(atm_fx_compact_state.next_offset,
			&atm_fx_compact_state.buf[off], n);

		/* Publish: the buffer writes must be visible before tail advances. */
		__asm__ __volatile__("" ::: "memory");
		atm_fx_compact_state.tail =
			(uint8_t)(atm_fx_compact_state.tail + n);
		atm_fx_compact_state.next_offset += n;
	}
}

static void atm_fx_compact_tick_handler(uint8_t cb_index, void *priv)
{
	(void)cb_index;
	(void)priv;

#if ATM_FX_COMPACT_DIAG
	if (atm_fx_compact_state.service_gap != 0xFFFF) {
		atm_fx_compact_state.service_gap++;
	}
	if (atm_fx_compact_state.service_gap > atm_fx_compact_state.max_service_gap) {
		atm_fx_compact_state.max_service_gap = atm_fx_compact_state.service_gap;
	}
	if (atm_fx_compact_state.ticks != 0xFFFF) {
		atm_fx_compact_state.ticks++;
	}
#endif

	if (!atmlib_state.active) {
		osc_set_tick_callback(0, NULL, NULL);
		return;
	}
	if (atmlib_state.paused) {
		/* Position/live state must not advance while paused. */
		return;
	}

	const uint16_t gap = atm_fx_compact_state.gap;

	if (gap != 0) {
		atm_fx_compact_state.gap = (uint16_t)(gap - 1);
		atm_fx_compact_run_effects();
		return;
	}

	/* Pass tick. Multiple records may share one tick (loop-mode extra
	 * passes, signalled by a gap field of 0); chain them here. */
#if ATM_FX_COMPACT_LOOP
	/* A valid loop region always contains a record with a non-zero gap,
	 * so a same-tick chain wraps the region at most once. A second wrap
	 * could never yield a tick: bound and reject it so crafted bytes
	 * cannot hang the device. */
	uint8_t wraps = 0;
#endif
	for (;;) {
#if ATM_FX_COMPACT_LOOP
		if (atm_fx_compact_state.loopable &&
		    atm_fx_compact_state.loop_pinned &&
		    atm_fx_compact_state.loop_remaining == 0) {
			/* loop region fully consumed: wrap in the same tick */
			if (wraps++ != 0) {
				atmlib_state.error = 1;
				atm_fx_compact_stop();
				return;
			}
			atm_fx_compact_state.head = atm_fx_compact_state.loop_base;
			atm_fx_compact_state.loop_remaining =
				atm_fx_compact_state.loop_bytes;
		}
		if (atm_fx_compact_state.loopable &&
		    !atm_fx_compact_state.loop_pinned &&
		    !ATM_FX_COMPACT_STREAMING &&
		    atm_fx_compact_state.head_offset ==
				atm_fx_compact_state.loop_start) {
			/* Whole loop region is resident. Pin it: stop fetching
			 * and replay it in place, so the wrap costs no
			 * foreground read and cannot underrun. */
			atm_fx_compact_state.loop_base =
				atm_fx_compact_state.head;
			atm_fx_compact_state.loop_remaining =
				atm_fx_compact_state.loop_bytes;
			atm_fx_compact_state.loop_pinned = 1;
			atm_fx_compact_state.next_offset =
				atm_fx_compact_state.stream_end;
		}
#endif
		const uint8_t avail = (uint8_t)(
			atm_fx_compact_state.tail - atm_fx_compact_state.head);

		if (avail < 1) {
#if ATM_FX_COMPACT_DIAG
			atm_fx_compact_state.underruns++;
#endif
			return; /* freeze: no effect or tick state advances */
		}

		const uint8_t rec_len = atm_fx_compact_read(0);

		if (rec_len == 0) {
#if ATM_FX_COMPACT_LOOP
			if (atm_fx_compact_state.loopable &&
			    !ATM_FX_COMPACT_STREAMING) {
				/* END is the loop boundary: replay the loop
				 * region in this same tick. */
				if (wraps++ != 0) {
					atmlib_state.error = 1;
					atm_fx_compact_stop();
					return;
				}
				atm_fx_compact_state.head =
					atm_fx_compact_state.loop_base;
				atm_fx_compact_state.loop_remaining =
					atm_fx_compact_state.loop_bytes;
				continue;
			}
			if (atm_fx_compact_state.loopable &&
			    ATM_FX_COMPACT_STREAMING) {
				/* Streaming loops swallow END in the foreground
				 * producer; END reaching the timer is malformed
				 * (never a silent wrap to a stale ring base). */
				atmlib_state.error = 1;
				atm_fx_compact_stop();
				return;
			}
#endif
			/* END: finite completion. */
			atm_fx_compact_stop();
#if ATM_FX_COMPACT_DIAG
			atm_fx_compact_state.stop_tick =
				atm_fx_compact_state.ticks;
#endif
			return;
		}
		{
			uint8_t min_len = 5;
#if ATM_FX_COMPACT_LOOP
			if (atm_fx_compact_state.loopable) min_len = 3;
#endif
			if (rec_len < min_len || rec_len > ATM_FX_COMPACT_RING) {
				atmlib_state.error = 2; /* oversize */
				atm_fx_compact_stop();
				return;
			}
		}
		if (avail < rec_len) {
#if ATM_FX_COMPACT_DIAG
			atm_fx_compact_state.underruns++;
#endif
			return; /* freeze: whole record is not yet resident */
		}

		if (atm_fx_compact_walk(0, NULL, NULL) != (int16_t)rec_len) {
			atmlib_state.error = 1; /* malformed */
			atm_fx_compact_stop();
			return;
		}

		uint16_t next_gap = 0;
		uint8_t restart_mask = 0;
		(void)atm_fx_compact_walk(1, &next_gap, &restart_mask);

		/* Publish consumption of the pinned record. */
		atm_fx_compact_state.head =
			(uint8_t)(atm_fx_compact_state.head + rec_len);

#if ATM_FX_COMPACT_LOOP
		if (atm_fx_compact_state.loopable) {
			atm_fx_compact_state.head_offset += rec_len;
			if (atm_fx_compact_state.loop_pinned) {
				atm_fx_compact_state.loop_remaining =
					(uint16_t)(atm_fx_compact_state.loop_remaining -
						   rec_len);
			}
			if (restart_mask) {
				/* This was the original engine's all-stopped
				 * pass: re-arm its looping channels in this
				 * same tick, before the restart pass that
				 * follows. */
				atmlib_state.channel_active_mute =
					(uint8_t)((atmlib_state.channel_active_mute & 0x0F) |
					(uint8_t)(restart_mask << OSC_CH_COUNT));
			}
		}
#endif

#if ATM_FX_COMPACT_DIAG
		if (rec_len > atm_fx_compact_state.max_record) {
			atm_fx_compact_state.max_record = rec_len;
		}
		{
			const uint16_t w = (uint16_t)atm_fx_compact_state.window +
					   rec_len;
			atm_fx_compact_state.window =
				w > 0xFF ? 0xFF : (uint8_t)w;
		}
		if (atm_fx_compact_state.window >
		    atm_fx_compact_state.max_window) {
			atm_fx_compact_state.max_window =
				atm_fx_compact_state.window;
		}
#endif

#if ATM_FX_COMPACT_LOOP
		if (atm_fx_compact_state.loopable) {
			if (next_gap == 0) {
				continue; /* extra pass at the same tick */
			}
			atm_fx_compact_state.gap = (uint16_t)(next_gap - 1);
			return;
		}
#endif
		atm_fx_compact_state.gap = next_gap;

		/* Match the original score handler: stop as soon as no voice is
		 * active. Loop streams never stop here; their restart is applied
		 * after the loop region's first record (above). */
		if (!(atmlib_state.channel_active_mute & 0xF0)) {
#if ATM_FX_COMPACT_LOOP
			if (!atm_fx_compact_state.loopable)
#endif
			{
				atm_fx_compact_stop();
#if ATM_FX_COMPACT_DIAG
				atm_fx_compact_state.stop_tick =
					atm_fx_compact_state.ticks;
#endif
			}
		}
		return;
	}
}

/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */

void atm_fx_compact_stop(void)
{
	ATM_FX_COMPACT_ATOMIC {
		atmlib_state.active = 0;
		atmlib_state.paused = 0;
		osc_set_tick_callback(0, NULL, NULL);
	}
	/* Mute the owned voices. */
	for (uint8_t n = 0; n < OSC_CH_COUNT; n++) {
		osc_params_array[n].vol = 0;
	}
}

uint8_t atm_fx_compact_is_active(void)
{
	return atmlib_state.active;
}

void atm_fx_compact_pause(void)
{
	if (!atmlib_state.active || atmlib_state.paused) {
		return;
	}
	ATM_FX_COMPACT_ATOMIC {
		for (uint8_t n = 0; n < OSC_CH_COUNT; n++) {
			struct osc_params *p = channels[n].dst_osc_params;
			atmlib_state.paused_vol[n] = p->vol;
			p->vol = 0;
		}
		atmlib_state.paused = 1;
		osc_set_tick_callback(0, NULL, NULL);
	}
}

void atm_fx_compact_resume(void)
{
	if (!atmlib_state.active || !atmlib_state.paused) {
		return;
	}
	ATM_FX_COMPACT_ATOMIC {
		for (uint8_t n = 0; n < OSC_CH_COUNT; n++) {
			channels[n].dst_osc_params->vol =
				atmlib_state.paused_vol[n];
		}
		atmlib_state.paused = 0;
		osc_set_tick_rate(0, atmlib_state.tick_rate);
		osc_set_tick_callback(0, music_tick, NULL);
	}
}

uint8_t atm_fx_compact_is_paused(void)
{
	return atmlib_state.paused;
}

void atm_fx_compact_play(uint32_t offset, uint32_t length, atmfx_reader reader)
{
	/* Atomic replacement: stop previous playback and mute owned voices
	 * before touching the descriptor. */
	atm_fx_compact_stop();

	compact_reader = reader;
	music_refill = atm_fx_compact_fill;
	atm_fx_compact_channels_init();
	atmlib_state.channel_active_mute = 0b11110000;
	atmlib_state.tick_rate = 25;

	uint32_t next_offset = offset + 1;
#if ATM_FX_COMPACT_LOOP
	/* A loop stream (magic 0xC1) carries a 4-byte header: magic plus the
	 * u24 little-endian loop_start_rel. The restart channel mask lives in
	 * bits 4..7 of each record's bitmap (parsed per record by the walker).
	 * Reading the header here keeps the timer free of header handling. */
	uint32_t lstart = 0;
	uint16_t lbytes = 0;
	uint8_t loopable = 0;
#if ATM_FX_COMPACT_LOOP_STREAMING
	uint8_t loop_streaming = 0;
#endif
	uint8_t bad = 0;
	{
		uint8_t magic = 0;
		atm_fx_compact_fetch(offset, &magic, 1);
		if (magic == 0xC1) {
			uint8_t hdr[4];
			if (length < 5) {
				bad = 1;
			} else {
				atm_fx_compact_fetch(offset, hdr, 4);
				const uint32_t ls = (uint32_t)hdr[1] |
					((uint32_t)hdr[2] << 8) |
					((uint32_t)hdr[3] << 16);
				const uint32_t region =
					(uint32_t)(length - 1) - ls;
				if (ls < 4 || ls > length - 2 || region == 0) {
					bad = 1;
				} else if (region <= ATM_FX_COMPACT_RING) {
					/* Pinned path: the whole region is
					 * resident and replayed in place. */
					loopable = 1;
#if ATM_FX_COMPACT_LOOP_STREAMING
				} else if (region <=
					   ATM_FX_COMPACT_LOOP_MAX_REGION) {
					/* Streaming path: the region is
					 * larger than the ring; the foreground
					 * producer re-fetches it at the wrap. */
					loopable = 1;
					loop_streaming = 1;
#endif
				} else {
					/* Beyond the documented bound: clean
					 * format rejection, never a partial or
					 * garbled replay. */
					bad = 1;
				}
				if (loopable) {
					lstart = offset + ls;
					lbytes = (uint16_t)region;
					next_offset = offset + 4;
				}
			}
		}
	}
#endif

	ATM_FX_COMPACT_ATOMIC {
		atm_fx_compact_state.head = 0;
		atm_fx_compact_state.tail = 0;
		/* byte 0 is the compact magic/version header, skipped here */
		atm_fx_compact_state.next_offset = next_offset;
		atm_fx_compact_state.stream_end = offset + length;
		atmlib_state.active = 1;
		atmlib_state.paused = 0;
		atm_fx_compact_state.gap = 0;
		atmlib_state.error = 0;
#if ATM_FX_COMPACT_LOOP
		atm_fx_compact_state.stream_base = offset;
		atm_fx_compact_state.head_offset = next_offset;
		atm_fx_compact_state.loopable = loopable;
		atm_fx_compact_state.loop_start = lstart;
		atm_fx_compact_state.loop_bytes = lbytes;
		atm_fx_compact_state.loop_pinned = 0;
#if ATM_FX_COMPACT_LOOP_STREAMING
		atm_fx_compact_state.loop_streaming = loop_streaming;
#endif
		atm_fx_compact_state.loop_base = 0;
		atm_fx_compact_state.loop_remaining = 0;
#endif
#if ATM_FX_COMPACT_DIAG
		atm_fx_compact_state.ticks = 0;
		atm_fx_compact_state.underruns = 0;
		atm_fx_compact_state.service_gap = 0;
		atm_fx_compact_state.max_service_gap = 0;
		atm_fx_compact_state.serviced = 0;
		atm_fx_compact_state.stop_tick = 0;
		atm_fx_compact_state.max_record = 0;
		atm_fx_compact_state.window = 0;
		atm_fx_compact_state.max_window = 0;
#endif
	}

	/* Prefill the first record before arming. The callback is still
	 * unregistered, so SPI runs with sample interrupts enabled and the timer
	 * cannot observe a partial ring. */
	atm_fx_compact_fill();

#if ATM_FX_COMPACT_LOOP
	if (bad) {
		atmlib_state.error = 1;
		atm_fx_compact_stop();
		return;
	}
#endif

	osc_set_tick_rate(0, atmlib_state.tick_rate);
	ATM_FX_COMPACT_ATOMIC {
		music_tick = atm_fx_compact_tick_handler;
		osc_set_tick_callback(0, music_tick, NULL);
	}
}

void atm_fx_compact_service(void)
{
	if (!music_refill) return;
#if ATM_FX_COMPACT_DIAG
	atm_fx_compact_state.serviced++;
	atm_fx_compact_state.service_gap = 0;
	atm_fx_compact_state.window = 0;
#endif

	if (!atmlib_state.active || atmlib_state.paused) {
		return;
	}

	music_refill();
}


#endif /* ATM_FX_COMPACT_IMPL */
