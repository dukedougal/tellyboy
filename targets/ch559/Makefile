# CH559 build (SDCC / 8051).  make APP=<name>     — full instructions: BUILD.md
#   - a program         -> apps/<APP>/main.c   (on the public API: tools/check_build.py (j) holds it to that)
#   - a diagnostic      -> diag/<APP>/main.c   (a tool for developing the port, not an example: may reach internals)
APP   ?= hello
COMMA := ,
OPEN_PAREN := (
CC    := sdcc
PYTHON:= python3
SHARED:= ../../shared

# LINKED INTO EVERY PROGRAM: the port's own interrupt exit. Every program has a handler outside register
# bank 0 (the transport's reload interrupt, bank 1; the audio's two), and the library's exit corrupts
# such a handler's R0 (the file says how).
PORT_ALWAYS := core/ch559_interrupt_exit.c core/ch559_startup.c
INC    := -Icore
# THE PUBLIC API THIS PORT IMPLEMENTS (docs/API.md Part IV): the line driver, text, audio, the standard and field
# clock, time, files, the console, and the libraries (integer maths, the CP437 fonts). Only these components' headers
# are on the path, so a program that includes another driver's -- display, scene, keyboard -- fails to
# compile, which is the capability check.
COMPONENTS := ../../components
INC    += -I$(COMPONENTS)/lines/include -I$(COMPONENTS)/text-mode/include -I$(COMPONENTS)/audio-sd/include \
          -I$(COMPONENTS)/video/include -I$(COMPONENTS)/time/include -I$(COMPONENTS)/file/include \
          -I$(COMPONENTS)/console/include -I$(COMPONENTS)/gfx-math/include -I$(COMPONENTS)/font/include \
          -I$(COMPONENTS)/fps/include -I$(COMPONENTS)/surface/include \
          -I$(COMPONENTS)/input/include -I$(COMPONENTS)/storage/include -I$(COMPONENTS)/status-overlay/include
# THIS PORT'S OWN TOOL HEADERS (include/tellyboy/diag/): for its diagnostics only; an example that includes one fails
# tools/check_build.py (j), as one that includes a component's diag header does.
INC    += -Iinclude

# WHERE A PROGRAM IS: apps/<APP> (the examples) or diag/<APP> (the diagnostics); a name is in one or the other. A
# diagnostic of a component (components/<name>/diag/<APP>, the same program on every board) is built from a diag/<APP>
# here that holds only its sources.mk, which names that main.c as APP_MAIN (and its directory in APP_VPATH).
APP_DIR    := $(patsubst %/,%,$(dir $(firstword $(wildcard apps/$(APP)/main.c diag/$(APP)/main.c apps/$(APP)/sources.mk diag/$(APP)/sources.mk))))
PORT_APP   := $(if $(APP_DIR),$(APP_DIR)/main.c)
ifneq ($(PORT_APP),)
  # WHAT A PROGRAM LINKS IS THE APP'S OWN BUSINESS, declared in its sources.mk. This is not
  # tidiness — on this part it decides whether the app fits: internal RAM is 256 bytes, and a
  # module one app needs can cost more DATA and overlay than another app has spare.
  #
  # No sources.mk means no extras, which is the safe default: an app that needs something says so.
  # An app that links a source from ANOTHER app's directory (videofromusbstick links videofromusbserver's
  # stream_player.c) names that directory in APP_VPATH so the pattern rule can find the .c.
  # APP_DEFS is for the few -D values that belong to the APP'S MEMORY MAP rather than to the port:
  # core/ch559_telemetry.c, for one, has to be told where its endpoint buffers go, and only the app
  # that hand-places them knows. Keeping it out of the sources means a shared module never carries a
  # default address that happens to suit one app and silently overlaps another's.
  # APP_CFLAGS is for compiler flags an app needs by DEFAULT, as opposed to a knob someone sets on
  # the command line: maze8bit asks for SDCC's speed settings because its whole job is to finish a
  # frame before the beam does. It is part of the option stamp below, so changing it here rebuilds.
  # A program's clock is its plan (apps/<name>/rates.txt, or a driver's DEFAULT_RATES), read from the generated rate table
  # by the code that depends on it (core/ch559_audio_sd.c asserts every plan is its Fsys); no flag restates it.
  APP_EXTRA  :=
  APP_VPATH  :=
  APP_DEFS   :=
  APP_CFLAGS :=
  APP_MAIN   :=
  -include $(APP_DIR)/sources.mk
  ifneq ($(APP_MAIN),)
    PORT_APP := $(APP_MAIN)
  endif
  # WHAT A PROGRAM DECLARES OR INCLUDES DECIDES WHAT IS BUILT, read by one rule from every source the program compiles
  # of its own (its main.c and the sources of its directory, or of APP_VPATH's, that its sources.mk names) and every
  # header in those directories: program_includes, a #include of a public header however it is spaced; program_declares,
  # a declaration macro used at the start of a line; program_mentions, a name anywhere. Until 2026-12-08 each switch had
  # its own grep of main.c alone, at column 0, and a declaration spaced or in the program's own header was missed.
  PROGRAM_TEXT     := $(PORT_APP) $(filter $(APP_DIR)/% $(addsuffix /%,$(APP_VPATH)),$(APP_EXTRA)) \
                      $(wildcard $(APP_DIR)/*.h $(addsuffix /*.h,$(APP_VPATH)))
  program_includes  = $(shell grep -lE '^[[:space:]]*\#[[:space:]]*include[[:space:]]*<tellyboy/$(1)>' $(PROGRAM_TEXT) 2>/dev/null)
  program_declares  = $(shell grep -lE '^[[:space:]]*$(1)[[:space:]]*[$(OPEN_PAREN)]' $(PROGRAM_TEXT) 2>/dev/null)
  program_mentions  = $(shell grep -lw '$(1)' $(PROGRAM_TEXT) 2>/dev/null)
  # THE STORAGE A PROGRAM DECLARES DECIDES WHAT IS BUILT (docs/API.md Part V, 4): a program that reserves prebuilt
  # lines (tellyboy/lines.h TB_LINES_PREBUILT) gets the producer that can send them; the others do not pay for it.
  ifneq ($(call program_declares,TB_LINES_PREBUILT),)
    APP_DEFS += -DTV_RING_SENDS_PREBUILT -DTB_LINES_PREBUILT_DECLARED
  endif
  # A program that declares a line stream (TB_LINES_STREAM, docs/API.md C12) gets tellyboy's stream renderer
  # (core/tb_lines_stream.c), which sends the transport's blank line for an under-run and so needs the producer that
  # sends a line other than the slot.
  ifneq ($(call program_declares,TB_LINES_STREAM),)
    APP_DEFS += -DTV_RING_SENDS_PREBUILT -DTB_LINES_STREAMED -DTV_RING_NO_SNAPSHOT
    APP_EXTRA += core/tb_lines_stream.c
  endif
  SRCS := $(PORT_APP) $(APP_EXTRA) $(PORT_ALWAYS)
  # tellyboy/video.h (the standard and the field clock) goes with the transport every picture driver here runs on
  ifneq ($(filter core/tv_ring.c,$(SRCS)),)
    SRCS += core/tb_video.c
  endif
  # THE TEXT ENGINE (core/text_ring_render.c) is a renderer on the line renderer contract of its own live page, as the
  # line stream's is: a program that links it gets the contract's producer and no snapshot latch. Its inverted page
  # (core/text_ring_render.h, 1 KB of external RAM) for a program that sets its colors.
  # A PROGRAM WITH BOTH PICTURE DRIVERS (the text driver and the line driver, core/tb_lines.c: demo, 2026-12-09) keeps the
  # line driver's snapshot latch, and the transport sends the lines of whichever holds it (core/tv_ring.h,
  # TV_RING_TEXT_AND_LINES).
  ifneq ($(filter core/text_ring_render.c,$(SRCS)),)
    ifneq ($(filter core/tb_lines.c,$(SRCS)),)
      APP_DEFS += -DTV_RING_LINE_RENDERER -DTV_RING_TEXT_AND_LINES
    else
      APP_DEFS += -DTV_RING_LINE_RENDERER -DTV_RING_NO_SNAPSHOT
    endif
  endif
  ifneq ($(call program_mentions,tb_text_set_colors),)
    APP_DEFS += -DTEXT_RING_INVERSE
  endif
  # text.h's scanline calls (core/tb_text_compose.c) for a program that calls either: 587 bytes of code that every other
  # text program would carry unused (audiotest has 87 bytes of flash to spare, 2026-12-10)
  ifneq ($(filter core/tb_text_ring.c,$(SRCS)),)
    ifneq ($(call program_mentions,tb_text_compose_row)$(call program_mentions,tb_text_scanline_active),)
      SRCS += core/tb_text_compose.c
    endif
    # the numbers (core/tb_text_numbers.c) for a program that calls either: SDCC's 32-bit division comes with them
    ifneq ($(call program_mentions,tb_text_write_unsigned)$(call program_mentions,tb_text_write_signed),)
      SRCS += core/tb_text_numbers.c
    endif
  endif
  # tellyboy/time.h, in a program that includes it (as the prebuilt lines above: what a program declares decides what is
  # built, and on this part its 1.1 KB of code and 40 bytes of external RAM are too dear to give a program that never
  # asks the time): core/tb_time.c and the clock setting told to fold the time at every change (TB_TIME_LINKED,
  # core/ch559_system.c). Timer2 is then tellyboy's.
  # THE FRAME LISTENER (components/surface's frame_listener.c), which every picture driver's present calls, as on every
  # board; and tellyboy/fps.h (components/fps), the frame rate, in a program that includes it, with the time it measures by
  ifneq ($(filter core/tb_text_ring.c core/tb_lines.c,$(SRCS)),)
    APP_VPATH += $(COMPONENTS)/surface/src
    SRCS += frame_listener.c
  endif
  # tellyboy/gfx_math.h (components/gfx-math), in a program that includes it: its sources.txt, every file, the portable
  # reference being what an 8051 runs (the FPU tier compiles to nothing here)
  ifneq ($(call program_includes,gfx_math.h),)
    APP_VPATH += $(COMPONENTS)/gfx-math/src/kernel
    SRCS += gk_ref.c gk_cortexm33_fpu.c gk_selftest.c gk_rows.c
  endif
  # tellyboy/status.h (components/status-overlay), in a program that includes it: drawn through the text page, with no
  # display beside it (its no-display side, status_picture.h), the frame rate it prints (fps) and the kernel tiers'
  # verdict (shared/tb_tier.c); its state in external RAM and its helpers TB_STACK_CALL, so it holds 3 bytes of
  # internal RAM (measured 2026-12-10)
  ifneq ($(call program_includes,status.h),)
    APP_VPATH += $(COMPONENTS)/status-overlay/src ../../shared
    SRCS += status.c status_no_display.c tb_tier.c
  endif
  ifneq ($(call program_includes,fps.h)$(call program_includes,status.h),)
    APP_VPATH += $(COMPONENTS)/fps/src
    SRCS += fps.c
  endif
  # tellyboy/storage.h: core/tb_storage.c, the DataFlash, in a program that includes it
  ifneq ($(call program_includes,storage.h),)
    SRCS += core/tb_storage.c
  endif
  # tellyboy/input.h: core/tb_input.c, the PROG button, in a program that includes it
  ifneq ($(call program_includes,input.h),)
    SRCS += core/tb_input.c
  endif
  ifneq ($(call program_includes,time.h)$(call program_includes,fps.h)$(call program_includes,status.h),)
    SRCS += core/tb_time.c
    APP_DEFS += -DTB_TIME_LINKED
  endif
  # tellyboy/console.h (docs/API.md C5): core/tb_console.c on the telemetry device with its sink. The program's
  # sources.mk places the device's buffers (CH559_TELEMETRY_XRAM) and the console's packet (TB_CONSOLE_XRAM), as it
  # places every DMA buffer.
  ifneq ($(call program_includes,console.h),)
    SRCS += core/tb_console.c $(if $(filter core/ch559_telemetry.c,$(SRCS)),,core/ch559_telemetry.c)
    APP_DEFS += -DCH559_TELEMETRY_SINK
  endif
  INC  += -I$(APP_DIR) $(APP_DEFS)
  # THE INTERRUPT VECTORS OF WHAT A PROGRAM LINKS, put in front of its main.c: SDCC emits a vector only when the
  # handler's prototype is visible in the file that defines main(), and a program on the public API names no port
  # header. Each module with an interrupt declares it in core/<module>_vectors.h, a file that includes nothing and
  # declares only its handlers, so a program sees no internal of the port through it (tools/check_build.py (j)).
  VECTOR_MODULES := tv_ring ch559_audio_sd tb_time ch559_telemetry
  MAIN_CFLAGS := $(foreach module,$(VECTOR_MODULES),$(if $(filter core/$(module).c,$(SRCS)),-Wp$(COMMA)-include$(COMMA)core/$(module)_vectors.h))
else
  $(error unknown APP '$(APP)'. Programs: $(patsubst apps/%/main.c,%,$(wildcard apps/*/main.c)). Diagnostics: $(or $(patsubst diag/%/main.c,%,$(wildcard diag/*/main.c)),<none>))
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
# the sanitizers, as every host test (components/host_tests.mk)
include ../../components/host_tests.mk
HOST_CFLAGS   += $(TB_HOST_SANITIZE)
GEN_DIR       := $(BUILD)/generated
TIMING_TOOL   := $(BUILD)/ch559_video_timing
TIMING_HEADER := $(GEN_DIR)/ch559_video_timing.h
INC           += -I$(GEN_DIR)
# XRAM split: everything below XRAM_LOC is hand-placed with __at (the transport's lines, the text engine's tables and
# each app's own map); SDCC allocates XRAM_LOC..XRAM_LOC+XRAM_SIZE-1. The engines assert their
# map ends at or below CH559_SDCC_XRAM_LOC, which is this same value.
#
# An app may move the split in its sources.mk (APP_XRAM_LOC / APP_XRAM_SIZE) when its hand-placed
# map needs more room than the default leaves (videofromusbserver's ring of picture lines is 3.5 KB). The two must still end at the part's 6 KB of XRAM, which is asserted below.
XRAM_LOC  := $(or $(APP_XRAM_LOC),0x1100)
XRAM_SIZE := $(or $(APP_XRAM_SIZE),0x0700)
CH559_XRAM_BYTES := 6144
ifneq ($(shell expr $$(($(XRAM_LOC) + $(XRAM_SIZE))) \> $(CH559_XRAM_BYTES)),0)
  $(error XRAM_LOC + XRAM_SIZE exceeds the CH559's $(CH559_XRAM_BYTES) bytes of XRAM)
endif
# program flash available to the app: everything below the vendor header's DATA_FLASH_ADDR
# (0xF000; the data flash and then the ROM bootloader at BOOT_LOAD_ADDR 0xF400 sit above it).
CODE_SIZE := 0xF000
# --Werror: SDCC warns by default (it has no -Wall); every warning is a build failure here.
# -Wp,-Wundef: a name the preprocessor does not know, used in an #if, is an error and not a silent 0
# (a misspelt option would otherwise select the wrong code and say nothing).
CFLAGS := -mmcs51 --model-small --std-c99 --Werror -Wp,-Wundef $(APP_CFLAGS) --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC) \
          --code-size $(CODE_SIZE) $(INC) -DCH559_SDCC_XRAM_LOC=$(XRAM_LOC) \
          -DBUILD_XRAM_LOC=$(XRAM_LOC) -DBUILD_XRAM_SIZE=$(XRAM_SIZE)
VPATH  := core:$(APP_DIR):$(APP_VPATH):.


build: $(BUILD)/main.bin
	@echo "==> built targets/ch559/$(BUILD)/main.bin  (APP=$(APP))"
# BUILD OPTIONS MUST INVALIDATE THE OBJECTS, AND ON THEIR OWN THEY DO NOT. A variable given on the
# command line touches no file, so `make APP=<program> SOME_OPTION=1` after an ordinary build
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
OPTION_TEXT     := $(strip $(APP_CFLAGS) $(APP_DEFS))
OPTION_PREVIOUS := $(strip $(shell cat $(OPTION_STAMP) 2>/dev/null))
# The listings go too: an option can change which modules a program links (usbcameragreymic's GREYMIC_REPORT links
# the telemetry or not), and check_build reads every listing in the directory, so a module's listing left from the
# last build was reported as a handler with no vector (found 2026-12-06).
ifneq ($(OPTION_PREVIOUS),$(OPTION_TEXT))
  $(shell mkdir -p $(BUILD) && printf '%s\n' '$(OPTION_TEXT)' > $(OPTION_STAMP) \
          && rm -f $(BUILD)/*.rel $(BUILD)/*.rst $(BUILD)/*.lst $(BUILD)/*.sym $(BUILD)/*.asm $(BUILD)/main.ihx $(BUILD)/main.bin)
endif
$(TIMING_TOOL): tools/ch559_video_timing.c core/ch559_clock_tree.h $(SHARED)/video_line_spec.h $(SHARED)/video_timing.c $(SHARED)/video_timing.h | $(BUILD)
	@echo "HOSTCC tools/ch559_video_timing.c"
	@$(HOSTCC) $(HOST_CFLAGS) -Icore -I$(SHARED) -o $@ $< $(SHARED)/video_timing.c
$(TIMING_HEADER): $(TIMING_TOOL)
	@mkdir -p $(GEN_DIR)
	@$(TIMING_TOOL) > $@.tmp && mv $@.tmp $@
# Every object depends on every port header and on this Makefile (coarse, but a header or flag
# edit can no longer leave a stale object behind — the timing gate depends on that).
# sources.mk is in here because it now sets the app's CLOCK and memory map, not just its file list:
# editing it must rebuild, and until this was added it did not.
$(RELS): $(TIMING_HEADER) $(wildcard core/*.h $(APP_DIR)/*.h $(APP_DIR)/sources.mk) Makefile
# THE PUBLIC HEADERS TOO (components/*/include): a declaration changed there -- tb_lines_send moved from
# internal to external RAM -- left a program's object compiled against the old one, and the linker
# cannot see the difference; the renderer wrote a byte of internal RAM the producer never read.
# Every public header a program can include, read from the include path itself, so a component added to INC is never
# left out here (console.h and gfx_math.h were, until 2026-12-08).
PUBLIC_INCLUDE_DIRS := $(patsubst -I%,%,$(filter -I$(COMPONENTS)/%,$(INC)))
$(RELS): $(wildcard $(addsuffix /tellyboy/*.h,$(PUBLIC_INCLUDE_DIRS)))

# EVERY PROGRAM GETS A TABLE of per-clock geometry, derived from the same shared spec by the same tool, so its firmware
# cannot run one clock while drawing another's line: from its own rates.txt, or its driver's DEFAULT_RATES. There is
# no fallback (the 48 MHz plan went with the 256 x 192 programs, 2026-12-09; the camera player keeps it as its own).
RATE_LIST := $(or $(wildcard $(APP_DIR)/rates.txt),$(DEFAULT_RATES))
RATE_HEADER := $(GEN_DIR)/ch559_rate_table.h
$(RATE_HEADER): $(TIMING_TOOL) $(RATE_LIST)
	@test -n "$(strip $(RATE_LIST))" || { echo "$(APP_DIR) has no rates.txt: every program names its clock plan" >&2; exit 1; }
	@mkdir -p $(GEN_DIR)
	@$(TIMING_TOOL) --table $(RATE_LIST) > $@.tmp && mv $@.tmp $@
$(RELS): $(RATE_HEADER)
# `make -s APP=<app> print-<VAR>` prints one resolved build variable, so a script can ask the build for
# a value instead of keeping its own copy of it — which is how two copies of a constant start.
print-%:
	@echo "$($*)"

timing: $(TIMING_TOOL)
	@$(TIMING_TOOL) --report
# Every object depends on every header it could see. Without this a header-only edit leaves a
# stale object and the build reports success: interrupt-vector prototypes added to a header one program
# shared with another once silently did not reach the second until its object was deleted.
$(RELS): $(wildcard core/*.h $(APP_DIR)/*.h $(addsuffix /*.h,$(APP_VPATH)))
$(BUILD)/%.rel: %.c | $(BUILD)
	@echo "CC   $<"
	@$(CC) $(CFLAGS) -c $< -o $@
# main.c of a program on the public API gets the port's interrupt prototypes put in front of it
$(BUILD)/main.rel: CFLAGS += $(MAIN_CFLAGS)
$(BUILD)/main.ihx: $(RELS)
	@echo "LD   $@"
	@$(CC) $(CFLAGS) -o $@ $(RELS)
$(BUILD)/main.bin: $(BUILD)/main.ihx
	@$(PYTHON) tools/ihx2bin.py $< $@
	@# a build check that fails (j) takes the image with it, so the next make does not find it up to date and pass
	@CH559_CC='$(CC)' CH559_CFLAGS='$(CFLAGS)' CH559_MAIN_CFLAGS='$(MAIN_CFLAGS)' CH559_VPATH='$(VPATH)' \
	  $(PYTHON) tools/check_build.py $(BUILD) $(APP) || { rm -f $@; exit 1; }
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

# THE STICK FILE'S WALK, TESTED ON THE HOST: core/ch559_stick_file.c itself, compiled on the host, reading
# synthetic FAT32 sticks (core/tests/stick_file_test.c says what it checks). No APP needed.
# It is also built against the source before the refill (the commit named below, its 16-run table filled at open)
# and must fail there: that source refuses a film in more than 16 pieces.
STICK_FILE_BEFORE_REFILL := 330c6dc4
STICK_FILE_BEFORE_DIR    := build/host/stick_file_before_refill
stick-file-test:
	@mkdir -p build/host $(STICK_FILE_BEFORE_DIR)
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/stick_file_test core/tests/stick_file_test.c
	@build/host/stick_file_test
	@for f in c h; do git show $(STICK_FILE_BEFORE_REFILL):targets/ch559/core/ch559_stick_file.$$f > $(STICK_FILE_BEFORE_DIR)/ch559_stick_file.$$f; done
	@$(HOSTCC) $(HOST_CFLAGS) -Icore -DSTICK_FILE_SOURCE='"../../$(STICK_FILE_BEFORE_DIR)/ch559_stick_file.c"' -o build/host/stick_file_test_before core/tests/stick_file_test.c
	@! build/host/stick_file_test_before > $(STICK_FILE_BEFORE_DIR)/run.log && echo "stick_file_test: the source before the refill fails, as it must ($$(grep -c FAIL $(STICK_FILE_BEFORE_DIR)/run.log) checks)"

# THE TRANSPORT'S PRODUCER AND ITS HAND-OVER WITH THE RELOAD (core/tests/tv_ring_producer_test.c): with the ring
# filled, with TV_RING_LEAD_LINES 1 and 2, and in the order that would let the reload arm an unwritten slot and
# with the two slot indices before 2026-12-08 (E-STALL), both of which must fail. The lead argument (core/tests/tv_ring_lead_test.c, the one usbcameragreymic is built on): its lead passes,
# the filled ring must fail, and today's renderer passes.
tv-ring-test:
	@mkdir -p build/host
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/tv_ring_producer_test core/tests/tv_ring_producer_test.c
	@build/host/tv_ring_producer_test | tail -1
	@$(HOSTCC) $(HOST_CFLAGS) -DTV_RING_LEAD_LINES=1 -o build/host/tv_ring_producer_test_lead1 core/tests/tv_ring_producer_test.c
	@build/host/tv_ring_producer_test_lead1 | tail -1
	@$(HOSTCC) $(HOST_CFLAGS) -DTV_RING_LEAD_LINES=2 -o build/host/tv_ring_producer_test_lead2 core/tests/tv_ring_producer_test.c
	@build/host/tv_ring_producer_test_lead2 | tail -1
	@$(HOSTCC) $(HOST_CFLAGS) -DTEST_OLD_ROOM_ORDER -o build/host/tv_ring_producer_test_old_order core/tests/tv_ring_producer_test.c
	@! build/host/tv_ring_producer_test_old_order > /dev/null && echo "tv_ring_producer_test: the slot moved on before its address is written fails, as it must"
	@$(HOSTCC) $(HOST_CFLAGS) -DTEST_OLD_INDEX_RULE -o build/host/tv_ring_producer_test_old_rule core/tests/tv_ring_producer_test.c
	@! build/host/tv_ring_producer_test_old_rule > /dev/null && echo "tv_ring_producer_test: the two slot indices before 2026-12-08 (E-STALL) leave the producer a lap behind after a stall, and fail, as they must"
	@$(HOSTCC) $(HOST_CFLAGS) -DTV_RING_LEAD_LINES=2 -o build/host/tv_ring_lead_test core/tests/tv_ring_lead_test.c
	@build/host/tv_ring_lead_test | tail -1
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/tv_ring_lead_test_filled core/tests/tv_ring_lead_test.c
	@! build/host/tv_ring_lead_test_filled > /dev/null && echo "tv_ring_lead_test: odd lines sent from the slot before, with the ring filled, fail, as they must"
	@$(HOSTCC) $(HOST_CFLAGS) -DRING_TEST_NO_ALIAS -o build/host/tv_ring_lead_test_today core/tests/tv_ring_lead_test.c
	@build/host/tv_ring_lead_test_today | tail -1
	@rg -q -U -- '-DTV_RING_LINE_ADDRESS[\s\\]+-DTV_RING_LEAD_LINES=2' apps/usbcameragreymic/sources.mk && echo "tv_ring_lead_test: usbcameragreymic is built with the lead it proves"

# THE TORN-LINE CHECK (tools/tv_ring_torn_test.py): a program's main.bin on the emulator, every line the DMA sends
# compared with what its buffer held when it was armed. Every program here must pass: hello (on the hooks), the line
# renderer contract's programs (maze8bit, torusmesh, plasma, box320 with its prebuilt lines, and cyclebench). Until
# 2026-12-06 the persistent-row source (core/source_rows.c, removed 2026-12-08) tore (47 lines in 4 fields of cyclebench, 108 of
# maze8bit): its two picture buffers were rewritten two rows on, inside the three lines the producer runs ahead; it now
# rotates four (doc/SOLVED-PROBLEMS/source-rows-sent-lines-from-a-buffer-it-was-rewriting.md). The build before
# that fix fails this check.
TORN_TEST_BUILD := build/torn-tests
TORN_TEST_PASSES := hello maze8bit torusmesh plasma box320 cyclebench videofromusbserver
torn-test:
	@mkdir -p $(TORN_TEST_BUILD)
	@for p in $(TORN_TEST_PASSES); do $(MAKE) --no-print-directory -s APP=$$p BUILD=$(TORN_TEST_BUILD)/$$p > $(TORN_TEST_BUILD)/$$p.build.log 2>&1 \
	    || { tail -20 $(TORN_TEST_BUILD)/$$p.build.log; echo "torn-test: the $$p build failed"; exit 1; }; done
	@for p in $(TORN_TEST_PASSES); do $(PYTHON) tools/tv_ring_torn_test.py $(TORN_TEST_BUILD)/$$p > $(TORN_TEST_BUILD)/$$p.log 2>&1 \
	    || { cat $(TORN_TEST_BUILD)/$$p.log; echo "torn-test: $$p FAILED"; exit 1; }; \
	    echo "torn-test: $$(head -1 $(TORN_TEST_BUILD)/$$p.log)"; done

# THE LINE RENDERER CONTRACT'S PRODUCER WITH ITS INTERRUPTS LIVE (tools/tv_ring_contract_test.py): each contract
# program's main.bin in the emulator, the interrupted program's context (DPS, both data pointers, A, B, PSW, bank 0)
# scrambled at every producer entry and checked at its return, the renderer leaving DPS raised and another bank
# selected at every return, every armed line against an undisturbed run, and a stall inside the renderer (late, not
# missed) and before it (missed).
CONTRACT_TEST_BUILD := build/contract-tests
CONTRACT_TEST_PROGRAMS := border cube cubeshaded plasma maze8bit torusmesh box320 grayscaletest videofromusbserver
contract-test:
	@mkdir -p $(CONTRACT_TEST_BUILD)
	@for p in $(CONTRACT_TEST_PROGRAMS); do $(MAKE) --no-print-directory -s APP=$$p BUILD=$(CONTRACT_TEST_BUILD)/$$p > $(CONTRACT_TEST_BUILD)/$$p.build.log 2>&1 \
	    || { tail -20 $(CONTRACT_TEST_BUILD)/$$p.build.log; echo "contract-test: the $$p build failed"; exit 1; }; done
	@for p in $(CONTRACT_TEST_PROGRAMS); do $(PYTHON) tools/tv_ring_contract_test.py $(CONTRACT_TEST_BUILD)/$$p > $(CONTRACT_TEST_BUILD)/$$p.log 2>&1 \
	    || { cat $(CONTRACT_TEST_BUILD)/$$p.log; echo "contract-test: $$p FAILED"; exit 1; }; \
	    echo "contract-test: $$(head -1 $(CONTRACT_TEST_BUILD)/$$p.log)"; done

# THE TIMING RE-VERIFIED (CLAUDE.md: every change to a transport, clock or line structure): each program's main.bin in the
# emulator, every line the DMA sends decoded and measured against the geometry its generated rate table derived from the
# shared timing source (tools/timing_capture.py says how), for TIMING_TEST_FIELDS whole fields. Every program in
# programs.txt but those TIMING_TEST_EXCLUDED names.
TIMING_TEST_BUILD    := build/timing-tests
TIMING_TEST_FIELDS   := 4
TIMING_TEST_PROGRAMS := $(filter-out $(TIMING_TEST_EXCLUDED),$(shell awk '!/^[\#@]/ && NF {print $$1}' programs.txt))
timing-test:
	@mkdir -p $(TIMING_TEST_BUILD)
	@for p in $(TIMING_TEST_PROGRAMS); do $(MAKE) --no-print-directory -s APP=$$p BUILD=$(TIMING_TEST_BUILD)/$$p > $(TIMING_TEST_BUILD)/$$p.build.log 2>&1 \
	    || { tail -20 $(TIMING_TEST_BUILD)/$$p.build.log; echo "timing-test: the $$p build failed"; exit 1; }; done
	@for p in $(TIMING_TEST_PROGRAMS); do $(PYTHON) tools/timing_capture.py $(TIMING_TEST_BUILD)/$$p $(TIMING_TEST_FIELDS) > $(TIMING_TEST_BUILD)/$$p.log 2>&1 \
	    || { cat $(TIMING_TEST_BUILD)/$$p.log; echo "timing-test: $$p FAILED"; exit 1; }; \
	    echo "timing-test: $$p: $$(tail -1 $(TIMING_TEST_BUILD)/$$p.log)"; done

# THE HOST TESTS, all of them: the gate to run before a commit that touches core/ or the camera programs (BUILD.md).
# telemetry_post_test is also built in the order it replaced, which must fail. greymic-tests (below) builds the camera
# programs with SDCC and runs them in the emulator. No APP needed.
HOST_TESTS := audio-sd-test stick-file-test tv-ring-test snapshot-test stream-test time-test torn-test contract-test timing-test greymic-tests text-behaviour-test
host-tests: $(HOST_TESTS)
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/telemetry_post_test core/tests/telemetry_post_test.c
	@build/host/telemetry_post_test
	@$(HOSTCC) $(HOST_CFLAGS) -DTELEMETRY_POST_OLD_ORDER -o build/host/telemetry_post_test_old core/tests/telemetry_post_test.c
	@! build/host/telemetry_post_test_old > /dev/null && echo "telemetry_post_test: the old order fails, as it must"
	@$(HOSTCC) $(HOST_CFLAGS) -Wconversion -I apps/usbcameragreymic -o build/host/mic_resampler_test apps/usbcameragreymic/tests/mic_resampler_test.c
	@build/host/mic_resampler_test
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/banding_test apps/usbcameragreymic/tests/banding_test.c -lm
	@build/host/banding_test
	@rg -q -- '^    banding_filter_set\(clkrc\);' apps/usbcameragreymic/ov534_camera.c && echo "banding_test: camera_start sets the banding filter it proves"

# THE CAMERA PROGRAMS' EMULATOR TESTS: the real main.bin of each build the tests need, run in tools/ch559_emulate.py
# and checked against a model or an invariant (each test's docstring says which). Each build goes to its own
# directory under GREYMIC_TEST_BUILD, so build/usbcameragreymic is left as it was. A test's full output is in
# GREYMIC_TEST_BUILD/<test>.log; its last line is printed. No APP needed.
# Every test in apps/usbcameragreymic/tests is run here (dither_cost.py is part of dither_equivalence). The tests of
# replaced code and the measuring instruments that checked nothing were removed 2026-12-08; each is at its tag.
GREYMIC_TEST_BUILD := build/greymic-tests
GREYMIC_TESTS      := apps/usbcameragreymic/tests
# trace_reader_test plots with matplotlib, at the version it was written against; usbcameragreymic_read.py's pyusb it stubs
GREYMIC_PLOT_PYTHON := uv run --no-project --quiet --with matplotlib==3.11.2 python3
GREYMIC_BUILD = $(MAKE) --no-print-directory -s APP=$(1) BUILD=$(GREYMIC_TEST_BUILD)/$(2) $(3) > $(GREYMIC_TEST_BUILD)/$(2).build.log 2>&1 \
                || { tail -20 $(GREYMIC_TEST_BUILD)/$(2).build.log; echo "greymic-tests: the $(2) build failed"; exit 1; }
GREYMIC_RUN = run() { name=$$1; shift; log=$(GREYMIC_TEST_BUILD)/$$name.log; \
                if "$$@" > $$log 2>&1; then echo "$$name: $$(tail -1 $$log)"; \
                else tail -20 $$log; echo "$$name: FAILED (the whole output: $$log)"; return 1; fi; }; run
# THE CH559'S TEXT DRIVER AGAINST EVERY OTHER BOARD'S (core/tests/text_behaviour.c): one script of text.h calls, run on
# the host against core/tb_text_ring.c and against components/text-mode's shared driver (the same 40 x 25, mono, no
# surface), the page and the cursor printed after every step; the two outputs must be identical. Not blind: the shared
# driver built without its scroll (the CH559's newline rule until 2026-12-10) must differ.
TEXT_SHARED_DIR := $(COMPONENTS)/text-mode
TEXT_SHARED_SRC := $(addprefix $(TEXT_SHARED_DIR)/,src/kernel/tk_ref.c src/kernel/charrow.c src/text_grid.c src/text_api.c \
                   src/font2.c src/kernel/leaves_selftest.c src/kernel/charrow_refleaves.c src/kernel/xtab.c \
                   arch/textrow_seam.c src/surface/sf_none.c tests/host_video_fields.c) $(COMPONENTS)/surface/src/frame_listener.c
TEXT_SHARED_FLAGS := -std=c11 -O2 -Wall -Wextra -Werror $(TB_HOST_SANITIZE) -I$(TEXT_SHARED_DIR)/include -I$(TEXT_SHARED_DIR)/src \
                     -I$(COMPONENTS)/surface/include -I$(COMPONENTS)/video/include -DTB_TEXT_PIC_W=320u -DTB_TEXT_COLS=40u -DTB_TEXT_ROWS=25u \
                     -DTB_TEXT_GLYPH_W=8u -DTB_TEXT_DEST=1u -DSURFACE_NONE=1
text-behaviour-test:
	@mkdir -p build/host
	@$(HOSTCC) -std=c11 -O2 -Wall -Wextra -Werror $(TB_HOST_SANITIZE) -I$(TEXT_SHARED_DIR)/include -I$(COMPONENTS)/surface/include \
	   -I$(COMPONENTS)/video/include -include core/tests/text_behaviour_ch559_shim.h -o build/host/text_behaviour_ch559 \
	   core/tests/text_behaviour.c core/tests/text_behaviour_ch559.c core/tb_text_ring.c $(COMPONENTS)/surface/src/frame_listener.c \
	   $(TEXT_SHARED_DIR)/tests/host_video_fields.c
	@$(HOSTCC) $(TEXT_SHARED_FLAGS) -o build/host/text_behaviour_shared \
	   core/tests/text_behaviour.c core/tests/text_behaviour_shared.c $(TEXT_SHARED_SRC)
	@$(HOSTCC) $(TEXT_SHARED_FLAGS) -DTB_TEXT_SCROLL=0 -o build/host/text_behaviour_shared_noscroll \
	   core/tests/text_behaviour.c core/tests/text_behaviour_shared.c $(TEXT_SHARED_SRC)
	@build/host/text_behaviour_ch559 > build/host/text_behaviour_ch559.txt
	@build/host/text_behaviour_shared > build/host/text_behaviour_shared.txt
	@build/host/text_behaviour_shared_noscroll > build/host/text_behaviour_shared_noscroll.txt
	@if diff -q build/host/text_behaviour_shared.txt build/host/text_behaviour_shared_noscroll.txt > /dev/null; then \
	   echo "text-behaviour-test: a driver without its scroll compared equal: the script is blind"; exit 1; fi
	@diff -u build/host/text_behaviour_shared.txt build/host/text_behaviour_ch559.txt \
	   && echo "text-behaviour-test: the CH559's text driver and the shared driver agree on every step"

greymic-tests:
	@mkdir -p $(GREYMIC_TEST_BUILD)
	@$(call GREYMIC_BUILD,usbcameragreymic,production,)
	@$(call GREYMIC_BUILD,usbcameragreymic,report,GREYMIC_REPORT=1)
	@$(call GREYMIC_BUILD,usbcameragreymic,capture,GREYMIC_CAPTURE=1)
	@$(call GREYMIC_BUILD,usbcameragreymic,dark-trace,GREYMIC_DARK_TRACE=1)
	@$(call GREYMIC_BUILD,usbcameragreymic,timings,GREYMIC_TIMINGS=1)
	@# the production build (the default) keeps no statistics: the tests that read them run on the report build, and the
	@# arithmetic they check runs on both
	@$(GREYMIC_RUN) mic_packet_test $(PYTHON) $(GREYMIC_TESTS)/mic_packet_test.py $(GREYMIC_TEST_BUILD)/report
	@$(GREYMIC_RUN) mic_packet_test_production $(PYTHON) $(GREYMIC_TESTS)/mic_packet_test.py $(GREYMIC_TEST_BUILD)/production --production
	@$(GREYMIC_RUN) capture_test $(PYTHON) $(GREYMIC_TESTS)/capture_test.py $(GREYMIC_TEST_BUILD)/capture
	@$(GREYMIC_RUN) dither_equivalence $(PYTHON) $(GREYMIC_TESTS)/dither_equivalence.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) dither_interrupt_test $(PYTHON) $(GREYMIC_TESTS)/dither_interrupt_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) dptr1_ownership_test $(PYTHON) $(GREYMIC_TESTS)/dptr1_ownership_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) dptr1_ownership_test_report $(PYTHON) $(GREYMIC_TESTS)/dptr1_ownership_test.py $(GREYMIC_TEST_BUILD)/report
	@$(GREYMIC_RUN) bank2_reservation_test $(PYTHON) $(GREYMIC_TESTS)/bank2_reservation_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) bank2_reservation_test_report $(PYTHON) $(GREYMIC_TESTS)/bank2_reservation_test.py $(GREYMIC_TEST_BUILD)/report
	@$(GREYMIC_RUN) start_survival_test $(PYTHON) $(GREYMIC_TESTS)/start_survival_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) start_survival_test_report $(PYTHON) $(GREYMIC_TESTS)/start_survival_test.py $(GREYMIC_TEST_BUILD)/report
	@# start_screen_test runs 3 simulated seconds each (about 90 s here): the player's name, then no camera
	@$(GREYMIC_RUN) start_screen_test $(PYTHON) $(GREYMIC_TESTS)/start_screen_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) start_screen_test_report $(PYTHON) $(GREYMIC_TESTS)/start_screen_test.py $(GREYMIC_TEST_BUILD)/report
	@$(GREYMIC_RUN) levels_model_test $(PYTHON) $(GREYMIC_TESTS)/levels_model_test.py $(GREYMIC_TEST_BUILD)/production
	@$(GREYMIC_RUN) smoothing_wrap_test $(PYTHON) $(GREYMIC_TESTS)/smoothing_wrap_test.py $(GREYMIC_TEST_BUILD)/production --expect-fixed
	@$(GREYMIC_RUN) level_second_test $(PYTHON) $(GREYMIC_TESTS)/level_second_test.py $(GREYMIC_TEST_BUILD)/report
	@$(GREYMIC_RUN) level_second_test_production $(PYTHON) $(GREYMIC_TESTS)/level_second_test.py $(GREYMIC_TEST_BUILD)/production --production
	@# row_begin_test's qqvga form checks the build against the formula; it reads only its second build
	@$(GREYMIC_RUN) row_begin_test $(PYTHON) $(GREYMIC_TESTS)/row_begin_test.py $(GREYMIC_TEST_BUILD)/production $(GREYMIC_TEST_BUILD)/production qqvga
	@# sof_gap_test measures; it is run with the microphone packet's worst cost from mic_packet_test's own run
	@$(GREYMIC_RUN) sof_gap_test $(PYTHON) $(GREYMIC_TESTS)/sof_gap_test.py $(GREYMIC_TEST_BUILD)/production \
	    $$(sed -n 's/.*cycles a packet [0-9]*\.\.\([0-9]*\) .*/\1/p' $(GREYMIC_TEST_BUILD)/mic_packet_test_production.log) qqvga
	@$(GREYMIC_RUN) trace_test $(PYTHON) $(GREYMIC_TESTS)/trace_test.py $(GREYMIC_TEST_BUILD)/production $(GREYMIC_TEST_BUILD)/dark-trace
	@$(GREYMIC_RUN) cheap_gap_test $(PYTHON) $(GREYMIC_TESTS)/cheap_gap_test.py $(GREYMIC_TEST_BUILD)/timings
	@$(GREYMIC_RUN) gaps_test $(PYTHON) $(GREYMIC_TESTS)/gaps_test.py $(GREYMIC_TEST_BUILD)/timings
	@$(GREYMIC_RUN) handler_test $(PYTHON) $(GREYMIC_TESTS)/handler_test.py $(GREYMIC_TEST_BUILD)/timings
	@$(GREYMIC_RUN) trace_reader_test $(GREYMIC_PLOT_PYTHON) $(GREYMIC_TESTS)/trace_reader_test.py
	@# the production build left running: three simulated minutes of its long-lived state (about 5 minutes here)
	@$(GREYMIC_RUN) soak_test $(PYTHON) $(GREYMIC_TESTS)/soak_test.py $(GREYMIC_TEST_BUILD)/production 180

clean:
	@rm -rf build
# tellyboy/time.h's HAND-OVER, TESTED ON THE HOST: the Timer2 wrap count read whole against a counter that moves and an
# interrupt that waits (core/tests/tb_time_test.c), and the reading without its pending wrap, which must fail.
time-test:
	@mkdir -p build/host
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -o build/host/tb_time_test core/tests/tb_time_test.c
	@build/host/tb_time_test
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -DTEST_WITHOUT_PENDING_WRAP -DRUNS=2000u -o build/host/tb_time_test_without core/tests/tb_time_test.c
	@if build/host/tb_time_test_without > /dev/null; then echo "time-test: the reading without its pending wrap passed: the test is blind"; exit 1; \
	 else echo "time-test: the reading without its pending wrap fails, as it must"; fi

# THE LINE RENDERER'S SNAPSHOT HAND-OVER, TESTED ON THE HOST under every interleaving of a main program
# and a producer (core/tests/tv_snapshot_test.c says what it checks). No APP needed.
snapshot-test:
	@mkdir -p build/host
	@$(HOSTCC) $(HOST_CFLAGS) -o build/host/tv_snapshot_test core/tests/tv_snapshot_test.c
	@build/host/tv_snapshot_test

# THE LINE STREAM'S HAND-OVER, TESTED ON THE HOST under every interleaving of a main program and a producer
# (core/tests/tb_lines_stream_test.c says what it checks), and built twice more in the orders that must fail: dropped
# lines not blanked (a stale line shown) and the count published before the lines are written; then once more with the
# 320 x 200 players' main program, whose packets end part way through a line (TEST_PART_LINES).
stream-test:
	@mkdir -p build/host
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -o build/host/tb_lines_stream_test core/tests/tb_lines_stream_test.c
	@build/host/tb_lines_stream_test
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -DTEST_WITHOUT_BLANKING -o build/host/tb_lines_stream_test_unblanked core/tests/tb_lines_stream_test.c
	@! build/host/tb_lines_stream_test_unblanked > /dev/null && echo "stream-test: dropped lines left unblanked fail, as they must"
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -DTEST_PUBLISH_FIRST -o build/host/tb_lines_stream_test_publish_first core/tests/tb_lines_stream_test.c
	@! build/host/tb_lines_stream_test_publish_first > /dev/null && echo "stream-test: the count published before the lines fails, as it must"
	@$(HOSTCC) $(HOST_CFLAGS) -O2 -DTEST_PART_LINES -o build/host/tb_lines_stream_test_part_lines core/tests/tb_lines_stream_test.c
	@build/host/tb_lines_stream_test_part_lines

.PHONY: build flash clean timing timing-test time-test audio-sd-test stick-file-test tv-ring-test torn-test host-tests greymic-tests snapshot-test contract-test stream-test

