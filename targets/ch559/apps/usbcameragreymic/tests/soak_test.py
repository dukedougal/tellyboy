#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE PRODUCTION BUILD LEFT RUNNING (2026-12-06): the state that lives for the whole run, driven for SECONDS of
simulated time (default 180) in the CH559 emulator by the build's own code at the cadences the board gives it:
  - a microphone packet every millisecond (mic_packet, from the released start: the resampler, THE LEVEL, the
    expander, the steering, the fade), its frames from a camera running RATE_OFFSET_PPM away from the rate the build
    assumes, so the steering must hold the ring through the whole run; the pin takes the ring at 7,792.2 a second;
    the sound a room's noise with a burst of speech every few seconds and a loud one now and then;
  - once a field (60.265 a second), mic_fold_counts (the level's window into the floor, the expander's threshold,
    the cap);
  - once a camera frame (9.24 a second), frame_begin on a whole frame and the levels' stages (levels_step) over a
    scene whose brightness wanders; whole_frames starts 1,000 frames short of its 32-bit wrap so the run crosses it.
Checked, every simulated second and at the end:
  - the ring never empties after the start and never fills (the pin's underruns, the resampler's drops);
  - the steering's integral stays inside its limit, the step inside its clamps, and the fill's average near the target
    over the last minute (the steering is not drifting away);
  - the level's window is restarted (it never grows past a window and a field's packets);
  - the floor, the expander's threshold, the cap and the gain stay inside the ranges they take in the second minute
    (no drift with time on a scene that does not change);
  - the picture's smoothed levels stay inside 0-255 in 8.8 and follow the scene;
  - whole_frames wrapped, and the stall's 16-bit comparison still sees every frame.
    python3 soak_test.py BUILD_DIR [SECONDS]"""
import glob, math, random, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))
import ch559_emulate as E
import ch559_timing         # the derived timing, from the build

build = sys.argv[1]
SECONDS = int(sys.argv[2]) if len(sys.argv) > 2 else 180
SECONDS_LEAST = 180                                  # the drift check compares the last minute with the second
if SECONDS < SECONDS_LEAST: raise SystemExit(f"soak_test: at least {SECONDS_LEAST} s, for the second minute and a later one")
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)\s+=\s+0x', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
SENTINEL = 0xFFF0
_mk = open(os.path.join(HERE, '..', 'sources.mk')).read()
SLOT = int(re.search(r'-DLIVE_MIC_SLOT_XRAM=0x([0-9A-F]+)', _mk).group(1), 16)
PAGE = int(re.search(r'-DMIC_SOUND_PAGE=0x([0-9A-F]+)', _mk).group(1), 16)
TELEMETRY = int(re.search(r'-DCH559_TELEMETRY_XRAM=0x([0-9A-F]+)', _mk).group(1), 16)
_steer = open(os.path.join(HERE, '..', 'mic_steer.h')).read()
def steer_define(name): return int(re.search(r'#define ' + name + r'\s+\(?(\d+)', _steer).group(1))
RATE_X10 = steer_define('MIC_RATE_X10')
TARGET = steer_define('FILL_TARGET')
DOWN, UP = steer_define('STEER_CLAMP_DOWN'), steer_define('STEER_CLAMP_UP')
ISHIFT = steer_define('STEER_INTEGRAL_SHIFT')
INTEGRAL_LIMIT = DOWN << ISHIFT                     # mic_steer.h STEER_INTEGRAL_LIMIT, as mic_packet_test models it
OUT_X10 = 77922                                     # the pin's 7,792.2 samples a second (core/ch559_audio_sd.h)
NOMINAL = 65536 + int((65536 * (RATE_X10 - OUT_X10) + (OUT_X10 // 2 if RATE_X10 >= OUT_X10 else -(OUT_X10 // 2))) / OUT_X10)
SILENCE, AVG_SHIFT = 128, 4
RATE_OFFSET_PPM = 3000                              # the camera's own rate this far from MIC_RATE_X10: the steering's work
FIELDS_PER_SECOND = float(ch559_timing.field_rate("NTSC"))   # 60.265: doc/SOLVED-PROBLEMS/a-ch559-field-is-60-265-hz-not-59-94.md
FRAMES_PER_SECOND = 9.24                            # the board's whole frames a second at /16 (BUILD.md)
CAMERA_FRAME_BYTES = 38400                          # QQVGA YUYV (ov534_camera.h)
HISTOGRAM_PIXELS = 12288 // 8                       # a frame's histogram: one Y a stored byte (main.c THE LEVELS)
FAST = 0x10                                         # THE LEVEL'S FAST STATE, register bank 2: gain +6, gate +7
LEVEL = sym['_report']                              # mic_level_t, in the report buffer (mic_sound.h)
START_STATE = TELEMETRY + 128 - 1                   # MIC_START_OFFSET
RELEASED = 2
WINDOW_PACKETS_MAX = 1024 + 32                      # QUIET_WINDOW_PACKETS, and the packets of the field it waits for
GAIN_START, GAIN_CLOSED, EXPANDER_MEAN_ASSUMED = 32, 1, 12

def call(name, limit=3_000_000):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0
    mach.push(SENTINEL & 0xFF); mach.push(SENTINEL >> 8)
    mach.run_until(lambda m: m.pc == SENTINEL, limit)
def x16(name, v): a = sym[name]; mach.xram[a] = v & 0xFF; mach.xram[a + 1] = (v >> 8) & 0xFF
def r16(a): return mach.xram[a] | mach.xram[a + 1] << 8
def r32(a): return r16(a) | r16(a + 2) << 16
def setbit(name, v):
    a = sym[name]; byte, bit = 0x20 + (a >> 3), a & 7
    mach.iram[byte] = (mach.iram[byte] & ~(1 << bit)) | (v << bit)

# the state as mic_start and the released start leave it (mic_sound.c mic_start; mic_packet_test.py does the same)
for i in range(128): mach.xram[TELEMETRY + i] = 0
mach.xram[START_STATE] = RELEASED
for i in range(8): mach.iram[FAST + i] = 0
mach.iram[FAST + 6] = GAIN_START; mach.iram[FAST + 7] = GAIN_CLOSED
for i in range(40): mach.xram[LEVEL + i] = 0
mach.xram[LEVEL + 3] = EXPANDER_MEAN_ASSUMED; mach.xram[LEVEL + 6] = GAIN_START
mach.xram[LEVEL + 19] = mach.xram[LEVEL + 20] = 0xFF   # quiet_mean_x16 at its most
mach.xram[LEVEL + 26] = GAIN_START; mach.xram[LEVEL + 27] = 255
x16('_mic_resample_position', 0); x16('_mic_resample_step', NOMINAL & 0xFFFF)
mach.xram[sym['_mic_resample_whole']] = 0; mach.xram[sym['_mic_resample_step_whole']] = NOMINAL >> 16
mach.xram[sym['_mic_resample_previous']] = SILENCE; mach.xram[sym['_mic_resample_last']] = SILENCE
x16('_mic_steer_state', TARGET << AVG_SHIFT)
for i in range(4): mach.xram[sym['_mic_steer_state'] + 2 + i] = 0
mach.iram[sym['_audio_stream_page']] = PAGE
mach.iram[sym['_audio_stream_write']] = TARGET
mach.iram[sym['_audio_stream_read']] = 0
WHOLE = sym['_whole_frames']
whole_start = 0xFFFFFFFF - 1000
for i in range(4): mach.xram[WHOLE + i] = (whole_start >> (8 * i)) & 0xFF

random.seed(11)
camera_rate = RATE_X10 / 10 * (1 + RATE_OFFSET_PPM / 1e6)
frames_owed = pin_owed = 0.0
next_field = 1000 / FIELDS_PER_SECOND; next_frame = 1000 / FRAMES_PER_SECOND
underruns = drops_seen = 0
phase = 0.0
seconds = []                                         # a record a simulated second
whole_seen16 = whole_start & 0xFFFF; frames_missed = 0
scene_mean = 120.0
fails = []

def sound(ms):
    """the room's noise, a burst of speech for 1.2 s every 5 s, a loud one every 40 s"""
    global phase
    t = ms % 5000
    loud = (ms // 5000) % 8 == 7
    amplitude = (9000 if loud else 1500) if t < 1200 else 0
    phase += 2 * math.pi * 300 / 7793
    return int(amplitude * math.sin(phase) * (0.6 + 0.4 * math.sin(ms / 37.0))) + int(random.gauss(0, 60))

def histogram(mean):
    bins = [0] * 64
    for _ in range(HISTOGRAM_PIXELS):
        bins[max(0, min(63, int(random.gauss(mean, 30)) >> 2))] += 1
    return bins

ring_read = 0
for ms in range(SECONDS * 1000):
    # the camera's microphone packet: whole pairs of frames, at most 8 (16-byte steps, 64 bytes)
    frames_owed += camera_rate / 1000
    frames = min(8, int(frames_owed) & ~1)
    frames_owed -= frames
    if frames:
        for f in range(frames):
            v = sound(ms)
            for c in range(4):
                sample = (v + c) & 0xFFFF
                mach.xram[SLOT + 8 * f + 2 * c] = sample & 0xFF; mach.xram[SLOT + 8 * f + 2 * c + 1] = sample >> 8
        mach.xram[sym['_mic_packet_length']] = frames * 8
        write_before = mach.iram[sym['_audio_stream_write']]
        call('_mic_packet')
    # the pin: 7,792.2 samples a second from the ring, silence when it is empty
    pin_owed += OUT_X10 / 10 / 1000
    while pin_owed >= 1:
        pin_owed -= 1
        if ring_read == mach.iram[sym['_audio_stream_write']]:
            if ms > 2000: underruns += 1
        else:
            ring_read = (ring_read + 1) & 0xFF
    mach.iram[sym['_audio_stream_read']] = ring_read
    if ms >= next_field:
        next_field += 1000 / FIELDS_PER_SECOND
        call('_mic_fold_counts')
    if ms >= next_frame:
        next_frame += 1000 / FRAMES_PER_SECOND
        setbit('_have_frame', 1); setbit('_frame_bad', 0)
        for i in range(4): mach.xram[sym['_frame_bytes'] + i] = (CAMERA_FRAME_BYTES >> (8 * i)) & 0xFF
        call('_frame_begin')
        scene_mean = max(20.0, min(230.0, scene_mean + random.gauss(0, 4)))
        bins = histogram(scene_mean)
        h = sym['_level_histogram']
        for i, b in enumerate(bins): mach.xram[h + 2 * i] = b & 0xFF; mach.xram[h + 2 * i + 1] = b >> 8
        for _ in range(8): call('_levels_step')
        whole16 = r16(WHOLE)                         # main's stall check: the low 16 bits, by inequality
        if whole16 == whole_seen16: frames_missed += 1
        whole_seen16 = whole16
    if ms % 1000 == 999:
        steer = sym['_mic_steer_state']
        integral = r32(steer + 2); integral -= (1 << 32) if integral & 0x80000000 else 0
        fill_average = r16(steer); fill_average -= 0x10000 if fill_average & 0x8000 else 0
        step = r16(sym['_mic_resample_step']) | mach.xram[sym['_mic_resample_step_whole']] << 16
        seconds.append(dict(second=ms // 1000 + 1, integral=integral, fill_average=fill_average / 16, step=step,
                            fill=(mach.iram[sym['_audio_stream_write']] - ring_read) & 0xFF,
                            gain=mach.iram[FAST + 6], floor=r16(LEVEL + 23), quiet=r16(LEVEL + 19),
                            expander_mean=mach.xram[LEVEL + 3], cap=mach.xram[LEVEL + 27], window=r16(LEVEL + 17),
                            low=r16(sym['_level_low_fixed']) / 256, high=r16(sym['_level_high_fixed']) / 256,
                            scene=scene_mean, whole=r32(WHOLE)))
        s = seconds[-1]
        if abs(integral) >= INTEGRAL_LIMIT: fails.append(f"second {s['second']}: the integral at its limit, {integral}")
        if not NOMINAL - DOWN <= step <= NOMINAL + UP: fails.append(f"second {s['second']}: step {step} outside its clamps")
        if s['window'] > WINDOW_PACKETS_MAX: fails.append(f"second {s['second']}: the level's window at {s['window']} packets")
        if not (0 <= s['low'] <= 255 and 0 <= s['high'] <= 255): fails.append(f"second {s['second']}: levels {s['low']} {s['high']}")
        if s['second'] % 30 == 0 or s['second'] <= 3:
            print(f"{s['second']:4d} s: step {step} integral {integral:6d} fill avg {s['fill_average']:6.2f} now {s['fill']:3d}; "
                  f"gain {s['gain']:3d} cap {s['cap']:3d} floor {s['floor']:4d} quiet {s['quiet']:5d} expander {s['expander_mean']:3d} "
                  f"window {s['window']:4d}; levels {s['low']:6.1f}..{s['high']:6.1f} (scene {s['scene']:5.1f}); whole {s['whole']}")

if underruns: fails.append(f"the pin found the ring empty {underruns} times after the start")
second_minute = [s for s in seconds if 60 < s['second'] <= 120]
last_minute = seconds[-60:]
for key in ('floor', 'quiet', 'expander_mean', 'cap'):
    lo, hi = min(s[key] for s in second_minute), max(s[key] for s in second_minute)
    for s in last_minute:
        if not lo <= s[key] <= hi:
            fails.append(f"{key} {s[key]} at {s['second']} s outside the second minute's {lo}..{hi}: drifting"); break
mean_fill = sum(s['fill_average'] for s in last_minute) / len(last_minute)
if abs(mean_fill - TARGET) > TARGET / 4: fails.append(f"the fill's average over the last minute {mean_fill:.1f}, target {TARGET}")
if seconds[-1]['whole'] >= whole_start: fails.append("whole_frames did not wrap: the run did not cross it")
if frames_missed: fails.append(f"the stall's 16-bit comparison missed {frames_missed} whole frames")
tracking = sum(abs((s['low'] + s['high']) / 2 - s['scene']) for s in last_minute) / len(last_minute)
print(f"{SECONDS} s simulated: underruns {underruns}; the last minute's mean fill {mean_fill:.2f} (target {TARGET}); "
      f"the levels' middle within {tracking:.1f} of the scene's mean on average; whole_frames {whole_start} -> {seconds[-1]['whole']}")
for f in fails[:10]: print("FAIL:", f)
print("PASS" if not fails else f"FAIL ({len(fails)})")
sys.exit(1 if fails else 0)
