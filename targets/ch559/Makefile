# CH559 port build (SDCC / 8051).  make APP=<name>     — full instructions: BUILD.md
#   - shared portable app   -> ../../shared/apps/<APP>.c   (links the tb_* shim)
#   - port-specific app     -> apps/<APP>/main.c           (uses the engine directly)
APP   ?= hello
CC    := sdcc
PYTHON:= python3
SHARED:= ../../shared

# capability advertisement for this port. tb_ch559.c asserts that these match the engine
# (core/tv.h: TV_COLS/TV_ROWS, TV_GFX_WIDTH/TV_GFX_LINES), so they cannot silently disagree.
CAPS  := -DTB_COLS=32 -DTB_ROWS=24 -DTB_GFX_W=306 -DTB_GFX_H=200 -DTB_HAS_GFX -DTB_HAS_AUDIO

ENGINE := core/tv.c core/tv_ring.c core/ch559_system.c core/tv_line_templates.c core/ch559_audio_sd.c
# LINKED INTO EVERY PROGRAM: the port's own interrupt exit. Every program has a handler outside register
# bank 0 (the transport's reload interrupt, bank 1; the audio's two), and the library's exit corrupts
# such a handler's R0 (the file says how).
PORT_ALWAYS := core/ch559_interrupt_exit.c
INC    := -Icore -Iinclude

# RESOLUTION ORDER — this port's apps/ first, then shared/apps/, per docs/ARCHITECTURE.md.
# This used to check shared FIRST, which meant a port app could never override a shared one of the
# same name: dropping apps/hello/main.c here would have been silently ignored in favour of
# shared/apps/hello.c. Port-first is the documented rule and the useful one — the specific beats
# the general. The order is only observable on a name collision, which is exactly when it matters.
PORT_APP   := $(wildcard apps/$(APP)/main.c)
SHARED_APP := $(wildcard $(SHARED)/apps/$(APP).c)
ifneq ($(PORT_APP),)
  # A port app is a self-contained monolith: it brings its OWN engine, so no core/tv.c.
  #
  # WHAT ELSE IT LINKS IS THE APP'S OWN BUSINESS, declared in apps/<name>/sources.mk. This is not
  # tidiness — on this part it decides whether the app fits: internal RAM is 256 bytes, and a
  # module one app needs can cost more DATA and overlay than another app has spare.
  #
  # No sources.mk means no extras, which is the safe default: an app that needs something says so.
  # An app that links a source from ANOTHER app's directory (cyclebench uses maze8bit's display module)
  # names that directory in APP_VPATH so the pattern rule can find the .c; INC it adds itself.
  # APP_DEFS is for the few -D values that belong to the APP'S MEMORY MAP rather than to the port:
  # core/ch559_telemetry.c, for one, has to be told where its endpoint buffers go, and only the app
  # that hand-places them knows. Keeping it out of the sources means a shared module never carries a
  # default address that happens to suit one app and silently overlaps another's.
  # APP_CFLAGS is for compiler flags an app needs by DEFAULT, as opposed to a knob someone sets on
  # the command line: maze8bit asks for SDCC's speed settings because its whole job is to finish a
  # frame before the beam does. It is part of the option stamp below, so changing it here rebuilds.
  # APP_FREQ_SYS lets an app pick its own system clock. Every program here runs the 48 MHz or 57.6 MHz
  # of its clock plan, and 48 MHz is the default. A clock is not a command-line knob: it belongs to the
  # app, so it lives in sources.mk and not in a variable someone overrides.
  APP_FREQ_SYS :=
  APP_EXTRA  :=
  APP_VPATH  :=
  APP_DEFS   :=
  APP_CFLAGS :=
  -include apps/$(APP)/sources.mk
  SRCS := $(PORT_APP) $(APP_EXTRA) $(PORT_ALWAYS)
  INC  += -Iapps/$(APP) $(APP_DEFS)
  APP_KIND := port
else ifneq ($(SHARED_APP),)
  # portable app on the contract: extracted engine (core/tv.c) + tb_* shim + shared header.
  # The app is compiled THROUGH tb_shared_main.c, which includes it after core/tv.h: SDCC emits an
  # interrupt vector only when the handler's prototype is visible in the file that defines main(),
  # and a shared app includes only tellyboy.h, so compiled on its own it has no vectors at all.
  SRCS := $(ENGINE) tb_ch559.c tb_shared_main.c $(PORT_ALWAYS)
  INC  += -I$(SHARED) $(CAPS) -DTB_SHARED_APP_FILE='"$(SHARED_APP)"'
  # core/tv.c's three templates and four slots are tv_ring's, at the original engine's addresses
  # (core/tv_engine_config.h asserts the two agree); the text renderer places its image at a fixed
  # byte of the slot, so it needs the slot's address (core/tv_ring.h, TV_RING_LINE_ADDRESS).
  INC  += -DTV_RING_XRAM=0x0400 -DTV_RING_LINE_ADDRESS -DTV_RING_REBAND -DTV_RING_STANDS_ASIDE_FOR_AUDIO
  # SDCC has no weak symbols, so tb_ch559.c is told whether the app implements tb_scanline():
  # an app that includes tellyboy_gfx.h must (that header says so), one that does not, has none.
  TB_APP_USES_GFX := $(if $(shell grep -l 'tellyboy_gfx\.h' $(SHARED_APP)),1,0)
  INC  += -DTB_APP_USES_GFX=$(TB_APP_USES_GFX)
  APP_KIND := shared
else
  APPS_PORT   := $(patsubst apps/%/main.c,%,$(wildcard apps/*/main.c))
  APPS_SHARED := $(patsubst $(SHARED)/apps/%.c,%,$(wildcard $(SHARED)/apps/*.c))
  $(error unknown APP '$(APP)'. This port: $(or $(APPS_PORT),<none>). Shared: $(or $(APPS_SHARED),<none>))
endif

BUILD  := build/$(APP)
RELS   := $(patsubst %.c,$(BUILD)/%.rel,$(notdir $(SRCS)))

# VIDEO TIMING IS GENERATED. SDCC cannot compile shared/video_line_spec.h, so the CH559's version
# of shared/video_timing.c (tools/ch559_video_timing.c) is built with the HOST compiler, run
# against the shared spec table at the CH559 bit clock, and its output header is what every
# engine includes. `make timing` prints the derived table. Host flags: the project's strict set.
HOSTCC        := cc
HOST_CFLAGS   := -std=c99 -Wall -Wextra -Werror -Wshadow -Wundef -Wpointer-arith -Wcast-align \
                 -Wstrict-prototypes -Wmissing-prototypes -Wdouble-promotion -Wvla -Wswitch-enum \
                 -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 -Wnull-dereference \
                 -Wimplicit-fallthrough
GEN_DIR       := $(BUILD)/generated
TIMING_TOOL   := $(BUILD)/ch559_video_timing
TIMING_HEADER := $(GEN_DIR)/ch559_video_timing.h
INC           += -I$(GEN_DIR)
# XRAM split: everything below XRAM_LOC is hand-placed with __at (core/tv_engine_config.h and
# each app's own map); SDCC allocates XRAM_LOC..XRAM_LOC+XRAM_SIZE-1. The engines assert their
# map ends at or below CH559_SDCC_XRAM_LOC, which is this same value.
#
# An app may move the split in its sources.mk (APP_XRAM_LOC / APP_XRAM_SIZE) when its hand-placed
# map needs more room than the default leaves (videofromusbserver's ring of picture lines is 3.5 KB). The two must still end at the part's 6 KB of XRAM, which is asserted below.
XRAM_LOC  := $(or $(APP_XRAM_LOC),0x1100)
XRAM_SIZE := $(or $(APP_XRAM_SIZE),0x0700)
FREQ_SYS  := $(or $(APP_FREQ_SYS),48000000)
CH559_XRAM_BYTES := 6144
ifneq ($(shell expr $$(($(XRAM_LOC) + $(XRAM_SIZE))) \> $(CH559_XRAM_BYTES)),0)
  $(error XRAM_LOC + XRAM_SIZE exceeds the CH559's $(CH559_XRAM_BYTES) bytes of XRAM)
endif
# program flash available to the app: everything below the vendor header's DATA_FLASH_ADDR
# (0xF000; the data flash and then the ROM bootloader at BOOT_LOAD_ADDR 0xF400 sit above it).
CODE_SIZE := 0xF000
# --Werror: SDCC warns by default (it has no -Wall); every warning is a build failure here.
# PACE: maze8bit RUNS FLAT OUT BY DEFAULT, with no corner dwell, so the frame rate reported on
# screen is the rate the device achieves rather than the rate the demo asks for. PACE=watch gives
# back the strolling pace the maze is pleasant to look at.
ifeq ($(PACE),watch)
  PACE_DEFS := -DPACE_PERFORMANCE=0
else
  PACE_DEFS := -DPACE_PERFORMANCE=1
endif
# BUILD OPTIONS A PROGRAM READS, each passed only when given on the command line, so every other
# program's command line is unchanged.
OPTION_DEFS :=
# TORUS_CULL=0 draws every wire of apps/torusmesh's mesh, including the far side. On by default,
# because the culled picture is the one that reads as a torus and is the one that fits a scanline.
ifneq ($(TORUS_CULL),)
  OPTION_DEFS += -DTORUS_CULL=$(TORUS_CULL)
endif
# TORUS_PAINT=0 advances apps/torusmesh's wires but draws none of them. It exists to bisect: whatever
# still appears on screen with the paint switched off did not come from the paint.
ifneq ($(TORUS_PAINT),)
  OPTION_DEFS += -DTORUS_PAINT=$(TORUS_PAINT)
endif
# TORUS_STANDARD=0 pins apps/torusmesh to NTSC and =1 pins it to PAL. Unset, it shows each in turn,
# so one board proves itself on whichever set is in front of it.
ifneq ($(TORUS_STANDARD),)
  OPTION_DEFS += -DTORUS_STANDARD=$(TORUS_STANDARD)
endif
# SAMPLE_BYTES sets how wide one plasma sample is: 2 bytes (4 pixels) or 4 (8). It is the knob the
# late-line counter is read against — the inner loop is three MOVCs and those are 5-7 clocks each.
ifneq ($(SAMPLE_BYTES),)
  OPTION_DEFS += -DSAMPLE_BYTES=$(SAMPLE_BYTES)
endif
# PLASMA_STANDARD=0 pins NTSC and =1 pins PAL; unset, it shows each in turn.
ifneq ($(PLASMA_STANDARD),)
  OPTION_DEFS += -DPLASMA_STANDARD=$(PLASMA_STANDARD)
endif
# -Wp,-Wundef: a name the preprocessor does not know, used in an #if, is an error and not a silent 0
# (a misspelt option would otherwise select the wrong code and say nothing).
CFLAGS := -mmcs51 --model-small --std-c99 --Werror -Wp,-Wundef $(PACE_DEFS) $(OPTION_DEFS) $(APP_CFLAGS) --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC) \
          --code-size $(CODE_SIZE) $(INC) -DFREQ_SYS=$(FREQ_SYS) -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC) \
          -DBUILD_XRAM_LOC=$(XRAM_LOC) -DBUILD_XRAM_SIZE=$(XRAM_SIZE)
VPATH  := core:tb:apps/$(APP):$(SHARED)/apps:$(APP_VPATH):.


build: $(BUILD)/main.bin
	@echo "==> built targets/ch559/$(BUILD)/main.bin  (APP=$(APP), $(APP_KIND))"
# BUILD OPTIONS MUST INVALIDATE THE OBJECTS, AND ON THEIR OWN THEY DO NOT. A variable given on the
# command line touches no file, so `make APP=plasma SAMPLE_BYTES=4` after an ordinary build
# recompiles nothing and reports success while leaving the PREVIOUS setting in the binary. That is
# not hypothetical: the first test of these options produced a byte-identical firmware and read as
# proof that the switch did nothing.
#
# The options are therefore recorded in a stamp file, and the check happens HERE, while the makefile
# is being read, rather than as a rule. A rule would have to make the objects look out of date by
# timestamp, and that was tried and is not dependable: two builds in the same second left the stamp
# no newer than the objects it was supposed to invalidate, so one override rebuilt and the next did
# not. Deleting the objects outright removes the question. It runs before any rule is considered, so
# what make then sees is simply a tree with nothing built in it.
OPTION_STAMP    := $(BUILD)/.build-options
# APP_DEFS is in the stamp because a program's sources.mk may set it from a command-line variable
# (as videofromusbserver's source once was): without it, switching that variable rebuilt nothing and the
# binary stayed the other version (found 2026-12-02).
OPTION_TEXT     := $(strip $(PACE_DEFS) $(OPTION_DEFS) $(APP_CFLAGS) $(APP_DEFS))
OPTION_PREVIOUS := $(strip $(shell cat $(OPTION_STAMP) 2>/dev/null))
ifneq ($(OPTION_PREVIOUS),$(OPTION_TEXT))
  $(shell mkdir -p $(BUILD) && printf '%s\n' '$(OPTION_TEXT)' > $(OPTION_STAMP) \
          && rm -f $(BUILD)/*.rel $(BUILD)/main.ihx $(BUILD)/main.bin)
endif
$(TIMING_TOOL): tools/ch559_video_timing.c core/ch559_clock_tree.h $(SHARED)/video_line_spec.h | $(BUILD)
	@echo "HOSTCC tools/ch559_video_timing.c"
	@$(HOSTCC) $(HOST_CFLAGS) -Icore -I$(SHARED) -o $@ $<
$(TIMING_HEADER): $(TIMING_TOOL)
	@mkdir -p $(GEN_DIR)
	@$(TIMING_TOOL) > $@.tmp && mv $@.tmp $@
# Every object depends on every port header and on this Makefile (coarse, but a header or flag
# edit can no longer leave a stale object behind — the timing gate depends on that).
# sources.mk is in here because it now sets the app's CLOCK and memory map, not just its file list:
# editing it must rebuild, and until this was added it did not.
$(RELS): $(TIMING_HEADER) $(wildcard core/*.h include/*.h apps/$(APP)/*.h apps/$(APP)/sources.mk) Makefile

# An app with a rates.txt (apps/clocktest) also gets a TABLE of per-clock geometry, derived from the
# same shared spec by the same tool, so its firmware cannot run one clock while drawing another's line.
# A program without one (the core/tv.c programs) runs the one plan core/tv.c was written for.
RATE_LIST := $(or $(wildcard apps/$(APP)/rates.txt),core/rates_48mhz.txt)
ifneq ($(RATE_LIST),)
RATE_HEADER := $(GEN_DIR)/ch559_rate_table.h
$(RATE_HEADER): $(TIMING_TOOL) $(RATE_LIST)
	@mkdir -p $(GEN_DIR)
	@$(TIMING_TOOL) --table $(RATE_LIST) > $@.tmp && mv $@.tmp $@
$(RELS): $(RATE_HEADER)
endif
# `make -s APP=<app> print-<VAR>` prints one resolved build variable, so a script can ask the build for
# a value instead of keeping its own copy of it — which is how two copies of a constant start.
print-%:
	@echo "$($*)"

timing: $(TIMING_TOOL)
	@$(TIMING_TOOL) --report
# Every object depends on every header it could see. Without this a header-only edit leaves a
# stale object and the build reports success: the interrupt-vector prototypes added to
# apps/maze8bit/tv_scanout.h silently did not reach apps/cyclebench until its object was deleted.
# The .c files of an APP_VPATH directory too: a program may be another's source under its own name
# (apps/videofromusbstick includes apps/videofromusbserver/main.c).
$(RELS): $(wildcard core/*.h include/*.h apps/$(APP)/*.h $(addsuffix /*.h,$(APP_VPATH)) $(addsuffix /*.c,$(APP_VPATH)))
$(BUILD)/%.rel: %.c | $(BUILD)
	@echo "CC   $<"
	@$(CC) $(CFLAGS) -c $< -o $@
# the shared app is compiled inside tb_shared_main.c, so its object depends on it explicitly
ifeq ($(APP_KIND),shared)
$(BUILD)/tb_shared_main.rel: $(SHARED_APP)
endif
$(BUILD)/main.ihx: $(RELS)
	@echo "LD   $@"
	@$(CC) $(CFLAGS) -o $@ $(RELS)
$(BUILD)/main.bin: $(BUILD)/main.ihx
	@$(PYTHON) tools/ihx2bin.py $< $@
	@$(PYTHON) tools/check_build.py $(BUILD) $(APP)
$(BUILD):
	@mkdir -p $(BUILD)
flash: $(BUILD)/main.bin
	@bash tools/flash.sh $(BUILD)/main.bin

# THE AUDIO RING'S HAND-OVER, TESTED ON THE HOST: a model of core/ch559_audio_sd.c's feed and
# modulator, run under every start delay and speed (core/tests/audio_sd_ring_test.c says what it does
# and does not cover). No APP needed.
audio-sd-test:
	@mkdir -p build/host
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/audio_sd_ring_test core/tests/audio_sd_ring_test.c
	@build/host/audio_sd_ring_test
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/audio_sd_stream_test core/tests/audio_sd_stream_test.c
	@build/host/audio_sd_stream_test

clean:
	@rm -rf build
.PHONY: build flash clean timing audio-sd-test
