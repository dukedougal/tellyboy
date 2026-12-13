#!/usr/bin/env python3
# usbcameragreymic_read.py -- print apps/usbcameragreymic's report (a GREYMIC_REPORT=1 build) once it has stopped (PROG, or its run length)
# and turned into the telemetry device, save the picture it showed as a PNG, then exit.
#
# REPORT (apps/usbcameragreymic/main.c report_over_usb, and nowhere else): one full packet of 16 little-endian
# u32s -- fields run, whole frames, broken frames, ERR payloads, bad headers, TV late lines, bytes, packets,
# pixels converted, conversion ticks (Fsys/12/256 each, summed per packet), NAKs and repeats, USB errors, the
# stack's high-water mark, sensor PID << 8 | VER, write failures << 16 | registers not restored, stop
# reason << 16 | start result << 8 | CLKRC.
#
# THE PICTURE (main.c slice_fill): after the report, the picture in PICTURE_SLICES shorter packets of
# SLICE_PACKET_BYTES: SLICE_MAGIC, the slice's index, then SLICE_DATA_BYTES of the picture, 2 bits a pixel (four greys),
# the first pixel in the top bits. Written to PNG_PATH with each row shown twice, as the television shows it.
#
# THE SOUND: after the slices, one packet of SOUND_PACKET_BYTES: SOUND_MAGIC,
# 0, then 10 little-endian u32s -- whole microphone packets, other answers, samples committed, samples dropped for want
# of room, underruns, late refills, the SET_INTERFACE result, 0 (once the diagnostic mode, removed 2026-12-08), and the
# main program's busy count over one field's Timer2 ticks before and after the sound started, then three zeros (once
# the audio split's). Its conversion ticks are Timer2's (the same unit).
#
# THE DARK-FRAME TRACE (GREYMIC_DARK_TRACE=1, camera-audio-g8t): 'D' the trace's state
# (main.c trace_state_t from records on) and the records in the picture's rows 48-95, 6 bytes a camera frame (main.c THE
# DARK-FRAME TRACE has the layout). Printed frame by frame, written to TRACE_CSV_PATH and plotted against time to
# TRACE_PNG_PATH (matplotlib), the frames whose level-0 share stands above the run's marked dark.
#
#   python3 tools/usbcameragreymic_read.py [SECONDS] [--capture]   (a Python with pyusb: BUILD.md section 4.2)
#   uv run --with pyusb --with matplotlib tools/usbcameragreymic_read.py    (the trace's build: its plot needs matplotlib)
#   uv run --with matplotlib tools/usbcameragreymic_read.py --trace-csv FILE             (a saved trace plotted again, no board)
# Waits up to SECONDS (default 300) and exits once it has the report and every slice.
import math, os, struct, sys, time, zlib, usb.core
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_timing                 # the derived timing, from the build (docs/API.md, "The timing source")

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE = 64
FIELDS = 16
READ_TIMEOUT_MS = 1000
POLL_SECONDS = 0.5
FSYS_HZ = 57_600_000                       # apps/usbcameragreymic/rates.txt's plan (the 320 x 200 programs')
# TIME IS FSYS TIME (camera-audio-g6): every rate a second below is per second of the CH559's own clock, the time
# Timer2, the sound pin, the USB SOF and the video all keep. The board's RC is untrimmed (+5,700 ppm measured once:
# core/ch559_clock_tree.h), so an absolute rate is this one x (1 + that error). A field is the generated timing's
# (make timing: tools/ch559_video_timing.c rules R2/R3): 262 lines of 1,520 bits at the 24 MHz LED bit clock, so
# 60.265 fields a second of Fsys time, not NTSC's 59.94 -- the 0.54 % that made the pin look slow until g5d timed it
# against Timer2 (1,796 fields in 29.802 s).
TIMING = ch559_timing.derived()
NTSC_FIELD_LINES, NTSC_LINE_BITS, LED_BIT_HZ = (TIMING["NTSC_FIELD_LINES"], TIMING["NTSC_LINE_BITS"],
                                                TIMING["TIMING_BIT_CLOCK_HZ"])
FIELDS_PER_SECOND = LED_BIT_HZ / (NTSC_FIELD_LINES * NTSC_LINE_BITS)
CYCLES_PER_TICK = 12 * 256                 # mic_sound.c mic_clock_start: Timer2's TH2 moves every Fsys/12/256
# camera-audio-probe-small: the camera's frame by CAMERA_MODE (apps/usbcameragreymic/ov534_camera.h), sent in the
# report's last field's top byte (0 in every build before it, and in greymic: QVGA raw)
CAMERA_MODES = {0: ("QVGA raw8", 320, 240, 1), 1: ("QQVGA raw8", 160, 120, 1), 2: ("QQVGA YUYV", 160, 120, 2),
                3: ("window 256 x 192 raw8", 256, 192, 1)}
FRAME_BYTES = 320 * 240                    # QVGA raw: set from the report's mode below
STOP = {1: "run length", 2: "PROG button", 3: "USB errors", 4: "camera failed to start"}

SLICE_MAGIC, SLICE_HEADER_BYTES, SLICE_DATA_BYTES = 0x50, 2, 40
SLICE_PACKET_BYTES = SLICE_HEADER_BYTES + SLICE_DATA_BYTES
PICTURE_WIDTH, PICTURE_ROWS, LINES_PER_ROW = 320, 100, 2
ROW_BYTES = PICTURE_WIDTH // 8
PICTURE_BYTES = ROW_BYTES * PICTURE_ROWS
PICTURE_SLICES = PICTURE_BYTES // SLICE_DATA_BYTES
PNG_PATH = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tmp",
                                         "usbcameragreymic_picture.png"))


SOUND_MAGIC, SOUND_FIELDS = 0x41, 15
SOUND_PACKET_BYTES = SLICE_HEADER_BYTES + 4 * SOUND_FIELDS
SOUND_RATE = 7792.2
TIMING_MAGIC, SITES = 0x54, 4                       # main.c timing_fill (camera-audio-f; sites only since g3)
TIMING_PACKET_BYTES = SLICE_HEADER_BYTES + SITES * 2 * 2
# camera-audio-g3: the stream ('C') and the resampler ('R'), mic_statistics_t's fields as they lie (mic_sound.h)
CONTINUITY_MAGIC, RESAMPLER_MAGIC, LENGTH_BINS, CHANNELS = 0x43, 0x52, 5, 4
CONTINUITY_FORMAT = f"<I{LENGTH_BINS}H{CHANNELS}I{CHANNELS}III"          # frames, lengths, within, across, counts
RESAMPLER_FORMAT = "<HHIIBBHHB"                                          # step min, max, sum, steered, fill min, max, fades, Max, result
CONTINUITY_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(CONTINUITY_FORMAT)
RESAMPLER_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(RESAMPLER_FORMAT)
RESAMPLE_ONE = 65536
SITE_NAMES = ["main's C between video_runs", "frame_begin", "row_begin", "mic_packet"]
# camera-audio-g7a2: the bulk gaps ('G'): the last Timer2 high byte, the longest gap, and the gaps at 1, 2, 4 ms
GAP_MAGIC, GAP_FORMAT, GAP_UNIT_US = 0x47, "<BHBHBBHHH", 64   # g7f: the mic's handling, then the held video packet's (each longest, count at 128 us), then the gaps
# camera-audio-g7b: THE LEVEL ('Q', mic_sound.h mic_level_t from gain_min) and the sensor's environment ('E')
LEVEL_MAGIC, LEVEL_FORMAT = 0x51, "<BHHIHHHHHB"   # g7i: gain min, attacks, gate closes, window sum, frames, packets, quiet x16, loud x16, floor x16, gain at the end
ENVIRONMENT_MAGIC, ENVIRONMENT_FORMAT = 0x45, "<BBBBB"   # GAIN, COM1, GAVG, AECH, AEC (OV7720 Table 6)
LEVEL_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(LEVEL_FORMAT)
# camera-audio-g8r: 'Q' gains the gain's most and its cap, and the gain's unity is 16 (the level before it 8 x finer)
LEVEL_FORMAT_G8R = LEVEL_FORMAT + "BB"
LEVEL_PACKET_BYTES_G8R = SLICE_HEADER_BYTES + struct.calcsize(LEVEL_FORMAT_G8R)
LEVEL_GAIN_UNITY_G8R, LEVEL_RESOLUTION_G8R = 16, 8
LEVEL_LAYOUT_EXPANDER = 1      # camera-audio-g8x: 'Q''s second byte; its gate-close count is the expander's turned-down packets
ENVIRONMENT_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(ENVIRONMENT_FORMAT)
STEP_STATISTICS_BASE = 32768
                       # g7b on: the 'R' packet's steps are the step less this
LEVEL_GAIN_UNITY = 128
GAP_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(GAP_FORMAT)
TIMER2_COUNTS_PER_MS = 4000                        # core/ch559_audio_sd.h AUDIO_SAMPLE_RATE_X10 / 10
# the four greys' pin patterns (apps/usbcameragreymic/main.c THE FOUR GREYS ON THE PIN) are 1, 2, 3 and 4 ones in four bits; the
# usbcameragreymic's THE DARK-FRAME TRACE (camera-audio-g8t): 'D', 0, then trace_state_t from records to transaction_longest
TRACE_MAGIC = 0x44
TRACE_FORMAT = "<HB6sHHHBBBBBBHHHH"   # records, pending, snapshot, total least, most, lost, step, register, polls, value, fresh, its register, reads, failures, unsafe fields, longest transaction
TRACE_PACKET_BYTES = SLICE_HEADER_BYTES + struct.calcsize(TRACE_FORMAT)
TRACE_ROWS_SHOWN, TRACE_RECORD_BYTES = 50, 6            # main.c SHOWN_ROWS, TRACE_RECORD_BYTES: the records from row 50
TRACE_BIN_MASK, TRACE_WHOLE, TRACE_SENSOR_FRESH, TRACE_REGISTER_SHIFT, TRACE_ZERO_SHIFT = 0x3F, 0x40, 0x80, 6, 6
TRACE_LEVEL_BIN_SHIFT = 2                                # main.c LEVEL_BIN_SHIFT: the levels are bins of 4
TRACE_REGISTERS = ("GAIN", "AECH", "AEC", "GAVG")        # main.c trace_registers (OV7720 Table 6: 0x00, 0x08, 0x10, 0x06)
TRACE_FRAME_PIXELS = 160 * 100                           # main.c KEPT_COLUMNS x PICTURE_ROWS: a whole frame's pixels
LEVEL_MIN_SPAN, THIRD_OF_TWO_256THS = 32, 171            # main.c levels_settle: the gap (max(high - low, 32) x 171) >> 9
TIMER2_HZ = FSYS_HZ // 12
# a frame is marked dark when its level-0 share is this far above the run's median: the owner's dark frames lose the
# face and the mid-tones, a large part of the picture, while a scene's own dark areas set the median
DARK_MARGIN = 0.20
TRACE_CSV_PATH = os.path.join(os.path.dirname(PNG_PATH), "usbcameragreymic_trace.csv")
TRACE_PNG_PATH = os.path.join(os.path.dirname(PNG_PATH), "usbcameragreymic_trace.png")
trace = None


# first is the blanking level, black on the TV, so the PNG shows them as 0, 1/3, 2/3 and 1 of white
GREY_SHADES = (0, 85, 170, 255)


def write_png(path, picture, rows=PICTURE_ROWS, lines_per_row=LINES_PER_ROW):
    """8-bit greyscale PNG (PNG specification, IHDR color type 0), each row repeated lines_per_row times."""
    raw = bytearray()
    for row in range(rows):
        bits = picture[row * ROW_BYTES:(row + 1) * ROW_BYTES]
        # 2 bits a pixel, first pixel in the top bits; each shown as two TV pixels
        line = bytes(GREY_SHADES[(bits[x >> 3] >> (6 - 2 * ((x >> 1) & 3))) & 3] for x in range(PICTURE_WIDTH))
        for _ in range(lines_per_row):
            raw += b"\x00" + line                      # filter type 0: none

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    header = struct.pack(">IIBBBBB", PICTURE_WIDTH, rows * lines_per_row, 8, 0, 0, 0, 0)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as png:
        png.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(raw)))
                  + chunk(b"IEND", b""))


TRACE_COLUMNS = ("frame", "seconds", "whole", "raw_low", "raw_high", "spread", "low", "high", "gap", "level0_share",
                 "gain", "aech", "aec", "gavg", "sensor_read")
def trace_decode(data, count, frames_per_second):
    """the records (main.c THE DARK-FRAME TRACE) as rows of TRACE_COLUMNS; each sensor register held from its read"""
    rows, held = [], {name: None for name in TRACE_REGISTERS}
    for n in range(count):
        b = data[n * TRACE_RECORD_BYTES:(n + 1) * TRACE_RECORD_BYTES]
        raw_low, raw_high = (b[0] & TRACE_BIN_MASK) << TRACE_LEVEL_BIN_SHIFT, (b[1] & TRACE_BIN_MASK) << TRACE_LEVEL_BIN_SHIFT
        low, high = b[2], b[3]
        gap = (max(high - low, LEVEL_MIN_SPAN) * THIRD_OF_TWO_256THS) >> 9
        read = ""
        if b[0] & TRACE_SENSOR_FRESH:
            read = TRACE_REGISTERS[b[1] >> TRACE_REGISTER_SHIFT]
            held[read] = b[5]
        rows.append({"frame": n, "seconds": n / frames_per_second if frames_per_second else 0.0, "whole": int(bool(b[0] & TRACE_WHOLE)),
                     "raw_low": raw_low, "raw_high": raw_high, "spread": raw_high - raw_low, "low": low, "high": high, "gap": gap,
                     "level0_share": min(1.0, (b[4] << TRACE_ZERO_SHIFT) / TRACE_FRAME_PIXELS),
                     "gain": held["GAIN"], "aech": held["AECH"], "aec": held["AEC"], "gavg": held["GAVG"], "sensor_read": read})
    return rows


def trace_dark(rows):
    """the frames marked dark: level-0 share DARK_MARGIN or more above the run's median"""
    shares = sorted(r["level0_share"] for r in rows)
    median = shares[len(shares) // 2] if shares else 0.0
    return median, [r for r in rows if r["level0_share"] >= median + DARK_MARGIN]


def trace_write_csv(rows, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as out:
        out.write(",".join(TRACE_COLUMNS) + "\n")
        for r in rows:
            out.write(",".join("" if r[c] is None else (f"{r[c]:.4f}" if isinstance(r[c], float) else str(r[c])) for c in TRACE_COLUMNS) + "\n")


def trace_read_csv(path):
    rows = []
    with open(path) as source:
        names = source.readline().strip().split(",")
        for line in source:
            values = line.rstrip("\n").split(",")
            row = {}
            for name, value in zip(names, values):
                row[name] = value if name == "sensor_read" else (None if value == "" else (float(value) if "." in value else int(value)))
            rows.append(row)
    return rows


def trace_plot(rows, path):
    """four panels against time: the levels, the level-0 share, the sensor's gain and Y average, its exposure; the dark
    frames shaded on every panel"""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    median, dark = trace_dark(rows)
    t = [r["seconds"] for r in rows]
    figure, axes = plt.subplots(4, 1, figsize=(12, 11), sharex=True)
    def held(name):
        return [r[name] if r[name] is not None else float("nan") for r in rows]
    axes[0].plot(t, [r["raw_low"] for r in rows], ":", color="tab:blue", label="histogram low (2 %)")
    axes[0].plot(t, [r["raw_high"] for r in rows], ":", color="tab:red", label="histogram high (95.3 %)")
    axes[0].plot(t, [r["low"] for r in rows], "-", color="tab:blue", label="smoothed low")
    axes[0].plot(t, [r["high"] for r in rows], "-", color="tab:red", label="smoothed high")
    axes[0].plot(t, [r["gap"] for r in rows], "-", color="tab:green", label="grey gap")
    axes[0].set_ylabel("Y level"); axes[0].set_ylim(0, 256); axes[0].legend(loc="upper right", fontsize=8)
    axes[1].plot(t, [100 * r["level0_share"] for r in rows], "-", color="black", label="pixels at level 0")
    axes[1].axhline(100 * (median + DARK_MARGIN), color="grey", linestyle="--", label=f"dark: median + {100 * DARK_MARGIN:.0f} points")
    axes[1].plot([r["seconds"] for r in rows if not r["whole"]], [100 * r["level0_share"] for r in rows if not r["whole"]],
                 "x", color="tab:orange", label="broken frame")
    axes[1].set_ylabel("level 0 (%)"); axes[1].set_ylim(0, 100); axes[1].legend(loc="upper right", fontsize=8)
    axes[2].plot(t, held("gavg"), "-", color="tab:purple", label="GAVG (sensor Y average)")
    axes[2].plot(t, held("gain"), "-", color="tab:brown", label="GAIN (AGC[7:0])")
    axes[2].set_ylabel("register"); axes[2].legend(loc="upper right", fontsize=8)
    exposure = [(r["aech"] << 8 | r["aec"]) if r["aech"] is not None and r["aec"] is not None else float("nan") for r in rows]
    axes[3].plot(t, exposure, "-", color="tab:cyan", label="AEC (AECH:AEC, lines)")
    axes[3].set_ylabel("exposure (lines)"); axes[3].set_xlabel("seconds from the run's start (Fsys time)")
    axes[3].legend(loc="upper right", fontsize=8)
    for r in dark:
        for axis in axes:
            axis.axvspan(r["seconds"] - 0.05, r["seconds"] + 0.05, color="red", alpha=0.15, linewidth=0)
    figure.suptitle(f"usbcameragreymic dark-frame trace: {len(rows)} frames, {len(dark)} marked dark (shaded)")
    figure.tight_layout()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    figure.savefig(path, dpi=100)


def trace_print(rows):
    median, dark = trace_dark(rows)
    print(f"  frames recorded {len(rows)}; level-0 share median {100 * median:.1f} %; marked dark (median + {100 * DARK_MARGIN:.0f} points) {len(dark)}")
    print("  frame    s  whole  hist lo/hi  smoothed lo/hi  gap  level0 %   GAIN AECH  AEC GAVG  read")
    for r in rows:
        mark = "  DARK" if r in dark else ""
        sensor = " ".join(f"{r[c]:4d}" if r[c] is not None else "   -" for c in ("gain", "aech", "aec", "gavg"))
        print(f"  {r['frame']:5d} {r['seconds']:5.1f}  {r['whole']:5d}  {r['raw_low']:4d} {r['raw_high']:4d}   {r['low']:5d} {r['high']:5d}"
              f"     {r['gap']:4d}  {100 * r['level0_share']:7.1f}  {sensor}  {r['sensor_read'] or '':4s}{mark}")


if "--trace-csv" in sys.argv:
    trace_rows = trace_read_csv(sys.argv[sys.argv.index("--trace-csv") + 1])
    trace_print(trace_rows)
    trace_plot(trace_rows, TRACE_PNG_PATH)
    print(f"trace plot: {TRACE_PNG_PATH}")
    sys.exit(0)

report = None
sound = None
timing = None
continuity = None
resampler = None
gaps = None
level = None
environment = None
slices = {}
device = None
_numbers = [a for a in sys.argv[1:] if not a.startswith("--")]
limit = time.monotonic() + (float(_numbers[0]) if _numbers else 300.0)
def diagnostic_packets_missing():
    """once the sound packet has come, wait for the gaps packet, which every build sends last"""
    diagnostic = struct.unpack_from("<I", sound, SLICE_HEADER_BYTES + 4 * 7)[0] if sound is not None else None
    # (g7b's 'Q' and 'E' come before 'G', the last extra: waiting for the gaps takes them too)
    if diagnostic is not None and gaps is None:
        return True                                      # every build sends the gaps, last
    return False


while time.monotonic() < limit and (report is None or len(slices) < PICTURE_SLICES or sound is None or timing is None or continuity is None or resampler is None
        or diagnostic_packets_missing()):
    if device is None:
        device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
        if device is None:
            time.sleep(POLL_SECONDS)
            continue
        # once only: a SET_CONFIGURATION resets the board's endpoint and drops the packet it holds
        # (core/ch559_telemetry.c), so configuring before every read would lose every other packet
        try:
            device.set_configuration()
        except usb.core.USBError:
            pass
    try:
        data = bytes(device.read(ENDPOINT_IN, ENDPOINT_SIZE, timeout=READ_TIMEOUT_MS))
    except usb.core.USBError:
        continue
    if len(data) == SLICE_PACKET_BYTES and data[0] == SLICE_MAGIC and data[1] < PICTURE_SLICES:
        slices[data[1]] = data[SLICE_HEADER_BYTES:]
    if len(data) == SOUND_PACKET_BYTES and data[0] == SOUND_MAGIC:
        sound = data
    elif len(data) == TIMING_PACKET_BYTES and data[0] == TIMING_MAGIC:
        timing = data
    elif len(data) == CONTINUITY_PACKET_BYTES and data[0] == CONTINUITY_MAGIC:
        continuity = data
    elif len(data) == RESAMPLER_PACKET_BYTES and data[0] == RESAMPLER_MAGIC:
        resampler = data
    elif len(data) == TRACE_PACKET_BYTES and data[0] == TRACE_MAGIC:
        trace = data
    elif len(data) in (LEVEL_PACKET_BYTES, LEVEL_PACKET_BYTES_G8R) and data[0] == LEVEL_MAGIC:
        level = data
    elif len(data) == ENVIRONMENT_PACKET_BYTES and data[0] == ENVIRONMENT_MAGIC:
        environment = data
    elif len(data) == GAP_PACKET_BYTES and data[0] == GAP_MAGIC:
        gaps = data
    elif len(data) >= 4 * FIELDS:
        report = data
if report is None:
    sys.exit("no report: apps/usbcameragreymic has not stopped, or is not running")

if len(slices) == PICTURE_SLICES and trace is not None:   # the trace's build: rows 0-47 shown on four lines each
    write_png(PNG_PATH, b"".join(slices[i] for i in range(PICTURE_SLICES)), TRACE_ROWS_SHOWN, PICTURE_ROWS * LINES_PER_ROW // TRACE_ROWS_SHOWN)
    print(f"picture: {PNG_PATH} (rows 0-{TRACE_ROWS_SHOWN - 1}; the rest is the dark-frame trace)")
elif len(slices) == PICTURE_SLICES:
    write_png(PNG_PATH, b"".join(slices[i] for i in range(PICTURE_SLICES)))
    print(f"picture: {PNG_PATH}")
else:
    print(f"picture: only {len(slices)} of {PICTURE_SLICES} slices arrived")

(fields, whole, broken, err, bad, late, total, packets, pixels, ticks, naks, usb_errors, stack,
 sensor, writes, stop) = struct.unpack_from(f"<{FIELDS}I", report)
seconds = fields / FIELDS_PER_SECOND if fields else 0
clkrc = stop & 0xFF
mode_name, mode_width, mode_height, mode_bytes = CAMERA_MODES.get(stop >> 24, ("unknown mode", 0, 0, 0))
FRAME_BYTES = mode_width * mode_height * mode_bytes
STOP_REASON = (stop >> 16) & 0xFF
print(f"camera mode {stop >> 24}: {mode_name}, {FRAME_BYTES} bytes a frame expected")
print(f"stopped by {STOP.get(STOP_REASON, STOP_REASON)} after {fields} fields ({seconds:.3f} s of Fsys time: rates below are per Fsys second); start result {(stop >> 8) & 0xFF}")
print(f"sensor PID/VER 0x{sensor >> 8:02X}/0x{sensor & 0xFF:02X}; CLKRC 0x{clkrc:02X} (divide by {(clkrc & 0x3F) + 1}); "
      f"write failures {writes >> 16}; registers not restored {writes & 0xFFFF}")
if seconds:
    print(f"whole frames {whole} ({whole / seconds:.2f} a second), broken frames {broken}, ERR payloads {err}, bad headers {bad}")
    if whole + broken:   # (g7g) the share broken, beside the sensor's exposure ('E'): runs in different light compare by it
        print(f"  frames broken: {100 * broken / (whole + broken):.1f} % of {whole + broken}; bytes a frame {total / (whole + broken):.0f}"
              f" against {FRAME_BYTES} expected (bytes read over frames begun, headers included)")
    if packets:
        print(f"  bulk NAK share: {100 * naks / (naks + packets):.1f} % of {naks + packets} INs answered")
    print(f"bytes {total} ({total / seconds:.0f} a second; whole frames would be {whole * FRAME_BYTES / seconds:.0f}); "
          f"packets {packets}; NAKs and repeats (each asked again at once) {naks}; USB errors {usb_errors}")
print(f"TV late lines {late}")
cycles = ticks * CYCLES_PER_TICK
if total and pixels:
    print(f"conversion: {cycles / total:.1f} cycles per camera byte, {cycles / pixels:.1f} per converted pixel "
          f"({pixels} pixels; {cycles / FSYS_HZ:.2f} s of {seconds:.1f} s in the packet handler; "
          "ticks are summed per packet, so this is a statistical estimate)")
print(f"stack high-water mark: internal RAM 0x{stack:02X} of 0xFF")
if sound is None:
    print("sound: no sound packet arrived")
else:
    (whole_mic, other_mic, committed, dropped, underruns, late_refills, interface, diagnostic, busy_before,
     busy_after, busy_without_video, busy_feed, busy_both, before_ticks, after_ticks) = struct.unpack_from(f"<{SOUND_FIELDS}I", sound, SLICE_HEADER_BYTES)
    rate = lambda count, ticks: count / ticks if ticks else 0
    print(f"busy count over one whole field: {busy_before} in {before_ticks} ticks before the sound, {busy_after} in {after_ticks} after"
          + (f": the main program keeps {100 * busy_after / busy_before:.1f} % (whole fields are equal; the loop misses Timer2"
             " ticks while an interrupt runs longer than one, so the tick counts are low and are not used)" if busy_before else ""))
    print(f"sound: SET_INTERFACE result {interface}; microphone packets {whole_mic} whole"
          + (f" ({whole_mic / seconds:.1f} a second against 1000)" if seconds else "") + f", {other_mic} other")
    print(f"  samples committed {committed}" + (f" ({committed / seconds:.1f} a second against {SOUND_RATE})" if seconds else "")
          + f", dropped {dropped}, underruns {underruns}, late refills {late_refills}")
if timing is not None:
    values = struct.unpack_from(f"<{SITES * 2}H", timing, SLICE_HEADER_BYTES)
    print("timings (Timer2, 4,000 counts a ms): " + "; ".join(
        f"{SITE_NAMES[i]} longest {values[i]} ({values[i] / TIMER2_COUNTS_PER_MS:.2f} ms), past 1 ms {values[SITES + i]}" for i in range(SITES)))
if continuity is not None:
    v = struct.unpack_from(CONTINUITY_FORMAT, continuity, SLICE_HEADER_BYTES)
    frames, lengths = v[0], v[1:1 + LENGTH_BINS]
    within, across = v[1 + LENGTH_BINS:1 + LENGTH_BINS + CHANNELS], v[1 + LENGTH_BINS + CHANNELS:1 + LENGTH_BINS + 2 * CHANNELS]
    within_count, across_count = v[-2], v[-1]
    print(f"mic frames {frames}" + (f" ({frames / seconds:.1f} a second)" if seconds else "")
          + "; packets by length: " + " ".join(f"{16 * i}:{n}" for i, n in enumerate(lengths)))
    print("  across/within (one pair of packets in 64): " + ", ".join(
        f"{(across[c] / across_count) / (within[c] / within_count):.2f}" if within_count and across_count and within[c] else "n/a"
        for c in range(CHANNELS)))
if resampler is not None:
    step_min, step_max, step_sum, steered, fill_min, fill_max, fades, max_read, max_result = struct.unpack_from(
        RESAMPLER_FORMAT, resampler, SLICE_HEADER_BYTES)
    base = STEP_STATISTICS_BASE if level is not None else 0
    step_min, step_max = step_min + base, step_max + base
    mean = step_sum / steered + base if steered else 0
    print(f"OV538 Max read back 0x{max_read:03X} (write result {max_result}); resampler step {step_min}..{step_max}, "
          f"mean {mean:.1f} (x {RESAMPLE_ONE}: {mean / RESAMPLE_ONE:.5f} input samples an output); ring fill {fill_min}..{fill_max}; "
          f"fades to silence {fades}")
GAPS_NOT_MEASURED = 1   # 'G''s second byte from camera-audio-g7m: a production build, without the timings
if gaps is not None and gaps[1] == GAPS_NOT_MEASURED:
    print("bulk IN gaps and handling times: not measured (a production build; GREYMIC_TIMINGS=1 builds them in)")
elif gaps is not None:
    mic_longest, mic_over, handler_longest, handler_over, _, longest, over1, over2, over4 = struct.unpack_from(GAP_FORMAT, gaps, SLICE_HEADER_BYTES)
    print(f"bulk IN gaps: longest {longest * GAP_UNIT_US / 1000:.2f} ms; at 1 ms or more {over1}, 2 ms {over2}, 4 ms {over4}")
    print(f"held video packet handling: longest {handler_longest * GAP_UNIT_US} us ({GAP_UNIT_US} us units); over 128 us {handler_over}")
    print(f"held microphone packet handling: longest {mic_longest * GAP_UNIT_US} us; 128 us or more {mic_over}")
if level is not None:
    if len(level) == LEVEL_PACKET_BYTES_G8R:
        (gain_min, attacks, gate_closes, _, _, _, quiet, loud, floor, gain_end, gain_max, gain_cap) = struct.unpack_from(LEVEL_FORMAT_G8R, level, SLICE_HEADER_BYTES)
        unity, resolution = LEVEL_GAIN_UNITY_G8R, LEVEL_RESOLUTION_G8R
    else:
        (gain_min, attacks, gate_closes, _, _, _, quiet, loud, floor, gain_end) = struct.unpack_from(LEVEL_FORMAT, level, SLICE_HEADER_BYTES)
        gain_max = gain_cap = None; unity, resolution = LEVEL_GAIN_UNITY, 1
    decibels = lambda g: f"{20 * math.log10(g / unity):+.1f} dB" if g else "-inf dB"
    print(f"level: gain least x{gain_min / unity:.2f} ({decibels(gain_min)}), at the end x{gain_end / unity:.2f} ({decibels(gain_end)})"
          + (f", most x{gain_max / unity:.2f} ({decibels(gain_max)}), cap x{gain_cap / unity:.2f} ({decibels(gain_cap)})" if gain_max is not None else "")
          + (f", AGC cuts {attacks}, packets the expander turned down {gate_closes}" if level[1] == LEVEL_LAYOUT_EXPANDER
             else f", AGC cuts {attacks}, gate closes {gate_closes}"))
    print(f"  mean |level| a second before the gain: quietest {quiet / 16:.2f} LSB (rms about {1.2533 * quiet / 16:.2f}), loudest {loud / 16:.2f} LSB; the gate's floor at the end {floor / 16:.2f} LSB"
          + (f" (in LSB {resolution} x finer than g8's: g8's units {quiet / 16 / resolution:.2f}, {loud / 16 / resolution:.2f}, {floor / 16 / resolution:.2f})" if resolution != 1 else ""))
if environment is not None:
    gain, com1, gavg, aech, aec = struct.unpack_from(ENVIRONMENT_FORMAT, environment, SLICE_HEADER_BYTES)
    print(f"sensor at the end: AGC {(com1 & 3) << 8 | gain}, Y average (GAVG) {gavg}, exposure AEC {aech << 8 | aec}")
if trace is not None:
    (records, _, _, total_least, total_most, lost, _, _, _, _, _, _, reads, failures, unsafe, longest) = struct.unpack_from(TRACE_FORMAT, trace, SLICE_HEADER_BYTES)
    frames_per_second = (whole + broken) / seconds if seconds else 0.0
    print(f"dark-frame trace: {records} frames recorded ({frames_per_second:.2f} frames a second begun); histogram totals {total_least}..{total_most}; "
          f"snapshots lost {lost}")
    print(f"  sensor reads {reads}, failed {failures}, fields skipped (the control slot held the video packet) {unsafe}; "
          f"longest bridge transaction {longest} Timer2 counts ({1000 * longest / TIMER2_HZ:.2f} ms)")
    if len(slices) == PICTURE_SLICES:
        picture_bytes = b"".join(slices[i] for i in range(PICTURE_SLICES))
        trace_rows = trace_decode(picture_bytes[TRACE_ROWS_SHOWN * ROW_BYTES:], records, frames_per_second)
        trace_print(trace_rows)
        trace_write_csv(trace_rows, TRACE_CSV_PATH)
        print(f"  trace: {TRACE_CSV_PATH}")
        trace_plot(trace_rows, TRACE_PNG_PATH)
        print(f"  trace plot: {TRACE_PNG_PATH}")
    else:
        print("  the records did not arrive: the picture's slices are incomplete")

# ---- camera-audio-g7q THE BUZZ CAPTURE (--capture; apps/usbcameragreymic/mic_sound.h THE BUZZ TESTS): the picture's
# rows 1-95 hold the two write positions, the samples as written to the sound ring, and each microphone frame's level
# before the gain (signed). Each is written as a WAV and its spectrum's peaks printed.
CAPTURE_ROW, CAPTURE_HEADER_BYTES, CAPTURE_SAMPLES, PICTURE_XRAM = 1, 4, 1518, 0x0740
PIN_RATE_HZ = 7792.2                      # core/ch559_audio_sd.h AUDIO_SAMPLE_RATE_X10 / 10
MIC_RATE_HZ = 7793.3                      # mic_steer.h MIC_RATE_X10 / 10 (g7s, /24)
NTSC_LINE_HZ = float(ch559_timing.line_rate("NTSC", TIMING))   # the line rate the board sends (15,789.5), not 170M's
WATCH_HZ = {"frame (6.25)": 6.25, "field": FIELDS_PER_SECOND, "2 x field": 2 * FIELDS_PER_SECOND,
            "3 x field": 3 * FIELDS_PER_SECOND, "steer (1 in 8 packets)": 125.0, "SOF / packet": 1000.0,
            "2 x SOF": 2000.0, "3 x SOF": 3000.0, "line rate aliased": abs(NTSC_LINE_HZ - 2 * PIN_RATE_HZ)}
def capture_report(picture):
    import numpy as np
    import wave
    base = CAPTURE_ROW * ROW_BYTES
    out_end, level_end = struct.unpack_from("<HH", picture, base)
    out_first = PICTURE_XRAM + base + CAPTURE_HEADER_BYTES
    level_first = out_first + CAPTURE_SAMPLES
    outputs = np.frombuffer(picture[out_first - PICTURE_XRAM:out_end - PICTURE_XRAM], dtype=np.uint8).astype(float)
    levels = np.frombuffer(picture[level_first - PICTURE_XRAM:level_end - PICTURE_XRAM], dtype=np.int8).astype(float)
    print(f"capture: {len(outputs)} samples, {len(levels)} levels before the gain")
    for name, data, rate, offset in (("pin samples", outputs, PIN_RATE_HZ, 0.0), ("levels before the gain", levels, MIC_RATE_HZ, 128.0)):
        if len(data) < 64:
            print(f"  {name}: too few to analyse"); continue
        path = os.path.join(os.path.dirname(PNG_PATH), "usbcameragreymic_capture_" + name.split()[0] + ".wav")
        with wave.open(path, "wb") as w:
            w.setnchannels(1); w.setsampwidth(1); w.setframerate(int(round(rate)))
            w.writeframes(np.clip(data + offset, 0, 255).astype(np.uint8).tobytes())
        x = data - data.mean()
        spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x))))
        freqs = np.fft.rfftfreq(len(x), 1.0 / rate)
        db = 20 * np.log10(spectrum / max(spectrum.max(), 1e-12) + 1e-12)
        print(f"  {name}: mean {data.mean():.2f}, rms about the mean {x.std():.2f} LSB, min {data.min():.0f}, max {data.max():.0f};"
              f" {path}; bin {freqs[1]:.1f} Hz")
        peaks = [i for i in range(1, len(spectrum) - 1) if spectrum[i] >= spectrum[i - 1] and spectrum[i] >= spectrum[i + 1]]
        peaks.sort(key=lambda i: -spectrum[i])
        print("    top 10 peaks: " + ", ".join(f"{freqs[i]:.0f} Hz {db[i]:.1f} dB" for i in peaks[:10]))
        print("    at the watched frequencies (the nearest bin, dB from the top peak): "
              + ", ".join(f"{label} {hz:.1f} Hz {db[int(round(hz / freqs[1]))]:.1f}" for label, hz in WATCH_HZ.items() if hz < rate / 2))
if "--capture" in sys.argv:
    if len(slices) == PICTURE_SLICES:
        capture_report(b"".join(slices[i] for i in range(PICTURE_SLICES)))
    else:
        print("capture: the picture did not arrive whole")
