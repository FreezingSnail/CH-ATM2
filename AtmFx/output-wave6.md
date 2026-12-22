# AtmFx wave 6 — SD-card stream backend

Date: 2026-11-30. Wave 6 of [the AtmFx port](../../docs/atmfx-port.md): the
`stream.bin` byte source moves from flash to the microSD card, with the same
decoder, ring and facade. The demo's SD jukebox is in
[`../docs/wave6-sd.md`](../docs/wave6-sd.md).

## Files

```
AtmFx/
  library.properties              includes += backend_sd.h
  src/backend_sd.h                NEW  public SD API + host seams
  src/backend_sd.cpp              NEW  cache/fetch core, FAT device half
  src/atmfx/backend_flash.h       CHANGED  + atmfx_fetch_use_sd() (internal)
  src/atmfx/backend_flash.cpp     CHANGED  fetch dispatch; flash path unchanged
  src/AtmFx.h                     CHANGED  sdInit/sdReady/playFile/sdMagic/
                                           sdError/sdClearError facade
  Makefile                        CHANGED  backend_sd.o, -Isrc
  tst/main.cpp                    CHANGED  k/l/m SD tests + in-memory card
```

Deviation from the brief: the new files are at `src/backend_sd.*` exactly as
asked, while `backend_flash.*` stays under `src/atmfx/`. The dispatch include
is relative (`../backend_sd.h`).

## API

```c
bool atmfx_sd_init(void);                 // sd::init + fat::mount, once at boot
bool atmfx_sd_ready(void);                // a volume mounted
bool atmfx_play_file(const char *name);   // "CHORD.BIN" from /ATMFX/
void atmfx_sd_fetch(uint32_t off, uint8_t *dst, uint8_t n);
uint8_t atmfx_sd_magic(void);             // 0xC0/0xC1 of the attached file
bool atmfx_sd_error(void);                // sticky read failure
void atmfx_sd_clear_error(void);

/* Test/seam API (also the geometry path play_file uses): */
bool atmfx_sd_attach(uint32_t size, const struct atmfx_sd_run *runs, uint8_t n);
void atmfx_sd_set_read(atmfx_sd_read_fn fn);
void atmfx_sd_set_open(atmfx_sd_open_fn fn);

#define ATMFX_SD_BLOCK_SIZE 512u
#define ATMFX_SD_MAX_RUNS   16u
#define ATMFX_SD_FOLDER     "ATMFX      "
```

Facade (`AtmFx.h`): `atmfx::sdInit()`, `sdReady()`, `playFile(name)`,
`sdMagic()`, `sdError()`, `sdClearError()`.

## Design

**One byte source, two backends.** `backend_flash.cpp` still defines the only
`atm_fx_compact_fetch(offset, dst, n)`. A `bool g_use_sd` selects the SD cache;
`atmfx_play_flash()` clears it (after the stop), `atmfx_play_file()` sets it
only after the file's magic has been validated. The flash branch is the same
loop and the same zero-fill, so the wave 1 tests are unchanged.

**Persistent state** (BSS, not `gfx_chunkScratch()`):

| | |
| --- | --- |
| cache | 512 B, `alignas(4)` (fat::read takes a 4-byte-aligned buffer) |
| runs | 16 × `{uint32_t lba, uint32_t blocks}` = 128 B |
| scalars | size, cached block, magic, n_runs, ready/valid/error ≈ 20 B |

Total ≈ 660 B. `gfx_chunkScratch()` is used transiently by `sd::init()`/
`fat::mount()` and by `fat::folder`/`match`/`runs` inside `play_file`; drawing
clobbers it, so it can never be the song cache.

**Fetch.** offset is relative to the stream start, exactly as flash:
`block = offset / 512`; a miss calls the installed reader (device:
`fat::read(runs, nRuns, block, cache)`); the byte comes from
`cache[offset % 512]`. A 16-byte request that crosses a block boundary loads
the next block in the same loop. Past EOF (or with no geometry) the byte is 0,
matching flash. A reader failure zero-fills the rest of the request and latches
`error`; the cache block is invalidated so a later successful read can recover.

**Device open.** `atmfx_play_file` calls the open seam with the caller's
NUL-terminated "CHORD.BIN"; `to_83()` uppercases and pads it to the 11-char FAT
name, `fat::folder("ATMFX      ")` + `fat::match(dir, want, 0, …)` find the
file, `fat::runs()` fills the extents (≤16) and the file size is stored.
`fat::open()` is not used because it looks in the root only; `/ATMFX/` keeps
the card tidy and gives the demo one folder to scan. More than 16 extents
returns `E_FRAG`: the play is rejected (the demo reports it as CARD ERROR and
falls back), and a freshly formatted card always helps.

**Validation.** Like `playFlash`, a NULL name, a missing card/file (any
`fat`/`sd` failure), a size below 2 B, an unreadable first block and a first
byte that is not 0xC0/0xC1 all return false without arming. The previous
source and a playing song are left alone. A 0xC1 stream shorter than 5 bytes
passes the magic check but `atm_fx_compact_play` sets error 1 and stops, so
`play_file` returns false too.

**Timing.** `atmfx_sd_init()` uses `sd::init()` (up to ~1 s with a slow card,
~15 ms with none) and `fat::mount()`, both over the shared SPI1. It is legal
after `gfx_begin()` and before the first flush. `play_file` prefills the ring
(one block read, ~1.5 ms typical); `service()` reads only on a cache miss.
Both must run between `gfx_wait()` and the next flush with the sample
interrupt on. The 2.5 KB demo streams cross about five blocks, so a song costs
~5 misses over its whole play time, not one per frame.

## Tests

`cd AtmFx && make test`

```
a_decode_basic       PASS
b_loop               PASS
c_pause_resume       PASS
d_underrun           PASS
e_malformed          PASS
f_mixer              PASS
g_tempo              PASS
h_fetch_bounds       PASS
i_cue                PASS
j_stress_fixture     PASS
k_sd_fetch           PASS
l_sd_play_errors     PASS
m_sd_loop_wrap       PASS

13/13 tests passed, 1338 checks, 0 failures
```

The in-memory card in `tst/main.cpp` provides both seams:

- `k_sd_fetch`: first block read then cache hits (block-read count stays 1);
  a 16-byte fetch at offset 500 returning 12 + 4 bytes across the 512 B
  boundary with exactly one new read; block 2; EOF zero-fill at
  `size-6..size+2`; an offset-near-`UINT32_MAX` request; geometry rejections
  (size 0/1, no runs, 17 runs, a zero-block run, too few blocks, NULL); and a
  failed read that zero-fills and sets the sticky error, followed by recovery.
- `l_sd_play_errors`: empty, 1-byte, bad magic, unreadable first block, open
  seam false, NULL; a valid `0xC0 0x00` arms; a rejected SD play leaves a
  playing flash stream active and progressing (source switch happens only
  after validation); and a rejected candidate leaves a playing SD stream
  intact too — its geometry is restored and a corrupt first byte on the
  candidate never reaches the old stream (the cache is re-read).
- `m_sd_loop_wrap`: a hand-built 605-byte 0xC1 stream (loop region 600 B, 100
  six-byte `SET_TEMPO` records, gap 1) plays 100+ ticks; the foreground's
  streaming-loop wrap moves `next_offset` backwards. The provider records
  block 1 streamed and block 0 read again after the wrap, with `error == 0`
  and the player still active throughout.

`make syntax` is unchanged (the four C TUs). The only warning remains the
upstream `cmd_parse.c:149` `-Wswitch`.

## Size (both boards)

| | rev1 | rev0 |
| --- | --- | --- |
| flash before (wave 4) | 17028 | 16992 |
| flash after | 21072 | 21048 |
| delta | +4044 | +4056 |
| RAM before | 11752 | 11752 |
| RAM after | 12792 | 12792 |
| delta | +1040 | +1040 |

The extra flash is CHSd (`sd::init`, `sd::read`, `fat::mount/folder/match/runs/
read`; `sd::stream` and fat::list are dropped) plus the backend and the demo's
SD UI/state. RAM is the 660 B backend plus a 128 B geometry backup used to
make a rejected `play_file` non-destructive, plus the demo's 16 × 13-byte name
list and state. Both boards leave >29 KB flash and 5.6 KB RAM.

Map checks: `Audio.cpp` 0 on both; `atm_fx_compact` 8 lines; `Fat.cpp.o`/
`SdSpi.cpp.o` linked; `atmfx_sd_fetch` present. The other CHSd entry points
that no one calls are gone (LTO/dot-a linkage), which is why the delta is
smaller than a naive 1.7 KB + backend estimate.

## Remaining hardware-only risks (UNVERIFIED)

1. **Real card latency.** The emulator serves blocks with no delay. `SdSpi.h`
   documents ~1.5 ms typical per `read()` and up to ~0.8 s for a block's first
   read after power-up on some cards. A prefill or a `service()` miss can hold
   a frame; audio is unaffected because the 16 kHz ISR keeps mixing from the
   ring, but the picture can stutter. Measured on device: not yet.
2. **`sd::init()` boot delay** (up to ~1 s) is invisible to the emulator. The
   panel is already lit by `gfx_begin()` before `setup()` returns.
3. **CHSd's recovery rule.** After a failed block read the driver wants
   `sd::init()` before the next read. The demo does not retry the card: it
   stops and returns to flash. A game that wants to keep using the card after
   a transient error must re-init (and re-open) first.
4. **Fragmentation / 16-run cap.** A file with >16 extents is rejected; this
   is a clean CARD ERROR + flash fallback, not a partial read.
5. **exFAT/NTFS** is rejected at mount (`E_EXFAT`); the card must be FAT32
   (FAT16 works).
6. **16-file boot scan cap** and directory order are the card's; the demo
   keeps at most 16 names.
7. **No device listening**: the speaker/transducer quality remains wave 0–3's
   open question; this wave only adds the byte source.
