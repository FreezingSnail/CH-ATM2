# AtmFx host tests.
#
# The ported core is C (gcc -std=c11); the test mains, flash backend and host
# tracker optimizer are C++17. Framework-free: `make test` builds and runs
# tst/main.cpp. The native tracker optimizer suite lives at repository root
# (../tools/tracker, ../tst/tracker_tests.cpp).

CC       ?= cc
CXX      ?= c++
OPT      ?= -O2

CFLAGS   := $(OPT) -std=c11 -Wall -Wextra
CXXFLAGS := $(OPT) -std=c++17 -Wall -Wextra
CPPFLAGS += -Isrc -Isrc/atmfx -Itst

BUILD := build
BIN   := $(BUILD)/atmfx_tests

C_OBJS   := $(BUILD)/atm_synth.o $(BUILD)/stub_osc.o
CXX_OBJS := $(BUILD)/main.o $(BUILD)/backend_flash.o $(BUILD)/backend_sd.o
OBJS     := $(C_OBJS) $(CXX_OBJS)

.PHONY: test clean syntax

test: $(BIN)
	./$(BIN)

$(BIN): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@

$(BUILD)/%.o: src/atmfx/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: tst/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/atmfx/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: tst/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Every ported .c file compiles on its own with the C compiler. atm_fx_compact.c
# and cmd_parse.c are implementation fragments, so their guarded bodies are
# empty in a standalone TU; atm_synth.c is the real compile check.
syntax:
	$(CC) $(CPPFLAGS) -std=c11 -Wall -Wextra -fsyntax-only src/atmfx/cmd_parse.c
	$(CC) $(CPPFLAGS) -std=c11 -Wall -Wextra -fsyntax-only src/atmfx/atm_fx_compact.c
	$(CC) $(CPPFLAGS) -std=c11 -Wall -Wextra -fsyntax-only src/atmfx/atm_synth.c
	$(CC) $(CPPFLAGS) -std=c11 -Wall -Wextra -fsyntax-only tst/stub_osc.c

clean:
	rm -rf $(BUILD)

-include $(OBJS:.o=.d)

BOARD ?= rev1
.PHONY: tracker sd-player flash-player
tracker: EXAMPLE = Tracker
sd-player: EXAMPLE = SdPlayer
flash-player: EXAMPLE = FlashPlayer
tracker sd-player flash-player:
	arduino-cli compile --fqbn CHGame:ch32v:$(BOARD):opt=oslto,rtlib=nano,periph=game,usb=serial \
		--library "$(CURDIR)" --build-path "$(CURDIR)/build/$@-$(BOARD)" examples/$(EXAMPLE)

CHGAME_DATA ?= $(firstword $(wildcard $(HOME)/Library/Arduino15 $(HOME)/.arduino15))
CHGAME_NM ?= $(firstword $(wildcard $(CHGAME_DATA)/packages/CHGame/tools/riscv-none-embed-gcc/*/bin/riscv-none-embed-nm))
.PHONY: link-check
link-check: tracker sd-player flash-player
	@set -e; for target in tracker sd-player flash-player; do \
		dir="build/$$target-$(BOARD)"; \
		"$(CHGAME_NM)" -SC "$$dir"/*.ino.elf > "$$dir/symbols.txt"; \
		case $$target in \
			tracker) required=tracker_tick; forbidden='atm_fx_compact_(state|tick_handler|fill)|compact_reader|flash_fetch|g_stream|atmfx_sd_fetch|g_prev_runs|::g$$' ;; \
			sd-player) required=atmfx_sd_fetch; forbidden='tracker|flash_fetch|g_stream' ;; \
			flash-player) required=flash_fetch; forbidden='tracker|atmfx_sd_fetch|g_prev_runs|::g$$' ;; \
		esac; \
		grep -q "$$required" "$$dir/symbols.txt" || { echo "$$target missing $$required"; exit 1; }; \
		if grep -E "$$forbidden" "$$dir/symbols.txt"; then echo "$$target linked unused playback code"; exit 1; fi; \
		echo "$$target $(BOARD) link check passed"; \
	done
