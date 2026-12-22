/*
 * compat.h - AVR/CH32/host portability shims for the ported ATMlib2FX core.
 *
 * Two things are shimmed:
 *   1. PROGMEM and the pgm_read_*() accessors. The CH32X035 has a flat
 *      address space and `const` data stays in flash but is read with normal
 *      loads, so every accessor collapses to a plain dereference. The macros
 *      are #ifndef-guarded because some Arduino cores already define them.
 *   2. ATM_FX_COMPACT_ATOMIC, the critical section around the decoder's
 *      ring/descriptor mutations.
 *
 * ATM_FX_COMPACT_ATOMIC must be a *single statement* that accepts a following
 * braced block, because it is used as:
 *
 *     ATM_FX_COMPACT_ATOMIC { ... }
 *
 * Host build (no CH32 define): single-threaded trace harness, so the block is
 * a no-op. This is the path wave 1 tests; it is unchanged.
 *
 * Device build (ARDUINO_ARCH_CH32 or ATMFX_DEVICE_CH32): save/restore the
 * core's interrupt-enable CSR with inline assembly. Two portability rules
 * drive this, both learned in wave 3:
 *
 *   - This header is included by *.c files (atm_synth.c, atm_fx_compact.c),
 *     and Arduino.h is C++-only. Wave 1 included <Arduino.h> here for
 *     __get_MSTATUS/__set_MSTATUS/__disable_irq; arduino-cli compiles the
 *     ported core with riscv-none-embed-gcc -std=gnu99, so that broke the
 *     device build. Nothing from Arduino.h is used now.
 *   - The CH32 core's __disable_irq()/__enable_irq() are *unsafe* as a
 *     critical section: they write fixed whole-word values to CSR 0x800
 *     (0x6000 / 0x6088), so they cannot restore a state that was already
 *     disabled. A save/restore was needed because atm_fx_compact_stop() is
 *     called from the 2 kHz music-tick ISR as well as from foreground code.
 *
 * CSR 0x800 is what the CHGame core itself uses for this: Save.cpp saves it,
 * clears bits 0x88 for the flash write and writes the word back. The core's
 * RISC-V model and the emulator treat those bits as mstatus.MIE/MPIE, i.e.
 * the global interrupt enable, and restoring the whole word is exact, so a
 * nested call (already disabled) restores "still disabled".
 *
 * The helper functions are `static inline`, C and C++ (gnu99 / gnu++14) and
 * defined only in the device branch, so the host build keeps its no-op.
 */
#ifndef ATMFX_COMPAT_H
#define ATMFX_COMPAT_H

#include <stdint.h>

/* ---- PROGMEM no-ops ---------------------------------------------------- */

#ifndef PROGMEM
#define PROGMEM
#endif

#ifndef pgm_read_byte
#define pgm_read_byte(addr) (*(const uint8_t *)(addr))
#endif
#ifndef pgm_read_word
#define pgm_read_word(addr) (*(const uint16_t *)(addr))
#endif
#ifndef pgm_read_dword
#define pgm_read_dword(addr) (*(const uint32_t *)(addr))
#endif
#ifndef pgm_read_float
#define pgm_read_float(addr) (*(const float *)(addr))
#endif
#ifndef pgm_read_ptr
#define pgm_read_ptr(addr) (*(void *const *)(addr))
#endif

/* ---- critical sections ------------------------------------------------- */

#ifndef ATM_FX_COMPACT_ATOMIC

#if defined(ARDUINO_ARCH_CH32) || defined(ATMFX_DEVICE_CH32)

/* 0x88 = the core's (and the emulator's) mstatus.MIE | MPIE, the two bits
 * Save.cpp clears for its flash critical section. */
#define ATMFX_CH32_IRQ_MASK (0x88u)

/* Save the interrupt-enable CSR and clear the enable bits. Returns the
 * pre-call word; pass it to atmfx_ch32_irq_restore() to undo. */
static inline uint32_t atmfx_ch32_irq_save(void)
{
	uint32_t saved;
	__asm__ __volatile__("csrr %0, 0x800" : "=r"(saved) : : "memory");
	__asm__ __volatile__("csrw 0x800, %0" : : "r"(saved & ~(uint32_t)ATMFX_CH32_IRQ_MASK)
			     : "memory");
	return saved;
}

static inline void atmfx_ch32_irq_restore(const uint32_t saved)
{
	__asm__ __volatile__("csrw 0x800, %0" : : "r"(saved) : "memory");
}

#define ATM_FX_COMPACT_ATOMIC                                                  \
	for (uint32_t atmfx_irq_saved_ = atmfx_ch32_irq_save(),                 \
		      atmfx_atomic_once_ = 1u;                                  \
	     atmfx_atomic_once_;                                                \
	     atmfx_atomic_once_ = (atmfx_ch32_irq_restore(atmfx_irq_saved_), 0u))

#else /* host / single-threaded harness */

#define ATM_FX_COMPACT_ATOMIC if (1)

#endif

#endif /* ATM_FX_COMPACT_ATOMIC */

#endif /* ATMFX_COMPAT_H */
