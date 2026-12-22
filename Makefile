# CHGame project Makefile. Targets: `make help`.
#
# Defaults: sketch = ch-atm/ch-atm.ino, board = Rev1, arduino-cli menus at
# their defaults. Override on the command line, e.g. `make build BOARD=rev0`.

.PHONY: help build size songs sd sd-empty sd-bad no-sd sd-check test library-test wavpeak emu emu-check emu-baseline gif run upload clean fmt

SKETCH        ?= ch-atm
BOARD         ?= rev1
OPT           ?= oslto
RTLIB         ?= nano
PERIPH        ?= game
USB           ?= serial
FQBN          ?= CHGame:ch32v:$(BOARD):opt=$(OPT),rtlib=$(RTLIB),periph=$(PERIPH),usb=$(USB)
ARDUINO_CLI   ?= arduino-cli

# Area root: the folder holding this project (and emulator/).
AREA          ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
CHATM_ROOT    ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/CHAtm)

BUILD_DIR     ?= build
DIST_DIR      ?= dist/$(BOARD)
BIN           := $(DIST_DIR)/$(SKETCH).ino.bin
ELF           := $(DIST_DIR)/$(SKETCH).ino.elf

CHGAME_DATA   ?= $(firstword $(wildcard $(HOME)/Library/Arduino15 $(HOME)/.arduino15))
SIZE_TOOL     ?= $(firstword $(wildcard $(CHGAME_DATA)/packages/CHGame/tools/riscv-none-embed-gcc/*/bin/riscv-none-embed-size))
UPLOADER      ?= $(firstword $(wildcard $(CHGAME_DATA)/packages/CHGame/tools/chgame-upload/*/chgame-upload))
EMULATOR      ?= $(AREA)/emulator/build/CHGame_Emulator
HEADLESS      ?= $(AREA)/emulator/build/chg_headless

FLASH_MAX     := 50944
RAM_MAX       := 18416
EMU_SECONDS   ?= 3
EMU_BASELINE  ?= tst/frame-$(BOARD).sha256
EMU_PRESS     ?=
# Never create emulator/sdcard from a build target. The headless tool has no
# --no-sd flag (only the SDL front end does), so the default mount is an empty
# folder we own: a FAT card with no *.BIN, which the demo treats as flash-only.
EMU_SD        ?= --sd $(BUILD_DIR)/no-sd
CXX           ?= g++
CXXFLAGS      ?= -std=c++17 -O0 -g3 -Wall -Wextra

# --- song pipeline ---------------------------------------------------------
# Source songs are JSON scores under ch-atm/src/songs/; `make songs` runs the upstream
# atm-music exporter (read-only clone, never executed from inside it) and wraps
# each stream.bin with tools/stream2h into the committed ch-atm/src/songs.h.
# Plain `make build` only reads ch-atm/src/songs.h; it never needs the upstream repo.
ATMLIB2FX     ?= $(abspath ../../arduboy/ATMlib2FX)
ATM_MUSIC     := $(ATMLIB2FX)/tools/atm-music
SONG_DIR      := ch-atm/src/songs
SONG_IDS      := $(sort $(basename $(notdir $(wildcard $(SONG_DIR)/*.json))))
STREAM2H      := $(BUILD_DIR)/stream2h
SONG_OUT      := $(BUILD_DIR)/songs
SONG_HEADER   := ch-atm/src/songs.h
# Must match ATM_COMPACT_RING in CHAtm/src/chatm/chatm_config.h.
SONG_RING     := 64
CC            ?= cc
CFLAGS        ?= -std=c11 -O2 -Wall -Wextra

WAV           ?= dist/$(BOARD)/audio.wav
FROM          ?= 0
TO            ?= 1000000
LP            ?= 0
TONE          ?= 0

# SD jukebox: build/sd/CHATM holds the 8.3 copies the emulator mounts with
# --sd; the same folder is what goes on a real card.
SD_DIR        ?= $(BUILD_DIR)/sd
SD_CHECK_SECONDS ?= 10
SD_CHECK_PRESS   ?= --press right@1
SD_CHECK_SD      ?= --sd $(SD_DIR)
SD_WAV_FROM      ?= 0
SD_WAV_TO        ?= 1000000

build:
	@mkdir -p "$(DIST_DIR)"
	$(ARDUINO_CLI) compile --fqbn "$(FQBN)" \
		--build-path "$(BUILD_DIR)/arduino-$(BOARD)" \
		--library "$(CHATM_ROOT)" \
		--output-dir "$(DIST_DIR)" "$(SKETCH)/$(SKETCH).ino"

size: build
	@test -x "$(SIZE_TOOL)" || { echo "size: riscv-none-embed-size not found; set SIZE_TOOL" >&2; exit 1; }
	@$(SIZE_TOOL) -A "$(ELF)" | awk ' \
		$$1 == ".text" { t = $$2 } \
		$$1 == ".data" { d = $$2 } \
		$$1 == ".bss"  { b = $$2 } \
		END { \
			flash = t + d; ram = d + b; \
			printf "size: flash=%d/%d (%d free)  ram=%d/%d (%d free)\n", \
				flash, $(FLASH_MAX), $(FLASH_MAX) - flash, \
				ram, $(RAM_MAX), $(RAM_MAX) - ram; \
		}'
	@bytes=$$(wc -c < "$(BIN)" | tr -d ' '); \
		if [ "$$bytes" -le 50432 ]; then pages='two pages'; \
		elif [ "$$bytes" -le 50688 ]; then pages='one page (no power-loss redundancy)'; \
		else pages='unavailable'; fi; \
		printf 'size: binary extent=%s bytes; saving: %s\n' "$$bytes" "$$pages"

test: library-test
	@mkdir -p "$(BUILD_DIR)/tests"
	$(CXX) $(CXXFLAGS) -Ich-atm/src tst/main.cpp -o "$(BUILD_DIR)/tests/host"
	./$(BUILD_DIR)/tests/host

# Regenerate ch-atm/src/songs.h from ch-atm/src/songs/*.json. Deterministic: running it twice
# with the same scores and the same atm-music writes byte-identical output (no
# timestamps, no absolute paths). Committed, so a plain `make build` works
# without this repo.
$(STREAM2H): tools/stream2h.c
	@mkdir -p "$(BUILD_DIR)"
	$(CC) $(CFLAGS) -o "$@" tools/stream2h.c

songs: $(STREAM2H)
	@test -d "$(ATMLIB2FX)/tools/music_authoring" || { \
		echo "songs: the song pipeline needs ../arduboy/ATMlib2FX (looked in $(ATMLIB2FX)); set ATMLIB2FX" >&2; \
		exit 1; }
	@test -x "$(ATM_MUSIC)" || { echo "songs: $(ATM_MUSIC) is not an executable tool" >&2; exit 1; }
	@test -n "$(SONG_IDS)" || { echo "songs: no scores in $(SONG_DIR)/*.json" >&2; exit 1; }
	@mkdir -p "$(SONG_OUT)"
	@set -e; \
	tmp="$(SONG_OUT)/songs.h.new"; \
	{ \
		printf '/* generated by `make songs` - do not edit */\n'; \
		printf '#pragma once\n\n#include <stdint.h>\n'; \
	} > "$$tmp"; \
	n=0; \
	for id in $(SONG_IDS); do \
		dir="$(SONG_OUT)/$$id"; \
		mkdir -p "$$dir"; \
		flags=; \
		kind=finite; \
		if grep -Eq '"loop"[[:space:]]*:[[:space:]]*true' "$(SONG_DIR)/$$id.json"; then \
			flags=--streaming-loops; kind=loop; \
		fi; \
		if ! "$(ATM_MUSIC)" validate "$(SONG_DIR)/$$id.json" --backend fx --json > "$$dir/validate.json"; then \
			echo "songs: $$id: the score is invalid (atm-music validate exit != 0):" >&2; \
			cat "$$dir/validate.json" >&2; \
			exit 1; \
		fi; \
		if ! "$(ATM_MUSIC)" build "$(SONG_DIR)/$$id.json" --backend fx \
				--ring $(SONG_RING) $$flags --out "$$dir" > "$$dir/build.json"; then \
			echo "songs: $$id: atm-music build failed:" >&2; \
			cat "$$dir/build.json" >&2; \
			exit 1; \
		fi; \
		"$(STREAM2H)" "song_$$id" "$$dir/stream.bin" >> "$$tmp"; \
		bytes=$$(grep -o '"stream_bytes": [0-9]*' "$$dir/report.json" | head -1 | grep -o '[0-9]*'); \
		if [ "$$kind" = loop ]; then \
			grep -q '"loop_exported": true' "$$dir/report.json" || { \
				echo "songs: $$id: loop song exported no loop region" >&2; exit 1; }; \
		else \
			grep -q '"loop_exported": false' "$$dir/report.json" || { \
				echo "songs: $$id: finite song exported a loop region" >&2; exit 1; }; \
		fi; \
		echo "songs: $$id $$bytes B ($$kind, ring $(SONG_RING))"; \
		n=$$((n + 1)); \
	done; \
	{ \
		printf '\nstruct Song {\n    const char *name;\n    const uint8_t *data;\n    uint32_t len;\n};\n'; \
		printf '\nstatic const Song SONGS[] = {\n'; \
		for id in $(SONG_IDS); do \
			name=$$(printf '%s' "$$id" | tr 'a-z' 'A-Z' | tr '_' ' '); \
			printf '    {"%s", song_%s, song_%s_LEN},\n' "$$name" "$$id" "$$id"; \
		done; \
		printf '};\n\n#define SONG_COUNT %du\n' "$$n"; \
	} >> "$$tmp"; \
	if cmp -s "$$tmp" "$(SONG_HEADER)"; then \
		rm -f "$$tmp"; echo "songs: $(SONG_HEADER) unchanged"; \
	else \
		mv "$$tmp" "$(SONG_HEADER)"; echo "songs: wrote $(SONG_HEADER)"; \
	fi

wavpeak:
	@mkdir -p "$(BUILD_DIR)/tests"
	$(CXX) $(CXXFLAGS) -Ich-atm/src tst/wav_peak.cpp -o "$(BUILD_DIR)/tests/wavpeak"
	./$(BUILD_DIR)/tests/wavpeak "$(WAV)" $(FROM) $(TO) $(LP) $(TONE)

# SD jukebox image: the same streams `make songs` builds, renamed to 8.3 and
# placed in build/sd/CHATM/. Only the two committed songs have a fixed name;
# any other score gets an uppercase 8-character base (first 8 of [A-Z0-9]).
sd: songs
	@rm -rf "$(SD_DIR)/CHATM"
	@mkdir -p "$(SD_DIR)/CHATM"
	@set -e; seen=" "; \
	for id in $(SONG_IDS); do \
		case "$$id" in \
			chordloop) short=CHORD.BIN ;; \
			one_shot)  short=ONESHOT.BIN ;; \
			*) short=$$(printf '%s' "$$id" | tr 'a-z' 'A-Z' | tr -cd 'A-Z0-9' | cut -c1-8); \
			   [ -n "$$short" ] || { echo "sd: $$id: no 8.3 name" >&2; exit 1; }; \
			   short="$$short.BIN" ;; \
		esac; \
		case "$$seen" in *" $$short "*) echo "sd: $$id: duplicate 8.3 name $$short" >&2; exit 1;; esac; \
		seen="$$seen$$short "; \
		cp "$(SONG_OUT)/$$id/stream.bin" "$(SD_DIR)/CHATM/$$short"; \
		printf 'sd: %s -> CHATM/%s (%s B)\n' "$$id" "$$short" \
			"$$(wc -c < "$(SONG_OUT)/$$id/stream.bin" | tr -d ' ')"; \
	done

# A mounted card with no *.BIN: the boot scan finds nothing and the demo falls
# back to the flash table (the CARD-ERROR/fallback path, without touching the
# emulator's own sdcard folder).
sd-empty:
	@mkdir -p "$(BUILD_DIR)/sd-empty/CHATM"
	@echo "sd-empty: $(BUILD_DIR)/sd-empty is an empty CHATM card"

# An empty card folder for the default emulator runs: a mounted FAT volume
# with no files, so the demo takes the flash path without an SD slot.
no-sd:
	@mkdir -p "$(BUILD_DIR)/no-sd"

# One 2-byte file with no compact magic: the boot scan sees it, the first play
# is rejected, the demo falls back to flash, and START -> SD reaches the CARD
# ERROR panel (toggle from a playing flash song). Headless proof of the panel.
sd-bad:
	@mkdir -p "$(BUILD_DIR)/sd-bad/CHATM"
	@printf '\102\000' > "$(BUILD_DIR)/sd-bad/CHATM/BAD.BIN"
	@echo "sd-bad: $(BUILD_DIR)/sd-bad/CHATM/BAD.BIN has no 0xC0/0xC1 magic"

# Headless SD playback with a WAV capture, then the audio-band peak. Defaults
# to 10 s with RIGHT at 1 s: CHORDLOOP starts, ONESHOT is selected, ends at
# ~3.68 s and auto-advances back to CHORDLOOP. Override SD_CHECK_SD=--no-sd or
# SD_CHECK_SD='--sd build/sd-empty' for the fallback path.
sd-check: build sd
	@test -x "$(HEADLESS)" || { echo "sd-check: chg_headless not found at $(HEADLESS); build emulator/ or set HEADLESS" >&2; exit 1; }
	@"$(HEADLESS)" "$(BIN)" $(SD_CHECK_SECONDS) "$(DIST_DIR)/sd-check.ppm" \
		--board $(BOARD) $(SD_CHECK_SD) --wav "$(DIST_DIR)/sd-check.wav" \
		--shots "$(DIST_DIR)/sd-shots" $(SD_CHECK_PRESS)
	@$(MAKE) --no-print-directory wavpeak WAV="$(DIST_DIR)/sd-check.wav" \
		FROM=$(SD_WAV_FROM) TO=$(SD_WAV_TO) LP=2000

emu: build no-sd
	@test -x "$(HEADLESS)" || { echo "emu: chg_headless not found at $(HEADLESS); build emulator/ or set HEADLESS" >&2; exit 1; }
	"$(HEADLESS)" "$(BIN)" $(EMU_SECONDS) "$(DIST_DIR)/emu.ppm" \
		--board $(BOARD) $(EMU_SD) $(EMU_PRESS)

emu-check: build no-sd
	@test -x "$(HEADLESS)" || { echo "emu-check: chg_headless not found at $(HEADLESS); build emulator/ or set HEADLESS" >&2; exit 1; }
	@"$(HEADLESS)" "$(BIN)" $(EMU_SECONDS) "$(BUILD_DIR)/emu-a.ppm" --board $(BOARD) $(EMU_SD) $(EMU_PRESS) > "$(BUILD_DIR)/emu-a.txt"
	@"$(HEADLESS)" "$(BIN)" $(EMU_SECONDS) "$(BUILD_DIR)/emu-b.ppm" --board $(BOARD) $(EMU_SD) $(EMU_PRESS) > "$(BUILD_DIR)/emu-b.txt"
	@cmp -s "$(BUILD_DIR)/emu-a.ppm" "$(BUILD_DIR)/emu-b.ppm" \
		|| { echo "emu-check: FAIL (runs differ; see build/emu-a.ppm, build/emu-b.ppm)" >&2; exit 1; }
	@test -f "$(EMU_BASELINE)" || { echo "emu-check: missing $(EMU_BASELINE); review a frame and run make emu-baseline" >&2; exit 1; }
	@actual=$$(shasum -a 256 "$(BUILD_DIR)/emu-a.ppm" | cut -d " " -f 1); \
		expected=$$(cat "$(EMU_BASELINE)"); \
		[ "$$actual" = "$$expected" ] || { echo "emu-check: FAIL (frame differs from $(EMU_BASELINE); inspect build/emu-a.ppm)" >&2; exit 1; }; \
		echo "emu-check: PASS (deterministic and matches $(EMU_BASELINE))"

emu-baseline: emu
	@mkdir -p "$$(dirname "$(EMU_BASELINE)")"
	@shasum -a 256 "$(DIST_DIR)/emu.ppm" | cut -d " " -f 1 > "$(EMU_BASELINE)"
	@echo "emu-baseline: saved $(EMU_BASELINE); review and commit this change"

gif: build no-sd
	@test -x "$(HEADLESS)" || { echo "gif: chg_headless not found at $(HEADLESS); build emulator/ or set HEADLESS" >&2; exit 1; }
	"$(HEADLESS)" "$(BIN)" $(EMU_SECONDS) "$(DIST_DIR)/last.ppm" \
		--gif "$(DIST_DIR)/gameplay.gif" --board $(BOARD) $(EMU_SD) $(EMU_PRESS)

run: build no-sd
	@test -x "$(EMULATOR)" || { echo "run: emulator not found at $(EMULATOR); build emulator/ or set EMULATOR" >&2; exit 1; }
	"$(EMULATOR)" "$(BIN)" --board $(BOARD) $(EMU_SD)

upload: build
	@test -x "$(UPLOADER)" || { echo "upload: chgame-upload not found; set UPLOADER" >&2; exit 1; }
	"$(UPLOADER)" flash "$(BIN)" -run -device $(BOARD)

clean:
	rm -rf "$(BUILD_DIR)" dist

fmt:
	clang-format -i --style=file $(SKETCH)/$(SKETCH).ino ch-atm/src/*.hpp tst/*.cpp tst/*.hpp

help:
	@printf '%s\n' \
		'Targets:' \
		'  make build      compile the sketch (arduino-cli, BOARD=rev1)' \
		'  make size       whole-image flash/RAM against 50944 B / 18416 B' \
		'  make tracker-test           native score optimizer tests' \
		'  make tracker-coreward-test  compare Coreward audio and volumes' \
		'  make test       host C++ tests in tst/' \
		'  make songs      regenerate ch-atm/src/songs.h from ch-atm/src/songs/*.json' \
		'  make sd         song pipeline + build/sd/CHATM/*.BIN 8.3 copies' \
		'  make sd-empty   an empty CHATM card for the fallback check' \
		'  make no-sd      an empty card folder (the default headless mount)' \
		'  make sd-bad     one CHATM file with no magic, for the CARD ERROR panel' \
		'  make sd-check   10 s headless SD run + WAV audio-band peak' \
		'  make wavpeak    peak/RMS (+ optional TONE probe) of a --wav capture (WAV FROM TO LP TONE)' \
		'  make emu        run EMU_SECONDS headless, write dist/<board>/emu.ppm' \
		'  make emu-check  check determinism and the saved frame hash' \
		'  make emu-baseline  accept the current frame as the baseline' \
		'  make gif        headless GIF into dist/<board>/gameplay.gif' \
		'  make run        build, then open the SDL emulator' \
		'  make upload     flash over USB through the bootloader' \
		'  make clean      remove build/ and dist/' \
		'  make fmt        clang-format the sketch, ch-atm/src/ and tst/' \
		'' \
		'Overrides: SKETCH BOARD OPT RTLIB PERIPH USB FQBN ARDUINO_CLI' \
		'           EMU_SECONDS EMU_PRESS EMU_SD EMU_BASELINE EMULATOR HEADLESS SIZE_TOOL UPLOADER' \
		'           SD_DIR SD_CHECK_SECONDS SD_CHECK_PRESS SD_CHECK_SD SD_WAV_FROM SD_WAV_TO' \
		'           BUILD_DIR DIST_DIR CXX CXXFLAGS WAV FROM TO LP TONE'

# Native flash score compiler and host mixer. No firmware objects.
TRACKER_BUILD := $(BUILD_DIR)/tracker
TRACKER_FLAGS := -Itools/tracker -I$(CHATM_ROOT)/src -I$(CHATM_ROOT)/src/chatm -I$(CHATM_ROOT)/tst
TRACKER_CPP := tools/tracker/NativeOptimizer.cpp tools/tracker/NativeVerifier.cpp
TRACKER_PLAYER := $(CHATM_ROOT)/src/chatm

.PHONY: tracker-test
library-test:
	$(MAKE) -C CHAtm test

test: tracker-test
tracker-test:
	@mkdir -p "$(TRACKER_BUILD)"
	$(CC) -std=c11 -O2 $(TRACKER_FLAGS) -c $(TRACKER_PLAYER)/atm_synth.c -o $(TRACKER_BUILD)/synth.o
	$(CC) -std=c11 -O2 $(TRACKER_FLAGS) -c $(CHATM_ROOT)/tst/stub_osc.c -o $(TRACKER_BUILD)/osc.o
	$(CXX) $(CXXFLAGS) -O2 $(TRACKER_FLAGS) $(TRACKER_CPP) tst/tracker_tests.cpp \
		$(TRACKER_PLAYER)/backend_flash.cpp $(TRACKER_BUILD)/synth.o $(TRACKER_BUILD)/osc.o -o $(TRACKER_BUILD)/tests
	./$(TRACKER_BUILD)/tests

# Optional integration against Coreward's vendored player and score corpus.
COREWARD_ROOT ?= $(AREA)/ch-crystal-jam/CHCrystalJam
.PHONY: tracker-coreward-test
tracker-coreward-test:
	$(MAKE) -C "$(COREWARD_ROOT)" music-test TRACKER_TOOLS="$(CURDIR)/tools/tracker" \
		BUILD_DIR="$(abspath $(BUILD_DIR))/coreward"
