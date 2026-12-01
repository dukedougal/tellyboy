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
  # APP_FREQ_SYS lets an app pick its own system clock. Almost every app here runs the historical
  # 48 MHz, so that stays the default and their command lines do not change; apps/teletext needs
  # 56 MHz because its whole design is a 28 MHz serializer (Fsys/2) that divides into the PAL line
  # AND the 6.9375 Mbit/s teletext bit rate with no crystal anywhere. A clock is not a command-line
  # knob: it belongs to the app, so it lives in sources.mk and not in a variable someone overrides.
  APP_FREQ_SYS :=
  # APP_GENERATED_VIDEO_TIMING := 1 asks for $(GEN_DIR)/video_timing_generated.h — see the rule below.
  APP_GENERATED_VIDEO_TIMING :=
  # APP_GCC_MIRROR := 1 asks for `make APP=<app> gcc-check` — see the rule below.
  APP_GCC_MIRROR :=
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
  INC  += -DTV_RING_XRAM=0x0400 -DTV_RING_LINE_ADDRESS -DTV_RING_STANDS_ASIDE_FOR_AUDIO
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
                 -Wstrict-prototypes -Wmissing-prototypes -Wdouble-promotion -Wvla -Wswitch-enum
GEN_DIR       := $(BUILD)/generated
TIMING_TOOL   := $(BUILD)/ch559_video_timing
TIMING_HEADER := $(GEN_DIR)/ch559_video_timing.h
INC           += -I$(GEN_DIR)
# XRAM split: everything below XRAM_LOC is hand-placed with __at (core/tv_engine_config.h and
# each app's own map); SDCC allocates XRAM_LOC..XRAM_LOC+XRAM_SIZE-1. The engines assert their
# map ends at or below CH559_SDCC_XRAM_LOC, which is this same value.
#
# An app may move the split in its sources.mk (APP_XRAM_LOC / APP_XRAM_SIZE) when its hand-placed
# map needs more room than the default leaves — colorstd's sixteen subcarrier line buffers are
# 3.7 KB on their own. The two must still end at the part's 6 KB of XRAM, which is asserted below.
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
# THE COLOUR TESTS' TWO SWITCHES, AS BUILD OPTIONS. apps/colorstd and apps/colorsweep can each run
# with the colour burst removed and with the Start-Of-Frame servo not steering, and both states are
# worth having: no burst is the monochrome reference that shows the raster, the sync and the 1-bit
# patterning as pure luma, and no servo leaves the output on the raw lattice so the servo can be
# judged with it out of circuit. THE STANDARD BUILD HAS BOTH ON, because a colour test that emits
# no burst and steers nothing is not testing colour. Turn one off only to isolate something:
#   make APP=colorsweep COLOUR_BURST=0     the monochrome reference
#   make APP=colorsweep SOF_SERVO=0        the raw lattice, unsteered
# Unset means the app's own default, which is on. Nothing is passed unless it is overridden, so
# every other app's command line is unchanged.
COLOUR_DEFS :=
ifneq ($(COLOUR_BURST),)
  COLOUR_DEFS += -DCOLOUR_BURST_ENABLED=$(COLOUR_BURST)
endif
ifneq ($(SOF_SERVO),)
  COLOUR_DEFS += -DSOF_SERVO_ENABLED=$(SOF_SERVO)
endif
# TORUS_CULL=0 draws every wire of apps/solids' mesh, including the far side. On by default,
# because the culled picture is the one that reads as a torus and is the one that fits a scanline.
ifneq ($(TORUS_CULL),)
  COLOUR_DEFS += -DTORUS_CULL=$(TORUS_CULL)
endif
# TORUS_PAINT=0 advances apps/solids' wires but draws none of them. It exists to bisect: whatever
# still appears on screen with the paint switched off did not come from the paint.
ifneq ($(TORUS_PAINT),)
  COLOUR_DEFS += -DTORUS_PAINT=$(TORUS_PAINT)
endif
# TORUS_STANDARD=0 pins apps/torusmesh to NTSC and =1 pins it to PAL. Unset, it shows each in turn,
# so one board proves itself on whichever set is in front of it.
ifneq ($(TORUS_STANDARD),)
  COLOUR_DEFS += -DTORUS_STANDARD=$(TORUS_STANDARD)
endif
# SAMPLE_BYTES sets how wide one plasma sample is: 2 bytes (4 pixels) or 4 (8). It is the knob the
# late-line counter is read against — the inner loop is three MOVCs and those are 5-7 clocks each.
ifneq ($(SAMPLE_BYTES),)
  COLOUR_DEFS += -DSAMPLE_BYTES=$(SAMPLE_BYTES)
endif
# LATTICE_STANDARD=0 pins NTSC and =1 pins PAL; unset, it shows each in turn.
ifneq ($(LATTICE_STANDARD),)
  COLOUR_DEFS += -DLATTICE_STANDARD=$(LATTICE_STANDARD)
endif
# TTX_PAGE_RATE_TEST=1 replaces apps/teletext's fixed acquisition page with a page-rate ladder: the
# whole page is rebuilt 5, 10, 15 ... frames a second, five seconds a rung, past the transmitter's
# ceiling on purpose so the plateau is visible. The page reports the rate asked for beside the rate
# achieved. Default off, because the fixed page is the one that decoded and is the acquisition control.
# TTX_SEND_LIST_MAX=<n> resizes the waveform pool, which is what decides how many of the field's
# fifteen teletext slots can carry DIFFERENT packets. It is the one number that moves rows-per-field,
# so it is exposed here to be measured rather than debated; check_sdcc_memory.py is the gate on whether
# a given depth fits.
ifneq ($(TTX_SEND_LIST_MAX),)
  COLOUR_DEFS += -DTTX_SEND_LIST_MAX=$(TTX_SEND_LIST_MAX)u
endif
# TTX_STRESS_ALL_ROWS=1 marks the whole page dirty every field, so the measured row rate is the
# TRANSPORT's ceiling rather than the demo's demand. Only meaningful with TTX_PAGE_RATE_TEST.
# VIDEO_RING_DEPTH=<n> resizes the producer/consumer line ring. Each slot is a whole 224-byte line.
# The compiler/fixed xRAM boundary, so the map move of 2d6b11d can be put back where it was.
ifneq ($(COMPILER_XRAM_BASE),)
  COLOUR_DEFS += -DCH559_COMPILER_XRAM_BASE=$(COMPILER_XRAM_BASE)u
endif
ifneq ($(TTX_DEMO_LOOP),)
  COLOUR_DEFS += -DTTX_DEMO_LOOP=$(TTX_DEMO_LOOP)
endif
ifneq ($(TTX_COLOUR_TEST),)
  COLOUR_DEFS += -DTTX_COLOUR_TEST=$(TTX_COLOUR_TEST)
endif
ifneq ($(TTX_ROW_COUNTER),)
  COLOUR_DEFS += -DTTX_ROW_COUNTER=$(TTX_ROW_COUNTER)
endif
ifneq ($(TTX_PAGE_ADVANCE_SLOWDOWN),)
  COLOUR_DEFS += -DTTX_PAGE_ADVANCE_SLOWDOWN=$(TTX_PAGE_ADVANCE_SLOWDOWN)u
endif
ifneq ($(TTX_FORCE_LINK_TABLES),)
  COLOUR_DEFS += -DTTX_FORCE_LINK_TABLES=$(TTX_FORCE_LINK_TABLES)
endif
ifneq ($(TTX_BOOT_BENCHMARK),)
  COLOUR_DEFS += -DTTX_BOOT_BENCHMARK=$(TTX_BOOT_BENCHMARK)
endif
ifneq ($(TTX_DETECT_RACES),)
  COLOUR_DEFS += -DTTX_DETECT_RACES=$(TTX_DETECT_RACES)
endif
ifneq ($(TTX_LEGACY_GLYPH_ROW),)
  COLOUR_DEFS += -DTTX_LEGACY_GLYPH_ROW=$(TTX_LEGACY_GLYPH_ROW)
endif
ifneq ($(TTX_SCAN_BREAK_AT_PAGE),)
  COLOUR_DEFS += -DTTX_SCAN_BREAK_AT_PAGE=$(TTX_SCAN_BREAK_AT_PAGE)
endif
ifneq ($(TTX_RENDER_BLANK_FILL),)
  COLOUR_DEFS += -DTTX_RENDER_BLANK_FILL=$(TTX_RENDER_BLANK_FILL)
endif
ifneq ($(TTX_LEGACY_ROW_BUILD),)
  COLOUR_DEFS += -DTTX_LEGACY_ROW_BUILD=$(TTX_LEGACY_ROW_BUILD)
endif
ifneq ($(TTX_ROLLING_BAND_ROWS),)
  COLOUR_DEFS += -DTTX_ROLLING_BAND_ROWS=$(TTX_ROLLING_BAND_ROWS)u
endif
ifneq ($(TTX_WALK_ONE_ROW),)
  COLOUR_DEFS += -DTTX_WALK_ONE_ROW=$(TTX_WALK_ONE_ROW)
endif
ifneq ($(TTX_HEADER_EVERY_PAGE),)
  COLOUR_DEFS += -DTTX_HEADER_EVERY_PAGE=$(TTX_HEADER_EVERY_PAGE)
endif
ifneq ($(TTX_SELF_TEST_ROWS),)
  COLOUR_DEFS += -DTTX_SELF_TEST_ROWS=$(TTX_SELF_TEST_ROWS)
endif
ifneq ($(TTX_REPEAT_TO_FILL_SLOTS),)
  COLOUR_DEFS += -DTTX_REPEAT_TO_FILL_SLOTS=$(TTX_REPEAT_TO_FILL_SLOTS)
endif
ifneq ($(TTX_RATE_FIRST_GLYPH_ROW),)
  COLOUR_DEFS += -DTTX_RATE_FIRST_GLYPH_ROW=$(TTX_RATE_FIRST_GLYPH_ROW)u
endif
ifneq ($(VIDEO_RING_DEPTH),)
  COLOUR_DEFS += -DVIDEO_RING_DEPTH=$(VIDEO_RING_DEPTH)u
endif
ifneq ($(TTX_STRESS_ALL_ROWS),)
  COLOUR_DEFS += -DTTX_STRESS_ALL_ROWS=$(TTX_STRESS_ALL_ROWS)
endif
ifneq ($(TTX_PAGE_RATE_TEST),)
  COLOUR_DEFS += -DTTX_PAGE_RATE_TEST=$(TTX_PAGE_RATE_TEST)
endif
# PLASMA_STANDARD=0 pins NTSC and =1 pins PAL; unset, it shows each in turn.
ifneq ($(PLASMA_STANDARD),)
  COLOUR_DEFS += -DPLASMA_STANDARD=$(PLASMA_STANDARD)
endif
CFLAGS := -mmcs51 --model-small --std-c99 --Werror $(PACE_DEFS) $(COLOUR_DEFS) $(APP_CFLAGS) --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC) \
          --code-size $(CODE_SIZE) $(INC) -DFREQ_SYS=$(FREQ_SYS) -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC) \
          -DBUILD_XRAM_LOC=$(XRAM_LOC) -DBUILD_XRAM_SIZE=$(XRAM_SIZE)
VPATH  := core:tb:apps/$(APP):$(SHARED)/apps:$(APP_VPATH):.


build: $(BUILD)/main.bin
	@echo "==> built targets/ch559/$(BUILD)/main.bin  (APP=$(APP), $(APP_KIND))"
# BUILD OPTIONS MUST INVALIDATE THE OBJECTS, AND ON THEIR OWN THEY DO NOT. A variable given on the
# command line touches no file, so `make APP=colorsweep COLOUR_BURST=0` after an ordinary build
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
OPTION_TEXT     := $(strip $(PACE_DEFS) $(COLOUR_DEFS) $(APP_CFLAGS))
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
# PER-APP GENERATED VIDEO TIMING. An app that sets APP_GENERATED_VIDEO_TIMING := 1 in its sources.mk
# gets $(GEN_DIR)/video_timing_generated.h: its own tools/gen_video_timing.c runs the tree's SHARED
# timing code (shared/video_timing.c, vtiming_compute_scan) at the app's sample clock and writes the
# line/field/sync/teletext geometry out as #defines.
#
# Why generated rather than computed on the 8051: the firmware needs these as compile-time constants —
# they size fixed xRAM buffers and are checked by static assertions — and an 8051 is in no position to
# derive a broadcast scan at boot. Why per-app rather than the port-wide $(TIMING_HEADER) above: that
# one describes the port's own clock plans for a picture, and this one is parameterised by the app's
# sample clock and carries teletext placement the picture apps have no use for.
#
# The point of the arrangement is that NO timing value is ever typed: change the shared spec or the
# clock and every object that depends on the header rebuilds.
ifeq ($(APP_GENERATED_VIDEO_TIMING),1)
VIDEO_TIMING_GENERATOR := $(BUILD)/host/gen_video_timing
VIDEO_TIMING_HEADER    := $(GEN_DIR)/video_timing_generated.h
$(VIDEO_TIMING_GENERATOR): apps/$(APP)/tools/gen_video_timing.c apps/$(APP)/clock_tree.h \
                           $(SHARED)/video_timing.c $(SHARED)/video_timing.h $(SHARED)/video_line_spec.h
	@mkdir -p $(dir $@)
	@echo "HOSTCC apps/$(APP)/tools/gen_video_timing.c"
	@$(HOSTCC) $(HOST_CFLAGS) -DFREQ_SYS=$(FREQ_SYS) -Iapps/$(APP) -I$(SHARED) \
	    apps/$(APP)/tools/gen_video_timing.c $(SHARED)/video_timing.c -o $@
$(VIDEO_TIMING_HEADER): $(VIDEO_TIMING_GENERATOR)
	@mkdir -p $(GEN_DIR)
	@echo "GEN  $@"
	@$(VIDEO_TIMING_GENERATOR) header > $@.tmp && mv $@.tmp $@
$(RELS): $(VIDEO_TIMING_HEADER)
video-timing: $(VIDEO_TIMING_HEADER)
	@cat $(VIDEO_TIMING_HEADER)
endif

# THE MASKED-INSERT TABLES, generated by asking the shipping renderer. Same arrangement and same reason
# as the timing header above: no sample geometry is ever typed. The generator links the app's own
# teletext.c, so a change to the DDA, the blanking pattern or the packet layout regenerates the tables
# rather than silently invalidating them -- and it VERIFIES all 5120 column/glyph pairs against an
# ordinary render before emitting anything, so a build that succeeds is a build whose tables are right.
ifeq ($(APP_INSERT_TABLES),1)
INSERT_TABLE_GENERATOR := $(BUILD)/host/gen_insert_tables
INSERT_TABLE_HEADER    := $(GEN_DIR)/insert_tables.h
$(INSERT_TABLE_GENERATOR): apps/$(APP)/tools/gen_insert_tables.c apps/$(APP)/teletext.c \
                           apps/$(APP)/teletext.h apps/$(APP)/config.h $(VIDEO_TIMING_HEADER)
	@mkdir -p $(dir $@)
	@echo "HOSTCC apps/$(APP)/tools/gen_insert_tables.c"
	@$(HOSTCC) $(HOST_CFLAGS) -DFREQ_SYS=$(FREQ_SYS) $(APP_CFLAGS) $(APP_DEFS) \
	    -Iapps/$(APP) -I$(GEN_DIR) \
	    apps/$(APP)/tools/gen_insert_tables.c apps/$(APP)/teletext.c -o $@
$(INSERT_TABLE_HEADER): $(INSERT_TABLE_GENERATOR)
	@mkdir -p $(GEN_DIR)
	@echo "GEN  $@"
	@$(INSERT_TABLE_GENERATOR) > $@.tmp && mv $@.tmp $@
$(RELS): $(INSERT_TABLE_HEADER)
insert-tables: $(INSERT_TABLE_HEADER)
	@head -12 $(INSERT_TABLE_HEADER)
else
insert-tables:
	@echo "error: APP=$(APP) does not generate insert tables" >&2; false
endif

ifneq ($(APP_GENERATED_VIDEO_TIMING),1)
video-timing:
	@echo "error: APP=$(APP) does not generate its video timing" >&2; false
endif

# THE GCC MIRROR. Compiles the app's own C sources with the host compiler against a shim over the real
# vendor register header, stubbing only the inline assembly GCC cannot parse. An app opts in with
# APP_GCC_MIRROR := 1 and supplies tools/prepare_gcc_main.py (which makes main.c host-parseable) and
# tools/gcc_build_contract.c (which asserts the build contract).
#
# WHAT IT IS FOR AND WHAT IT IS NOT. It catches what a second, much stricter front end catches:
# unreachable code, uninitialised use, type confusion, contract assertions. It does NOT validate the
# MCS-51 ABI, the SFRs, interrupt entry, fixed-address allocation or the 0xA5 opcode, and it must never
# be mistaken for the SDCC build. That distinction is not academic: this app arrived here with a GCC
# stand-in check that PASSED while the real build did not link, because it needed 209 bytes of the
# 8051's 128-byte direct RAM and a host compiler cannot see that limit. The SDCC build and
# check_sdcc_memory.py are the checks that decide; this one is an extra pair of eyes.
ifeq ($(APP_GCC_MIRROR),1)
HOST_BUILD  := $(BUILD)/gcc
HOST_MAIN   := $(HOST_BUILD)/main_host.c
# -ffreestanding: main() here is `void main(void)`, which a hosted compiler rejects; freestanding C
# places no requirement on main, so nothing has to be switched off to accept it.
HOST_COMMON := $(HOST_CFLAGS) -Os -ffreestanding -fno-builtin \
               -Itools/gcc_compat $(INC) -DFREQ_SYS=$(FREQ_SYS) $(APP_CFLAGS) \
               -DBUILD_XRAM_LOC=$(XRAM_LOC) -DBUILD_XRAM_SIZE=$(XRAM_SIZE) \
               -DHOST_CODE_SIZE=$(CODE_SIZE) -DHOST_MODEL_SMALL=1
# ONLY THE APP'S OWN SOURCES GO THROUGH THE MIRROR, and the reason is the C preprocessor rather than a
# judgement about what is worth checking. A module in core/ reaches the vendor registers with
# `#include "CH559.h"`, and a quoted include searches THE INCLUDING FILE'S OWN DIRECTORY FIRST — so a
# core module finds the real core/CH559.h before tools/gcc_compat/CH559.h, whatever the -I order says,
# and the real one does not parse under a host compiler. main.c escapes that only because it is prepared
# into build/<app>/gcc/ first, where the quote search finds nothing and the -I path decides.
# Shared modules are covered by being compiled by every app that links them under SDCC.
HOST_MIRROR_EXTRA := $(patsubst %.c,$(HOST_BUILD)/%.o,$(notdir $(filter apps/$(APP)/%,$(APP_EXTRA))))

gcc-check: $(HOST_BUILD)/firmware_host_reloc.o
	@echo "==> GCC mirror checked $< (APP=$(APP))"
$(HOST_MAIN): apps/$(APP)/main.c apps/$(APP)/tools/prepare_gcc_main.py $(VIDEO_TIMING_HEADER) | $(HOST_BUILD)
	@echo "PREP $@"
	@$(PYTHON) apps/$(APP)/tools/prepare_gcc_main.py $< $@
$(HOST_BUILD)/main.o: $(HOST_MAIN) $(wildcard apps/$(APP)/*.h) tools/gcc_compat/CH559.h | $(HOST_BUILD)
	@echo "GCC  $(HOST_MAIN)"
	@$(HOSTCC) $(HOST_COMMON) -c $(HOST_MAIN) -o $@
$(HOST_BUILD)/%.o: apps/$(APP)/%.c $(wildcard apps/$(APP)/*.h) $(VIDEO_TIMING_HEADER) | $(HOST_BUILD)
	@echo "GCC  $<"
	@$(HOSTCC) $(HOST_COMMON) -c $< -o $@

$(HOST_BUILD)/build_contract.o: apps/$(APP)/tools/gcc_build_contract.c $(wildcard apps/$(APP)/*.h) \
                                $(VIDEO_TIMING_HEADER) | $(HOST_BUILD)
	@echo "GCC  $<"
	@$(HOSTCC) $(HOST_COMMON) -c $< -o $@
# Relocatable: there is nothing to resolve against a C library, and nothing here is meant to run.
$(HOST_BUILD)/firmware_host_reloc.o: $(HOST_BUILD)/main.o $(HOST_MIRROR_EXTRA) $(HOST_BUILD)/build_contract.o
	@echo "GLD  $@"
	@$(HOSTCC) -r -nostdlib $^ -o $@
$(HOST_BUILD):
	@mkdir -p $(HOST_BUILD)
else
gcc-check:
	@echo "error: APP=$(APP) does not define a GCC mirror (set APP_GCC_MIRROR := 1)" >&2; false
endif

# `make -s APP=<app> print-<VAR>` prints one resolved build variable, so a script can ask the build for
# a value instead of keeping its own copy of it — which is how two copies of a constant start.
print-%:
	@echo "$($*)"

# `make APP=<app> validate` runs whatever host-side checks the app ships, when it ships any. For
# apps/teletext that is the memory fit, the host packet/render tests, the magic-number guard, the GCC
# mirror and the ESP8266 waveform comparison — see apps/teletext/VALIDATION.md. Most apps have none,
# and the target says so rather than silently succeeding, because a validation that passes by doing
# nothing is worse than no validation at all.
APP_VALIDATE := $(wildcard apps/$(APP)/tools/validate_all.sh)
validate:
ifneq ($(APP_VALIDATE),)
	@bash $(APP_VALIDATE)
else
	@echo "error: APP=$(APP) ships no host validation (apps/$(APP)/tools/validate_all.sh)" >&2; false
endif

timing: $(TIMING_TOOL)
	@$(TIMING_TOOL) --report
# Every object depends on every header it could see. Without this a header-only edit leaves a
# stale object and the build reports success: the interrupt-vector prototypes added to
# apps/maze8bit/tv_scanout.h silently did not reach apps/cyclebench until its object was deleted.
$(RELS): $(wildcard core/*.h include/*.h apps/$(APP)/*.h $(addsuffix /*.h,$(APP_VPATH)))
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

clean:
	@rm -rf build
.PHONY: build flash clean timing audio-sd-test video-timing insert-tables gcc-check validate
