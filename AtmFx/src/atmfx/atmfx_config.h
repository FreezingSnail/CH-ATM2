/*
 * atmfx_config.h - library-wide compile-time defaults.
 *
 * Every knob is an #ifndef guard, so a sketch or build can override it with
 * -D... before any AtmFx header is seen (the library headers include this file
 * first for that reason).
 *
 * Values differ from upstream ATMlib2FX 1.2.4 on purpose: the CHGame build is
 * the full-feature build, so loops and streaming loops are on and the ring is
 * 64 bytes. See output.md for the exact upstream defaults.
 */
#ifndef ATMFX_CONFIG_H
#define ATMFX_CONFIG_H

/* Music ring size (power of two, <= 256). Upstream default: 32. */
#ifndef ATM_FX_COMPACT_RING
#define ATM_FX_COMPACT_RING (64)
#endif

/* Largest foreground fetch per transaction (upstream: unconditional 16). */
#ifndef ATM_FX_COMPACT_CHUNK
#define ATM_FX_COMPACT_CHUNK (16)
#endif

/* Diagnostics (counters + trace). Upstream default: 0. */
#ifndef ATM_FX_COMPACT_DIAG
#define ATM_FX_COMPACT_DIAG (0)
#endif

/* Global-loop streams (magic 0xC1). Upstream default: 0. */
#ifndef ATM_FX_COMPACT_LOOP
#define ATM_FX_COMPACT_LOOP (1)
#endif

/* Streaming loops (loop region larger than the ring). Upstream default:
 * ATM_FX_COMPACT_LOOP. */
#ifndef ATM_FX_COMPACT_LOOP_STREAMING
#define ATM_FX_COMPACT_LOOP_STREAMING (1)
#endif

/* Largest streamed loop region. Upstream default: 0xFFFF. */
#ifndef ATM_FX_COMPACT_LOOP_MAX_REGION
#define ATM_FX_COMPACT_LOOP_MAX_REGION (0xFFFF)
#endif

#endif /* ATMFX_CONFIG_H */
