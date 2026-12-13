#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run usbcameragreymic's mic_packet (camera-audio-g3) in the CH559 emulator over packets of a known signal and compare
every sample it puts in the sound ring with a Python model of the same arithmetic (g8r: the frame sum >> 4, the high-pass,
the limiter, the Q16 linear resampler, the steering of mic_steer.h). Also prints the cycles a packet.
    python3 mic_packet_test.py BUILD_DIR [CAP] [--production]
--production: the production build (GREYMIC_REPORT unset), which keeps no statistics: every sample, the gain, the
expander and the step are still checked against the model; the counts the report build keeps are not.
"""
import glob, math, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E

PRODUCTION = '--production' in sys.argv
if PRODUCTION: sys.argv.remove('--production')
build = sys.argv[1]
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m:
            sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
# (the DPTR1 rule: tests/dptr1_ownership_test.py, a static proof over every interrupt path, g7k)
SENTINEL, USB_RX_LEN, SILENCE = 0xFFF0, 0xD1, 128
SLOT = int(re.search(r'-DLIVE_MIC_SLOT_XRAM=0x([0-9A-F]+)', open(os.path.join(HERE, '..', 'sources.mk')).read()).group(1), 16)
PAGE = int(re.search(r'-DMIC_SOUND_PAGE=0x([0-9A-F]+)', open(os.path.join(HERE, '..', 'sources.mk')).read()).group(1), 16)
_steer = open(os.path.join(HERE, '..', 'mic_steer.h')).read()
RATE_X10 = int(re.search(r'#define MIC_RATE_X10\s+(\d+)ul', _steer).group(1))
DOWN = int(re.search(r'#define STEER_CLAMP_DOWN\s+(\d+)', _steer).group(1))
OUT_X10 = 77922
NOMINAL = 65536 + int((65536 * (RATE_X10 - OUT_X10) + (OUT_X10 // 2 if RATE_X10 >= OUT_X10 else -(OUT_X10 // 2))) / OUT_X10)
ONE, AVG_SHIFT = 65536, 4
TARGET = int(re.search(r'#define FILL_TARGET\s+(\d+)', _steer).group(1))
GAIN = int(re.search(r'#define STEER_GAIN\s+(\d+)', _steer).group(1))
ISHIFT = int(re.search(r'#define STEER_INTEGRAL_SHIFT\s+(\d+)', _steer).group(1))
MEASURE_MS = int(re.search(r'#define RATE_MEASURE_MS\s+(\d+)u', _steer).group(1))
UP = int(re.search(r'#define STEER_CLAMP_UP\s+(\d+)', _steer).group(1))
HP_SHIFT, LIMIT_MAX = 4, 4


def x16(name, v):
    a = sym[name]; mach.xram[a] = v & 0xFF; mach.xram[a + 1] = (v >> 8) & 0xFF


def x8(name, v): mach.xram[sym[name]] = v & 0xFF


def call(name):
    mach.pc = sym[name]
    mach.sfr[E.SFR_SP] = 0xB0                      # above the program's internal RAM, as its SSEG is
    mach.push(SENTINEL & 0xFF); mach.push(SENTINEL >> 8)
    before = mach.cycles_max
    mach.run_until(lambda m: m.pc == SENTINEL, 2_000_000)
    return mach.cycles_max - before


# the firmware's state as mic_start leaves it
# THE START (camera-audio-g6): released, the boost over, so the steering is the model's from the first packet
_mk = open(os.path.join(HERE, '..', 'sources.mk')).read()
_telemetry = int(re.search(r'-DCH559_TELEMETRY_XRAM=0x([0-9A-F]+)', _mk).group(1), 16)
START_STATE = _telemetry + 128 - 1                 # MIC_START_OFFSET: the region's end less mic_start_state_t (its phase)
WAITING, MEASURING, RELEASED = 0, 1, 2
mach.xram[START_STATE] = RELEASED
FAST = 0x10                                        # THE LEVEL'S FAST STATE in register bank 2 (g7i): dc[3], peak, sum[2], gain, gate
for i in range(8): mach.iram[FAST + i] = 0
GAIN_START, GAIN_UNITY = 32, 16                   # g8r: unity 16, start +6 dB (mic_sound.c THE GAIN)
mach.iram[FAST + 6] = GAIN_START
x16('_mic_resample_position', 0); x16('_mic_resample_step', NOMINAL & 0xFFFF)
x8('_mic_resample_whole', 0); x8('_mic_resample_step_whole', NOMINAL >> 16)
x8('_mic_resample_previous', SILENCE); x8('_mic_resample_last', SILENCE)
x16('_mic_steer_state', TARGET << AVG_SHIFT)       # the union's run.fill_average, then run.integral (mic_sound.c)
for i in range(4): mach.xram[sym['_mic_steer_state'] + 2 + i] = 0
mach.iram[sym['_audio_stream_page']] = PAGE
mach.iram[sym['_audio_stream_read']] = 0
mach.iram[sym['_audio_stream_write']] = 0
# THE LEVEL's state (mic_sound.h mic_level_t, in main.c's report buffer) as mic_start leaves it
LEVEL = sym['_report']
for i in range(40): mach.xram[LEVEL + i] = 0
EXPANDER_MEAN, EXPANDER_STEPS, GAIN_CLOSED = 12, 16, 1   # g8x: the expander's threshold until a floor is measured
mach.xram[LEVEL + 6] = GAIN_START; mach.xram[LEVEL + 19] = 0xFF; mach.xram[LEVEL + 20] = 0xFF
mach.xram[LEVEL + 26] = GAIN_START; mach.xram[LEVEL + 27] = 255   # gain_max, gain_cap (none until a floor)
mach.xram[LEVEL + 3] = EXPANDER_MEAN; mach.iram[FAST + 7] = GAIN_CLOSED   # the expander turned down (index 0)
STEPS_GATE, ATTACK_PEAK, ATTACK_SHIFT, RELEASE_PACKETS, RELEASE_PEAK, GAIN_MAX, HELD = 8, 112, 3, 128, 64, 255, 0x1FFF
CAP = int(sys.argv[2]) if len(sys.argv) > 2 else 255   # a cap to test THE CAP (written to gain_cap)
mach.xram[LEVEL + 27] = CAP
STEER_EVERY = int(re.search(r'#define STEER_EVERY_PACKETS\s+(\d+)u', _steer).group(1))


def s16(v): return ((v + 0x8000) & 0xFFFF) - 0x8000
def s24(v): return ((v + 0x800000) & 0xFFFFFF) - 0x800000


class Model:
    def __init__(s):
        s.dc = 0; s.pos = 0; s.whole = 0; s.step = NOMINAL; s.prev = SILENCE; s.last = SILENCE
        s.avg = TARGET << AVG_SHIFT; s.integral = 0
        s.gain = GAIN_START; s.gate = GAIN_CLOSED; s.index = 0; s.expanded = 0; s.release = 0; s.peak = 0; s.abs_sum = 0
        s.gain_min = s.gain_max = GAIN_START; s.attacks = 0; s.frames = 0

    def level(s, total):                            # mic_packet 600$ and THE LEVEL (660$)
        v = s16((total + 8) >> 4)                   # rounded: the sum / 16 (g8r)
        d = s24((v << 8) - s.dc)                    # the high-pass, per sample
        out = s16((d + 0x80) >> 8)
        s.dc = s24(s.dc + out)
        mag = -out if out < 0 else out
        s.abs_sum += min(mag, HELD)
        q = (mag * s.gain + 64) >> 7
        lv = 127 if q >= 128 else q
        s.peak = max(s.peak, lv)                    # the output peak, before the gate (g8r)
        if s.gate: lv = (lv * s.gate + 128) >> 8        # g8x: the expander's gain / 256; 0 passes
        if out < 0: lv = -lv
        return (lv & 0xFF) ^ 0x80

    def control(s, frames):                         # mic_sound.c level_control (g8r)
        if s.peak > ATTACK_PEAK:
            s.gain -= s.gain >> ATTACK_SHIFT; s.release = 0; s.attacks += 1; s.gain_min = min(s.gain_min, s.gain)
        elif s.peak >= RELEASE_PEAK:
            s.release = 0
        else:
            s.release += 1
            if s.release >= RELEASE_PACKETS:
                s.release = 0
                s.gain = min(GAIN_MAX, s.gain + max(1, s.gain >> 4))
        if s.gain >= CAP:
            s.gain = CAP; s.gain_min = min(s.gain_min, s.gain)
        s.gain_max = max(s.gain_max, s.gain)
        threshold = EXPANDER_MEAN * frames               # THE EXPANDER (g8x)
        q = EXPANDER_STEPS if s.abs_sum >= threshold else (s.abs_sum * EXPANDER_STEPS) // threshold
        if s.index < q: s.index += 1
        elif s.index > q: s.index -= 1
        s.gate = 0 if s.index == EXPANDER_STEPS else max(GAIN_CLOSED, s.index * s.index)
        if s.index != EXPANDER_STEPS: s.expanded += 1
        s.peak = 0; s.abs_sum = 0

    def resample(s, current, ring):                # 670$-677$: the step may pass one input
        while s.whole == 0:
            f = s.pos >> 8
            if current >= s.prev: out = s.prev + (((current - s.prev) * f + 0x80) >> 8)
            else: out = s.prev - (((s.prev - current) * f + 0x80) >> 8)
            ring.append(out & 0xFF); s.last = out & 0xFF
            n = s.pos + (s.step & 0xFFFF); s.pos = n & 0xFFFF
            s.whole += (n >> 16) + (s.step >> 16)
        s.whole -= 1
        s.prev = current

    def steer(s, fill):
        s.avg = s.avg + (((fill << AVG_SHIFT) - s.avg) >> AVG_SHIFT)
        s.steer_count = getattr(s, 'steer_count', 0) + 1
        if s.steer_count < STEER_EVERY: return                         # the step every STEER_EVERY_PACKETS packets
        s.steer_count = 0
        e = s.avg - (TARGET << AVG_SHIFT)                                # x 16 (mic_steer.h, g6's arithmetic)
        s.integral = max(-(DOWN << ISHIFT), min(DOWN << ISHIFT, s.integral + (e >> AVG_SHIFT)))
        c = ((e * GAIN) >> AVG_SHIFT) + (s.integral >> ISHIFT)
        s.step = NOMINAL + max(-DOWN, min(UP, c))


model = Model()
ring_model = []
write = 0
mismatches, cycles, packets = 0, [], 500
phase = 0.0
for p in range(packets):
    length = (64, 64, 48, 64, 32)[p % 5]
    frames = length // 8
    amplitude = 800 if p < 200 else (8000 if p < 260 else (20000 if p < 300 else 20))   # speech, loud (the AGC), very loud (magnitudes past 256), quiet (the gate closes)
    slot = SLOT
    totals = []
    for f in range(frames):
        phase += 2 * math.pi * 440 / (RATE_X10 / 10)
        v = int(amplitude * math.sin(phase)) + (p % 3) * 5 + (900 if p < 100 else 0)   # and a DC offset at first, as usbcameramic a4 measured
        for c in range(4):
            sample = (v + c) & 0xFFFF
            mach.xram[slot + 8 * f + 2 * c] = sample & 0xFF; mach.xram[slot + 8 * f + 2 * c + 1] = sample >> 8
        totals.append(sum(((v + c + 0x8000) & 0xFFFF) - 0x8000 for c in range(4)))
    mach.sfr[USB_RX_LEN] = length; x8('_mic_packet_length', length)   # g7c: video_run keeps it as the packet lands
    levels = [model.level(t) for t in totals]
    before = len(ring_model)
    for lv in levels: model.resample(lv, ring_model)
    cycles.append(call('_mic_packet'))
    produced = (mach.iram[sym['_audio_stream_write']] - write) & 0xFF
    for i in range(produced):
        got = mach.xram[PAGE * 256 + ((write + i) & 0xFF)]
        want = ring_model[before + i] if before + i < len(ring_model) else None
        if got != want:
            mismatches += 1
            if mismatches < 6: print(f"packet {p} sample {i}: got {got} want {want}; gain fw {mach.iram[FAST + 6]} model {model.gain}; gate fw {mach.iram[FAST + 7]} model {model.gate}")
    if produced != len(ring_model) - before:
        mismatches += 1
        if mismatches < 6: print(f"packet {p}: produced {produced}, model {len(ring_model) - before}")
    read_before = mach.iram[sym['_audio_stream_read']]
    write = (write + produced) & 0xFF
    model.control(frames)
    model.steer((write - read_before) & 0xFF)                          # the fill as mic_steer_packet saw it
    if (mach.iram[FAST + 6], mach.iram[FAST + 7]) != (model.gain, model.gate):
        mismatches += 1
        if mismatches < 6: print(f"packet {p}: control fw gain {mach.iram[FAST + 6]} gate {mach.iram[FAST + 7]}, model {model.gain} {model.gate}")
    fw_step = mach.xram[sym['_mic_resample_step']] | mach.xram[sym['_mic_resample_step'] + 1] << 8 | mach.xram[sym['_mic_resample_step_whole']] << 16
    if fw_step != model.step:
        mismatches += 1
        if mismatches < 6: print(f"packet {p}: step fw {fw_step} model {model.step}")
    mach.iram[sym['_audio_stream_read']] = (write - TARGET) & 0xFF      # the pin keeps the fill at the target
import struct as _st
_frames, = _st.unpack_from('<I', bytes(mach.xram[0x1380:0x1384])); _lengths = _st.unpack_from('<5H', bytes(mach.xram[0x1384:0x138E]))
_want_lengths = [0, sum(1 for p in range(packets) if (64, 64, 48, 64, 32)[p % 5] == 16), sum(1 for p in range(packets) if (64, 64, 48, 64, 32)[p % 5] == 32),
                 sum(1 for p in range(packets) if (64, 64, 48, 64, 32)[p % 5] == 48), sum(1 for p in range(packets) if (64, 64, 48, 64, 32)[p % 5] == 64)]
_want_frames = sum((64, 64, 48, 64, 32)[p % 5] // 8 for p in range(packets))
if PRODUCTION:                                     # no statistics kept: the expander's applied step is state, and checked
    if mach.xram[LEVEL + 0] != model.index:
        mismatches += 1; print(f"index fw {mach.xram[LEVEL]} model {model.index}")
    if (_frames, list(_lengths), mach.xram[LEVEL + 7] | mach.xram[LEVEL + 8] << 8) != (0, [0] * 5, 0):
        mismatches += 1; print("production: a statistic moved")
else:
    print(f"statistics: frames {_frames} (want {_want_frames}), lengths {list(_lengths)} (want {_want_lengths})")
    if _frames != _want_frames or list(_lengths) != _want_lengths: mismatches += 1
    if (mach.xram[LEVEL + 6], mach.xram[LEVEL + 26], mach.xram[LEVEL + 7] | mach.xram[LEVEL + 8] << 8) != (model.gain_min, model.gain_max, model.attacks):
        mismatches += 1; print(f"gain least/most/attacks fw {mach.xram[LEVEL + 6]} {mach.xram[LEVEL + 26]} model {model.gain_min} {model.gain_max} {model.attacks}")
    if (mach.xram[LEVEL + 9] | mach.xram[LEVEL + 10] << 8, mach.xram[LEVEL + 0]) != (model.expanded, model.index):
        mismatches += 1; print(f"expanded/index fw {mach.xram[LEVEL + 9] | mach.xram[LEVEL + 10] << 8} {mach.xram[LEVEL]} model {model.expanded} {model.index}")
print(f"gain at the end {mach.iram[FAST + 6]} (least {mach.xram[LEVEL + 6]}, most {mach.xram[LEVEL + 26]}, cap {CAP}), gate {mach.iram[FAST + 7]}; attacks {mach.xram[LEVEL + 7] | mach.xram[LEVEL + 8] << 8}, closes {mach.xram[LEVEL + 9]}, window packets {mach.xram[LEVEL + 17] | mach.xram[LEVEL + 18] << 8}")
print(f"{packets} packets, {len(ring_model)} samples: {mismatches} differences from the model; "
      f"cycles a packet {min(cycles)}..{max(cycles)} (mean {sum(cycles) / len(cycles):.0f})")
# the parts: each C helper alone, on the last packet's state
if PRODUCTION: print("mic_steer_packet", call('_mic_steer_packet'), "cycles")
else: print("mic_continuity_packet", call('_mic_continuity_packet'), "cycles; mic_steer_packet", call('_mic_steer_packet'), "cycles")
# the worst case: a packet that leaves the ring nearly empty, so the fade runs
mach.iram[sym['_audio_stream_read']] = (mach.iram[sym['_audio_stream_write']] - 1) & 0xFF
mach.sfr[USB_RX_LEN] = 64; x8('_mic_packet_length', 64)
print("a packet with the fade:", call('_mic_packet'), "cycles")
# THE START (g7a): held while the camera's packets are full; a short one starts THE MEASURE; released once it has
# RATE_MEASURE_MS of SOFs and the ring holds the target, the step from the measure
start_failures = 0
STEER = sym['_mic_steer_state']                    # the union: measure.frames, .ms, .last_timer2 (u16 each)
mach.xram[START_STATE] = WAITING; mach.iram[sym['_audio_enabled']] = 0
mach.xram[sym['_mic_level_count']] = 8
w = mach.iram[sym['_audio_stream_write']]
mach.iram[sym['_audio_stream_read']] = (w - TARGET) & 0xFF
call('_mic_steer_packet')
if mach.xram[START_STATE] != WAITING or mach.iram[sym['_audio_enabled']] != 0: print("start: a full packet started the measure"); start_failures += 1
mach.xram[sym['_mic_level_count']] = 6
call('_mic_steer_packet')
if mach.xram[START_STATE] != MEASURING: print("start: a short packet did not start the measure"); start_failures += 1
frames = 3990                                      # 512 ms of 7,793 frames a second
def a16(a, v): mach.xram[a], mach.xram[a + 1] = v & 0xFF, (v >> 8) & 0xFF
a16(STEER, frames); a16(STEER + 2, MEASURE_MS)
mach.sfr[0xCD] = 0; mach.sfr[0xCC] = 0; a16(STEER + 4, 0)      # Timer2 as at the last packet: 0 ms more
w = mach.iram[sym['_audio_stream_write']]
mach.iram[sym['_audio_stream_read']] = (w - TARGET) & 0xFF
mach.xram[sym['_mic_level_count']] = 0                          # (its frames already counted above)
call('_mic_steer_packet')
step = mach.xram[sym['_mic_resample_step']] | mach.xram[sym['_mic_resample_step'] + 1] << 8 | mach.xram[sym['_mic_resample_step_whole']] << 16
want = (frames * (65536 * 10000 * 4 // 77922) + MEASURE_MS * 4 // 2) // (MEASURE_MS * 4)
print(f"start: phase {mach.xram[START_STATE]}, pin enabled {mach.iram[sym['_audio_enabled']]}, step {step} (from the measure {want})")
if (mach.xram[START_STATE], mach.iram[sym['_audio_enabled']], step) != (RELEASED, 1, want): print("start: MISMATCH"); start_failures += 1
sys.exit(1 if mismatches or start_failures else 0)
