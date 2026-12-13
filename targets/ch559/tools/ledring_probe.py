#!/usr/bin/env python3
"""ledring_probe.py — every experiment on the LED controller's DMA that could show a ring in hardware, run on the
board through diag/ledring (its script language is documented there and mirrored below).

    make APP=ledring flash
    python3 tools/ledring_probe.py                  # every experiment, in order, with a verdict for each
    python3 tools/ledring_probe.py E07 E11          # only these
    python3 tools/ledring_probe.py --write-reserved # also write the LED block's undocumented addresses (E19)
    python3 tools/ledring_probe.py --list
    python3 tools/ledring_probe.py --heartbeat      # print the board's once-a-second heartbeat: is it running?
    python3 tools/ledring_probe.py --bootloader     # into the ROM bootloader, ready to flash, with no button

THE QUESTION. Today every line is re-armed from the DMA-end interrupt within a FIFO's drain (core/tv_ring.c, 32
cycles). A ring in hardware is any way for the stream to carry on with no CPU at that moment:
  1. a count that can be topped up before it reaches zero, so there is no DMA end at all (E07, E23);
  2. a count or an address the DMA latches for the NEXT block, so a block starts on its own (E10, E11);
  3. an address counter that wraps, and memory that mirrors past xRAM, so a never-ending count is a ring (E15-E17);
  4. anything undocumented in the LED block (E18, E19), the aux pointer (E21), the FIFO's own feed (E20).
Each experiment prints what it measured and what that means. A result the model does not predict is printed as such.

THE INSTRUMENT. At LED_CK_SE = 255 the chip records its own pin once a bit, at one LEDC edge (diag/ledring, OP_CAPTURE), and every
buffer is ADDRESS-STAMPED (each 16-bit word holds its own address), so the captured stream reads as the list of
addresses the DMA fetched from. At LED_CK_SE = 2 (28.8 Mbit/s) the live registers are traced instead.
"""
import struct, sys, time
import usb.core
import usb.util

VENDOR_ID, PRODUCT_ID = 0x4348, 0x55E6                 # core/ch559_telemetry.h
ENDPOINT_OUT, ENDPOINT_IN, PACKET = 0x03, 0x82, 64
READ_TIMEOUT_MS = 3000
ENUMERATION_WAIT_S = 6
REPLY_HEADER = 4                                       # [sequence, part, parts, payload length]

# the script language (diag/ledring/main.c)
OP_END, OP_WRITE, OP_READ, OP_DELAY, OP_TRACE, OP_WAIT, OP_CAPTURE, OP_FILL, OP_DUMP, OP_REARM, OP_TOPUP, OP_STAMP, \
    OP_PIN = range(0x00, 0x0D)
OP_BOOTLOADER, BOOTLOADER_KEY = 0x0E, 0xB007           # diag/ledring to_bootloader()
OP_FETCHTIME, OP_RING, OP_COPY, OP_MODEL = 0x0F, 0x10, 0x11, 0x12
COPY_KIND_COPY, COPY_KIND_FILL = 0, 1
OP_DRIVE = 0x13
def drive(strong): return bytes([OP_DRIVE, 1 if strong else 0])
FILL_CONSTANT, FILL_ADDRESS_STAMP, FILL_COUNT_UP = 0, 1, 2
TOPUP_ADDRESS = 0x01
STATUS = {0: "ok", 1: "unknown op", 2: "truncated", 3: "refused"}

# the LED block (core/CH559.h, section 17 of the datasheet)
LED_STAT, LED_CTRL, LED_DATA, LED_CK_SE, LED_DMA_AH, LED_DMA_AL, LED_DMA_CN = range(0x2880, 0x2887)
LED_DMA_XH, LED_DMA_XL = 0x2888, 0x2889
LED_UNDOCUMENTED = [0x2887] + list(range(0x288A, 0x2890))   # the block's addresses CH559.h names nothing at
bLED_IF_DMA_END, bLED_FIFO_EMPTY, bLED_IF_FIFO_REQ, bLED_CLOCK, MASK_LED_FIFO_CNT = 0x80, 0x40, 0x20, 0x10, 0x07
bLED_CHAN_MOD1, bLED_CHAN_MOD0, bLED_IE_FIFO_REQ, bLED_DMA_EN, bLED_OUT_EN, bLED_OUT_POLAR, bLED_CLR_ALL, \
    bLED_BIT_ORDER = 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01
RUN = bLED_OUT_EN | bLED_BIT_ORDER                     # single channel, MSB first: the transport's own setting
RUN_DMA = RUN | bLED_DMA_EN

# the memory map (diag/ledring/sources.mk)
XRAM_END = 0x1800                                      # 6 KB
TEST = 0x0C00                                          # the test area, to XRAM_END
REGION_A, REGION_B, REGION_C = 0x0C00, 0x1000, 0x1400  # three stamped regions: a jump between them is unmistakable
ADDRESS_SPACE = 0x2000                                 # LED_DMA_AH has 5 bits (CH559.h): a 13-bit counter, if it wraps

FSYS_HZ = 57_600_000                                   # rates.txt's plan
SLOW = 255                                             # LED_CK_SE for capture: 255 Fsys cycles a bit
FAST = 2                                               # the fastest the engine runs (1 halts it: measured)
BITS_PER_WORD = 16
CAPTURE_FALLING, CAPTURE_RISING, CAPTURE_EVERY_EDGE = 0, 1, 2   # LEDC changes level once a bit: every edge is a bit
capture_edge = CAPTURE_EVERY_EDGE
CAPTURE_SETTLE = 1                                     # DJNZ turns from an edge to the read (~3 cycles each, ~120 of a
                                                       # slow bit's 255): the middle of the bit, where the data has settled
HEARTBEAT_SEQUENCE, HEARTBEAT_MARK = 0x00, 0xFF        # diag/ledring heartbeat()
MAX_CAPTURE_WRITES = 7                                 # what fits a packet beside the arm: 5 bytes each
QUIET_CEILING = 8                                      # x 256 polls of about 8 cycles with no edge: the stream is over
                                                       # (about 16,000 cycles; a slow bit is 255)


class Probe:
    def __init__(self):
        deadline = time.time() + ENUMERATION_WAIT_S       # after a watchdog reset the board takes a moment to return
        self.device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
        while self.device is None and time.time() < deadline:
            time.sleep(0.2)
            self.device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
        if self.device is None:
            sys.exit("diag/ledring not found (4348:55e6): flash it with `make APP=ledring flash`, then reset the board")
        try:
            self.device.set_configuration()
        except usb.core.USBError:
            pass
        self.sequence = 0
        self.drain()

    def heartbeats(self):
        """print the board's heartbeats until interrupted"""
        while True:
            try:
                data = bytes(self.device.read(ENDPOINT_IN, PACKET, timeout=READ_TIMEOUT_MS))
            except usb.core.USBError:
                print("  no heartbeat for 3 s: the probe is NOT running (or is inside a long script)")
                continue
            if data[0] == HEARTBEAT_SEQUENCE and data[1] == HEARTBEAT_MARK:
                seconds, scripts, status, stat, ctrl, ah, al, cn = struct.unpack("<HHBBBBBB", data[4:14])
                print(f"  alive {seconds:5d} s; {scripts} scripts run, the last {STATUS.get(status, status)}; LED_STAT "
                      f"{stat:02X} LED_CTRL {ctrl:02X} address {ah:02X}{al:02X} count {cn}")

    def drain(self):
        while True:
            try:
                self.device.read(ENDPOINT_IN, PACKET, timeout=100)
            except usb.core.USBError:
                return

    def run2(self, first, second, timeout_ms=None):
        """two scripts back to back: the engine's setup (nothing armed), then the experiment"""
        self.run(first)
        return self.run(second, timeout_ms)

    def run(self, steps, timeout_ms=None):
        """steps: bytes of the script; returns the result's payload (status checked)"""
        timeout_ms = timeout_ms or READ_TIMEOUT_MS
        self.sequence = self.sequence % 0xFF + 1         # 1..255: sequence 0 is the heartbeat's
        packet = bytes([self.sequence]) + steps + bytes([OP_END])
        assert len(packet) <= PACKET, f"script of {len(packet)} bytes: split it"
        self.device.write(ENDPOINT_OUT, packet, timeout=READ_TIMEOUT_MS)
        parts, got = None, {}
        while parts is None or len(got) < parts:
            try:
                data = bytes(self.device.read(ENDPOINT_IN, PACKET, timeout=timeout_ms))
            except usb.core.USBError as error:
                raise RuntimeError(f"no reply ({error}): the board may have reset (watchdog) - is it re-enumerating?")
            if data[0] != self.sequence:
                continue
            parts = data[2]
            got[data[1]] = data[REPLY_HEADER:REPLY_HEADER + data[3]]
        result = b"".join(got[k] for k in range(parts))
        status, step = result[0], result[1]
        if status:
            raise RuntimeError(f"script stopped at step {step}: {STATUS.get(status, status)}")
        return result[2:]


# ---------------------------------------------------------------- script builders
def w(address, value): return bytes([OP_WRITE]) + struct.pack(">HB", address, value)
def r(address): return bytes([OP_READ]) + struct.pack(">H", address)
def delay(loops): return bytes([OP_DELAY]) + struct.pack(">H", loops)
def trace(samples, spacing): return bytes([OP_TRACE]) + struct.pack(">HB", samples, spacing)
def wait(address, mask, value, ceiling=0xFFFF): return bytes([OP_WAIT]) + struct.pack(">HBBH", address, mask, value, ceiling)
def capture(bits, writes=(), ceiling=QUIET_CEILING, edge=None):
    """one sample a bit at the LEDC edge E01 found; writes: [(at bit, address, value)] made inside the capture"""
    out = bytes([OP_CAPTURE]) + struct.pack(">HBBB", bits, ceiling, CAPTURE_SETTLE if edge is None else edge, len(writes))
    for at, address, value in writes:
        out += struct.pack(">HHB", at, address, value)
    return out
def fill(address, length, kind, seed=0): return bytes([OP_FILL]) + struct.pack(">HHBB", address, length, kind, seed)
def dump(address, length): return bytes([OP_DUMP]) + struct.pack(">HH", address, length)
def rearm(blocks, delay_loops, words, address): return bytes([OP_REARM]) + struct.pack(">HHBH", blocks, delay_loops, words, address)
def topup(writes, spacing, count, flags, address): return bytes([OP_TOPUP]) + struct.pack(">HHBBH", writes, spacing, count, flags, address)
def stamp(): return bytes([OP_STAMP])
def fetchtime(events, ceiling=4): return bytes([OP_FETCHTIME, events, ceiling])
def ring(base, slot_bytes, revolutions): return bytes([OP_RING]) + struct.pack(">HBH", base, slot_bytes, revolutions)
def copy(source, destination, length, kind=COPY_KIND_COPY): return bytes([OP_COPY]) + struct.pack(">HHBB", source, destination, length, kind)
def model(words, lines, load_reload=0, load_spin=0, base=0x0C00):
    return bytes([OP_MODEL]) + struct.pack(">BHBBH", words, lines, load_reload, load_spin, base)
def arm(address, words): return w(LED_DMA_AH, address >> 8) + w(LED_DMA_AL, address & 0xFF) + w(LED_DMA_CN, words)
def setup(divisor, ctrl=RUN_DMA):
    """the engine stopped and cleared, then the clock and mode set; nothing armed"""
    return w(LED_CTRL, RUN | bLED_CLR_ALL) + w(LED_CTRL, RUN) + w(LED_STAT, bLED_IF_DMA_END | bLED_IF_FIFO_REQ) + \
           w(LED_CK_SE, divisor) + w(LED_CTRL, ctrl)
def bits_for_words(words): return words * BITS_PER_WORD


def stamped(p, *regions, length=0x200):
    p.run(b"".join(fill(region, length, FILL_ADDRESS_STAMP) for region in regions))


# ---------------------------------------------------------------- reading a capture
def bits_of(raw, edges_missing, edges_asked):
    payload, missing = raw[:-2], struct.unpack("<H", raw[-2:])[0]
    total = edges_asked - missing
    bits = []
    for byte in payload:
        bits += [(byte >> (7 - k)) & 1 for k in range(8)]
    return bits[:total]


def words_from(bits):
    """the stream as 16-bit words, choosing the edge phase and bit offset that make it read as address stamps"""
    best = None
    for phase in (0,):
        data = bits
        for offset in range(BITS_PER_WORD):
            words = [int("".join(map(str, data[k:k + BITS_PER_WORD])), 2)
                     for k in range(offset, len(data) - BITS_PER_WORD + 1, BITS_PER_WORD)]
            score = sum(1 for a, b in zip(words, words[1:]) if b == a + 2)
            if best is None or score > best[0]:
                best = (score, phase, offset, words)
    return best


def runs(words):
    """a stamped stream as runs: [(first address, last address, words)]; any break is a jump, a repeat or a non-stamp"""
    out = []
    for word in words:
        if out and word == out[-1][1] + 2:
            out[-1][1] = word; out[-1][2] += 1
        else:
            out.append([word, word, 1])
    return [tuple(x) for x in out]


def show_runs(words, limit=12):
    text = ", ".join(f"{a:04X}..{b:04X}({n})" if n > 1 else f"{a:04X}" for a, b, n in runs(words)[:limit])
    more = len(runs(words)) - limit
    return text + (f", and {more} more runs" if more > 0 else "")


def captured(p, prep, script, edges):
    raw = p.run2(prep, script + capture(edges))
    return finish_capture(raw, edges, getattr(p, "alignment", None))


def finish_capture(raw, edges, alignment=None):
    """alignment: E01's (phase, offset), for a stream that is not address stamps and so cannot choose its own"""
    bits = bits_of(raw, None, edges)
    if alignment is not None:
        phase, offset = alignment
        data = bits
        words = [int("".join(map(str, data[k:k + BITS_PER_WORD])), 2)
                 for k in range(offset, len(data) - BITS_PER_WORD + 1, BITS_PER_WORD)]
        return bits, words
    score, phase, offset, words = words_from(bits)
    return bits, words


def traced(raw):
    return [tuple(raw[k:k + 4]) for k in range(0, len(raw) - len(raw) % 4, 4)]


def address_of(sample): return (sample[0] << 8) | sample[1]


# ---------------------------------------------------------------- the experiments
EXPERIMENTS = []
def experiment(func):
    EXPERIMENTS.append(func)
    return func


@experiment
def E00_calibrate(p):
    """the instrument: Fsys cycles per DELAY loop and per script step"""
    raw = p.run(stamp() + stamp() + delay(1000) + stamp())
    t0, t1, t2 = struct.unpack("<HHH", raw)
    step = (t1 - t0) & 0xFFFF
    per_loop = ((t2 - t1) & 0xFFFF - step) / 1000
    print(f"  a STAMP step costs {step} cycles; a DELAY loop {per_loop:.2f} cycles")
    p.cycles_per_loop = per_loop


@experiment
def E01_capture_sanity(p):
    """the chip reading its own pin: one block of 16 stamped words at the slow clock must read back as 0C00..0C1E"""
    global capture_edge
    stamped(p, REGION_A)
    expect = list(range(REGION_A, REGION_A + 32, 2))
    ok = False
    for edge, name in ((CAPTURE_EVERY_EDGE, "every"), (CAPTURE_RISING, "rising"), (CAPTURE_FALLING, "falling")):
        raw = p.run2(setup(SLOW), arm(REGION_A, 16) + capture(bits_for_words(18), edge=edge))
        bits = bits_of(raw, None, bits_for_words(18))
        score, phase, offset, words = words_from(bits)
        # the first word may be partly out before the capture starts (a script step costs ~350 cycles, a slow bit 255),
        # so every word after it is the test
        good = any(words[k:k + 15] == expect[1:] for k in range(3))
        print(f"  sampled at the {name} edge: {len(bits)} bits; read as {show_runs(words)}")
        if good and not ok:
            ok, capture_edge, p.alignment = True, edge, (phase, offset)
    print("  VERDICT: the capture is exact" if ok else
          "  VERDICT: CAPTURE NOT TRUSTED - the pin does not read back the stamps; later captures are not evidence")
    p.capture_ok = ok


@experiment
def E02_end_of_block(p):
    """what the pin and clock do after a block ends: does LEDC stop, what level does LED0 hold"""
    stamped(p, REGION_A)
    raw = p.run2(setup(SLOW), arm(REGION_A, 4) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) +
                delay(4000) + r(LED_STAT) + bytes([OP_PIN]) + delay(4000) + r(LED_STAT) + bytes([OP_PIN]))
    met, used = raw[0], struct.unpack("<H", raw[1:3])[0]
    s1, p1, s2, p2 = raw[3:7]
    print(f"  DMA end {'seen' if met else 'NOT seen'} after {used} loops; then LED_STAT {s1:02X} pin {(p1 >> 2) & 1}, "
          f"later LED_STAT {s2:02X} pin {(p2 >> 2) & 1}")
    print(f"  FIFO {'empty' if s2 & bLED_FIFO_EMPTY else 'NOT empty'}; LEDC level {(s1 >> 4) & 1} then {(s2 >> 4) & 1} "
          f"({'still toggling' if (s1 ^ s2) & bLED_CLOCK else 'still (or toggled an even number of times)'})")


@experiment
def E03_after_the_end(p):
    """the address and count registers after a block: does the address stay past the block's end"""
    raw = p.run2(setup(FAST), arm(REGION_A, 8) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) + delay(200) +
                r(LED_DMA_AH) + r(LED_DMA_AL) + r(LED_DMA_CN))
    address = (raw[3] << 8) | raw[4]
    print(f"  armed {REGION_A:04X} x 8 words; after the end the address reads {address:04X} "
          f"({address - REGION_A:+d} bytes), the count {raw[5]}")
    print("  VERDICT: the address is left past the block (auto-increment), the count at 0" if address == REGION_A + 16 and raw[5] == 0
          else "  VERDICT: unexpected - see the numbers")


@experiment
def E04_count_only_resume(p):
    """after a block ends, writing only LED_DMA_CN: does the next block continue from where the address was"""
    stamped(p, REGION_A)
    raw = p.run2(setup(SLOW), arm(REGION_A, 4) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) +
                 w(LED_DMA_CN, 4) + capture(bits_for_words(6)))
    bits, words = finish_capture(raw[3:], bits_for_words(6))
    print(f"  4 words to the end, then only the count written: the next block reads {show_runs(words)}")
    rs = runs(words)
    if rs and rs[0][0] >= REGION_A + 8:
        print("  VERDICT: it carried on from where the address was left (a count write alone re-arms, address continuing)")
    elif rs and rs[0][0] == REGION_A:
        print("  VERDICT: it restarted at the block's first address (the start address is held somewhere)")
    else:
        print("  VERDICT: see the runs")


@experiment
def E05_count_zero(p):
    """a block armed with LED_DMA_CN = 0: nothing, 256 words, or no end at all"""
    raw = p.run2(setup(FAST), arm(REGION_A, 0) + trace(120, 250))
    t = traced(raw)
    first, last = address_of(t[0]), address_of(t[-1])
    ends = sum(1 for s in t if s[3] & bLED_IF_DMA_END)
    counts = [s[2] for s in t]
    print(f"  address {first:04X} -> {last:04X} ({(last - first) % ADDRESS_SPACE} bytes); counts {counts[:6]}..{counts[-4:]}; "
          f"end flag seen in {ends} of {len(t)} samples")
    advanced = (last - first) % ADDRESS_SPACE
    if advanced == 0:
        print("  VERDICT: CN = 0 sends nothing")
    elif advanced == 512:
        print("  VERDICT: CN = 0 means 256 words (the counter wraps once and stops)")
    else:
        print(f"  VERDICT: CN = 0 ran {advanced // 2} words and {'stopped' if ends else 'HAD NOT STOPPED'} - "
              "if it never stops, a zero count is an endless stream")


@experiment
def E06_end_cleared_without_count(p):
    """the end flag cleared through LED_STAT, the count never written: does the counter run on past zero"""
    raw = p.run2(setup(FAST), arm(REGION_A, 4) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) +
                w(LED_STAT, bLED_IF_DMA_END) + trace(40, 250))
    t = traced(raw[3:])                               # the wait step's 3 bytes first (the first run read them as trace)
    moved = (address_of(t[-1]) - address_of(t[0])) % ADDRESS_SPACE
    print(f"  after the flag was cleared: address moved {moved} bytes, count {t[0][2]} -> {t[-1][2]}")
    print("  VERDICT: the engine stays stopped: clearing the flag is not a re-arm" if moved == 0 else
          "  VERDICT: IT RUNS ON with no count written - the counter wrapped past zero")


@experiment
def E06b_run_on_traced(p):
    """E06's run-on followed for longer: does it ever stop, and does the end flag come back at each zero crossing"""
    raw = p.run2(setup(FAST), arm(REGION_A, 4) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) +
                 w(LED_STAT, bLED_IF_DMA_END) + trace(200, 30))
    t = traced(raw[3:])
    total, crossings, flags = 0, 0, 0
    for a, b in zip(t, t[1:]):
        total += (address_of(b) - address_of(a)) % ADDRESS_SPACE
        crossings += b[2] > a[2]                      # the count went up: it passed zero
        flags += bool(b[3] & bLED_IF_DMA_END)
    moving_at_end = address_of(t[-1]) != address_of(t[-2])
    print(f"  over {len(t)} samples: {total} bytes ({total // 2} words), the count passed zero {crossings} times, "
          f"the end flag set in {flags} samples; still moving at the last sample: {moving_at_end}")
    print("  VERDICT: once the flag is cleared the engine RUNS FOREVER, the count wrapping: the DMA never stops by itself"
          if moving_at_end and crossings >= 2 else "  VERDICT: it stops after a while - see the numbers")


@experiment
def E06c_run_on_gapless(p):
    """across the count's zero crossings in the run-on: is the stamped stream one straight run (gapless, no repeat)"""
    p.run(fill(REGION_A, 0x0C00, FILL_ADDRESS_STAMP))
    raw = p.run2(setup(SLOW), arm(REGION_A, 4) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) +
                 w(LED_STAT, bLED_IF_DMA_END) + capture(bits_for_words(300)))
    bits, got = finish_capture(raw[3:], bits_for_words(300))
    print(f"  300 words of the run-on from {REGION_A:04X} (the count wraps every 256): {show_runs(got)}")
    rs = runs(got)
    longest = max((n for a, b, n in rs), default=0)
    print("  VERDICT: GAPLESS across the zero crossing - one straight run of addresses" if longest >= 280 else
          f"  VERDICT: the run breaks (longest straight run {longest} words) - see where")


@experiment
def E07_topup_count_only_slow(p):
    """the count rewritten mid-block, every 2 words, never reaching 0: is the stream one straight run of addresses"""
    stamped(p, REGION_A, length=0x400)
    words = 40
    writes = [(bits_for_words(k), LED_DMA_CN, 4) for k in range(2, words, 2)][:MAX_CAPTURE_WRITES]
    raw = p.run2(setup(SLOW), arm(REGION_A, 4) + capture(bits_for_words(22), writes))
    bits, got = finish_capture(raw, bits_for_words(22))
    print(f"  count 4, rewritten to 4 every 2 words ({len(writes)} times): {show_runs(got)}")
    rs = runs(got)
    if rs and rs[0][2] >= 18:
        print("  VERDICT: ONE STRAIGHT RUN past every original block end - the count is a live 'words left' register; "
              "topping it up keeps the stream going with no DMA end and no deadline")
    else:
        print("  VERDICT: the top-up broke the stream - see the runs")


@experiment
def E08_address_write_mid_block(p):
    """the address written mid-block (both bytes): does the output jump, and how many words late (the FIFO)"""
    stamped(p, REGION_A, REGION_B)
    at = bits_for_words(4)
    raw = p.run2(setup(SLOW), arm(REGION_A, 16) +
                capture(bits_for_words(18), [(at, LED_DMA_AH, REGION_B >> 8), (at + 1, LED_DMA_AL, REGION_B & 0xFF)]))
    bits, got = finish_capture(raw, bits_for_words(18))
    print(f"  16 words from {REGION_A:04X}; at word 4 the address set to {REGION_B:04X}: {show_runs(got)}")
    rs = runs(got)
    if len(rs) >= 2 and rs[1][0] == REGION_B:
        print(f"  VERDICT: the address takes effect AT ONCE (the jump shows after {rs[0][2]} words: "
              f"{rs[0][2] - 4} more were already fetched - that is the FIFO's depth in words, plus the shifter)")
    elif rs and rs[0][2] >= 16:
        print("  VERDICT: the write did nothing to this block (latched for later? see E11)")
    else:
        print("  VERDICT: see the runs")


@experiment
def E09_which_byte_commits(p):
    """the address's two bytes written alone mid-block: does AH or AL commit the jump"""
    stamped(p, REGION_A, REGION_B)
    for name, register, value in (("AL alone", LED_DMA_AL, 0x40), ("AH alone", LED_DMA_AH, REGION_B >> 8)):
        raw = p.run2(setup(SLOW), arm(REGION_A, 12) + capture(bits_for_words(14), [(bits_for_words(3), register, value)]))
        bits, got = finish_capture(raw, bits_for_words(14))
        print(f"  {name} ({value:02X}) at word 3: {show_runs(got)}")


@experiment
def E10_count_mid_block_shorter(p):
    """a smaller count written mid-block: does the block shorten at once (live) or does the next one take it (latched)"""
    stamped(p, REGION_A)
    raw = p.run2(setup(SLOW), arm(REGION_A, 12) + capture(bits_for_words(16), [(bits_for_words(2), LED_DMA_CN, 2)]))
    bits, got = finish_capture(raw, bits_for_words(16))
    sent = sum(n for a, b, n in runs(got) if REGION_A <= a < REGION_A + 0x100)
    print(f"  12 words, the count set to 2 at word 2: {show_runs(got)}  ({sent} stamped words out)")
    print("  VERDICT: LIVE - the write replaced the words left" if sent <= 8 else
          "  VERDICT: the block ran its full length - the count may be latched for the next block (E11)")


@experiment
def E11_next_block_on_its_own(p):
    """address B and a count written mid-block, then nothing at the end: does a second block start by itself"""
    stamped(p, REGION_A, REGION_B)
    at = bits_for_words(2)
    raw = p.run2(setup(SLOW), arm(REGION_A, 6) + capture(bits_for_words(20), [(at, LED_DMA_AH, REGION_B >> 8), (at + 1, LED_DMA_AL, REGION_B & 0xFF)]))
    bits, got = finish_capture(raw, bits_for_words(20))
    print(f"  6 words at {REGION_A:04X}; address {REGION_B:04X} written at word 2, no count: {show_runs(got)}")
    rs = runs(got)
    if any(a == REGION_B for a, b, n in rs) and sum(n for a, b, n in rs) > 6:
        print("  VERDICT: the stream went on at B past the first block's length - look for a latched second block")
    else:
        print("  VERDICT: no second block started by itself")


@experiment
def E12_dma_enable_pause(p):
    """bLED_DMA_EN cleared mid-block then set again: pause and resume at the same address, or restart, or stop"""
    stamped(p, REGION_A)
    raw = p.run2(setup(SLOW), arm(REGION_A, 12) + capture(bits_for_words(14), [(bits_for_words(3), LED_CTRL, RUN)]))
    bits, got = finish_capture(raw, bits_for_words(14))
    state = p.run(r(LED_DMA_AH) + r(LED_DMA_AL) + r(LED_DMA_CN) + r(LED_STAT))
    print(f"  DMA off at word 3: {show_runs(got)}; held at address {(state[0] << 8) | state[1]:04X} count {state[2]} "
          f"LED_STAT {state[3]:02X}")
    raw = p.run(w(LED_CTRL, RUN_DMA) + capture(bits_for_words(12)))
    bits, got = finish_capture(raw, bits_for_words(12))
    print(f"  DMA on again: {show_runs(got)}")


@experiment
def E13_clear_all_mid_block(p):
    """bLED_CLR_ALL pulsed mid-block: what it resets - FIFO, count, address"""
    raw = p.run2(setup(FAST), arm(REGION_A, 200) + delay(100) + r(LED_DMA_AH) + r(LED_DMA_AL) + r(LED_DMA_CN) +
                w(LED_CTRL, RUN_DMA | bLED_CLR_ALL) + w(LED_CTRL, RUN_DMA) +
                r(LED_DMA_AH) + r(LED_DMA_AL) + r(LED_DMA_CN) + r(LED_STAT) + delay(100) + r(LED_DMA_AH) + r(LED_DMA_AL) + r(LED_DMA_CN))
    before = ((raw[0] << 8) | raw[1], raw[2])
    after = ((raw[3] << 8) | raw[4], raw[5])
    later = ((raw[7] << 8) | raw[8], raw[9])
    print(f"  before: address {before[0]:04X} count {before[1]}; after the pulse {after[0]:04X} count {after[1]} "
          f"LED_STAT {raw[6]:02X}; later {later[0]:04X} count {later[1]}")


@experiment
def E14_register_widths(p):
    """how many bits the address and count registers really hold (0xFF written, read back)"""
    raw = p.run2(setup(FAST, RUN), w(LED_DMA_AH, 0xFF) + w(LED_DMA_AL, 0xFF) + r(LED_DMA_AH) + r(LED_DMA_AL) +
                w(LED_DMA_XH, 0xFF) + w(LED_DMA_XL, 0xFF) + r(LED_DMA_XH) + r(LED_DMA_XL) + w(LED_CK_SE, 0xFF) + r(LED_CK_SE))
    mask = (raw[0] << 8) | raw[1]
    print(f"  AH {raw[0]:02X} AL {raw[1]:02X}  XH {raw[2]:02X} XL {raw[3]:02X}  CK_SE {raw[4]:02X} "
          f"-> the address register holds {bin(mask).count('1')} bits ({mask:04X})")
    p.address_mask = (raw[0] << 8) | raw[1]


@experiment
def E15_address_wrap(p):
    """a block started near the top of the address space: does the counter wrap to 0x0000"""
    start = ADDRESS_SPACE - 0x40
    raw = p.run2(setup(FAST), arm(start, 64) + trace(100, 0))
    t = traced(raw)
    addresses = [address_of(s) for s in t]
    wrapped = any(b < a for a, b in zip(addresses, addresses[1:]))
    print(f"  from {start:04X}: {addresses[0]:04X} ... {max(addresses):04X} ... {addresses[-1]:04X}")
    print("  VERDICT: THE ADDRESS WRAPS to the bottom of the space" if wrapped else
          "  VERDICT: no wrap seen (it stopped, or went past - see the numbers)")


@experiment
def E16_what_the_dma_reads_past_xram(p):
    """the DMA's view of 0x1800-0x1FFF (no xRAM there): zeros, ones, or a mirror of xRAM below"""
    stamped(p, REGION_A)
    for start in (0x1800, 0x1C00):
        bits, got = captured(p, setup(SLOW), arm(start, 16), bits_for_words(17))
        cpu = p.run(dump(start, 32))
        mirrors = {base: p.run(dump(base, 32)) for base in (start - 0x1800, start - 0x1000, start - 0x0800)}
        dma_bytes = b"".join(struct.pack(">H", x) for x in got[:16])
        hit = [f"{base:04X}" for base, data in mirrors.items() if data[:len(dma_bytes)] == dma_bytes]
        print(f"  DMA from {start:04X}: {dma_bytes[:16].hex(' ')}; CPU reads {cpu[:16].hex(' ')}; "
              f"{'MIRRORS ' + ', '.join(hit) if hit else 'matches no xRAM below'}")


@experiment
def E17_cpu_view_past_xram(p):
    """the CPU's MOVX view past xRAM, for comparison with E16"""
    for start in (0x1800, 0x1A00, 0x1E00):
        print(f"  {start:04X}: {p.run(dump(start, 16)).hex(' ')}")


@experiment
def E18_undocumented_registers_read(p):
    """the LED block's unnamed addresses, read idle and while a block runs: does anything move with the DMA"""
    idle = p.run2(setup(FAST, RUN), b"".join(r(a) for a in LED_UNDOCUMENTED))
    busy = p.run2(setup(FAST), arm(REGION_A, 200) + b"".join(r(a) for a in LED_UNDOCUMENTED) + delay(50) +
                 b"".join(r(a) for a in LED_UNDOCUMENTED))
    n = len(LED_UNDOCUMENTED)
    for k, address in enumerate(LED_UNDOCUMENTED):
        moved = busy[k] != busy[n + k]
        print(f"  {address:04X}: idle {idle[k]:02X}, running {busy[k]:02X} then {busy[n + k]:02X}"
              f"{'  <- CHANGES WHILE THE DMA RUNS' if moved else ''}")


@experiment
def E19_undocumented_registers_write(p):
    """(--write-reserved only) each unnamed address written 0xFF and 0x00 and read back; the watchdog catches a hang"""
    if not getattr(p, "write_reserved", False):
        print("  skipped: run with --write-reserved (a write to an undescribed register could change the chip's state "
              "until reset; the watchdog turns a hang into a reset)")
        return
    for address in LED_UNDOCUMENTED:
        raw = p.run2(setup(FAST, RUN), r(address) + w(address, 0xFF) + r(address) + w(address, 0x00) + r(address))
        print(f"  {address:04X}: {raw[0]:02X} -> wrote FF reads {raw[1]:02X} -> wrote 00 reads {raw[2]:02X}"
              f"{'  <- HOLDS A VALUE: a register' if raw[1] != raw[0] or raw[2] != raw[0] else ''}")


@experiment
def E20_cpu_byte_into_the_fifo(p):
    """LED_DATA written while the DMA runs: is the byte put into the stream between DMA words"""
    stamped(p, REGION_A)
    raw = p.run2(setup(SLOW), arm(REGION_A, 10) + capture(bits_for_words(13), [(bits_for_words(3), LED_DATA, 0xA5)]))
    bits, got = finish_capture(raw, bits_for_words(13))
    stream = "".join(map(str, bits[1::2]))
    print(f"  0xA5 written at word 3: {show_runs(got)}; 10100101 in the stream: {'yes' if '10100101' in stream else 'no'}")


@experiment
def E21_aux_pointer_mode_11(p):
    """channel mode 11 (two buffers): does LED_DMA_X advance with the main pointer, and run on after the main ends"""
    mode = RUN_DMA | bLED_CHAN_MOD1 | bLED_CHAN_MOD0
    raw = p.run2(setup(FAST, mode), w(LED_DMA_XH, REGION_B >> 8) + w(LED_DMA_XL, REGION_B & 0xFF) + arm(REGION_A, 8) +
                trace(6, 40) + wait(LED_STAT, bLED_IF_DMA_END, bLED_IF_DMA_END) + delay(400) +
                r(LED_DMA_XH) + r(LED_DMA_XL) + r(LED_DMA_AH) + r(LED_DMA_AL))
    t = traced(raw[:24])
    x = (raw[27] << 8) | raw[28]
    a = (raw[29] << 8) | raw[30]
    print(f"  main {REGION_A:04X} x 8, aux {REGION_B:04X}: after the end main {a:04X} ({a - REGION_A:+d}), "
          f"aux {x:04X} ({x - REGION_B:+d})")
    p.run(setup(FAST, RUN))


@experiment
def E22_rearm_deadline(p):
    """the re-arm at DMA end made later and later, at each bit clock: where the FIFO first runs dry"""
    for divisor in (2, 3, 4, 6, 8):
        line = []
        for delay_loops in (0, 2, 4, 8, 12, 16, 24, 32, 48, 64):
            raw = p.run2(setup(divisor), rearm(200, delay_loops, 32, REGION_A))
            fifo_min, done, missed = raw[0], *struct.unpack("<HH", raw[1:5])
            line.append(f"{delay_loops}:{fifo_min}")
            if fifo_min == 0:
                break
        rate = FSYS_HZ / divisor / 1e6
        print(f"  {rate:5.1f} Mbit/s  delay loops:FIFO min  " + "  ".join(line))
    print("  (FIFO min 0 = it ran dry at least once; the delay where it first does, times E00's cycles a loop, is the slack)")


@experiment
def E23_topup_at_speed(p):
    """the top-up at 28.8 Mbit/s: the count rewritten every so often, address untouched; no DMA end, no empty FIFO, and
    the address advanced by exactly the words the clock sent, if the count is a live 'words left' register"""
    for count, spacing in ((64, 20), (32, 10), (8, 3), (255, 200)):
        raw = p.run2(setup(FAST), stamp() + topup(300, spacing, count, 0, REGION_A) + stamp())
        t0 = struct.unpack("<H", raw[0:2])[0]
        fifo_min, ends, empties = raw[2], *struct.unpack("<HH", raw[3:7])
        address = (raw[7] << 8) | raw[8]
        t1 = struct.unpack("<H", raw[10:12])[0]
        cycles = (t1 - t0) & 0xFFFF
        expected = cycles // (BITS_PER_WORD * FAST) * 2
        print(f"  count {count:3d} every {spacing:3d} loops: FIFO min {fifo_min}, DMA ends {ends}, FIFO empty {empties}; "
              f"address moved {(address - REGION_A) % ADDRESS_SPACE} bytes in {cycles} cycles (the clock alone: ~{expected % ADDRESS_SPACE})")
    print("  (cycles wrap at 65536: a long run reads short. No ends, no empties, and the address moving with the clock = "
          "a stream with no deadline)")
    raw = p.run2(setup(FAST), topup(300, 20, 64, TOPUP_ADDRESS, REGION_A))
    print(f"  the old play_ch559 coding (address AND count every time): FIFO min {raw[0]}, ends "
          f"{struct.unpack('<H', raw[1:3])[0]}, empties {struct.unpack('<H', raw[3:5])[0]}")


@experiment
def E24_count_readback(p):
    """LED_DMA_CN read straight after it is written, and as the block runs: the written value, or words left"""
    raw = p.run2(setup(SLOW), arm(REGION_A, 10) + r(LED_DMA_CN) + delay(2000) + r(LED_DMA_CN) + delay(2000) + r(LED_DMA_CN))
    print(f"  written 10; read {raw[0]}, then {raw[1]}, then {raw[2]} as the block ran")


# ================================================================ THE DATA FOR THE TRANSPORT DECISION (2026-12-13)
RING_SLOTS = 4                                         # diag/ledring RING_SLOTS
LINE_WORDS = (95, 115)                                 # the maze plan's NTSC line (generated ch559_video_timing.h), and
                                                       # the longest a 28.8 Mbit/s line can be (63.56 us x 28.8 MHz / 16)
AUDIO_FEED_HZ = 27_273                                 # ch559_audio_sd.h: the feed's interrupts a second at 545 kbaud
TIMER1_DIVIDE = 12                                     # Timer1 at Fsys/12 (T2MOD bT1_CLK clear)
TIMER1_SPAN = 256


@experiment
def E30_fetch_timing(p):
    """when the DMA fetches: Fsys cycles between rises of the FIFO count, at each bit clock (the window an address change has)"""
    for divisor in (2, 3, 4, 6):
        raw = p.run2(setup(divisor), arm(REGION_A, 255) + fetchtime(60))
        stamps = [struct.unpack("<H", raw[k:k + 2])[0] for k in range(0, len(raw) - 1, 2)]
        gaps = [(b - a) & 0xFFFF for a, b in zip(stamps, stamps[1:])]
        word = BITS_PER_WORD * divisor
        print(f"  {FSYS_HZ / divisor / 1e6:5.1f} Mbit/s (a word every {word} cycles): {len(stamps)} fetches; gaps "
              f"min {min(gaps)} median {sorted(gaps)[len(gaps) // 2]} max {max(gaps)}" if gaps else f"  {divisor}: no fetches seen")


@experiment
def E31_deadline_free_ring(p):
    """the ring with no deadline: 4 slots and a mirror of slot 0 back to back, the count topped up, the jump made just
    after a fetch; how many revolutions, and was there ever an empty FIFO, an overrun, or a jump that ran too long"""
    for words in LINE_WORDS:
        slot_bytes = words * 2
        p.run(fill(REGION_A, slot_bytes * (RING_SLOTS + 1), FILL_ADDRESS_STAMP))
        p.run(copy(REGION_A, REGION_A + RING_SLOTS * slot_bytes, slot_bytes))
        for divisor in (2, 3, 4):
            revolutions = 20000
            seconds = revolutions * RING_SLOTS * words * BITS_PER_WORD * divisor / FSYS_HZ
            raw = p.run2(setup(divisor), ring(REGION_A, slot_bytes, revolutions), timeout_ms=int(seconds * 1000) + 5000)
            jumps, overruns, empties, timeouts = struct.unpack("<HHHH", raw[:8])
            jump_max, jump_min, fifo_min = raw[8], raw[9], raw[10]
            gap = BITS_PER_WORD * divisor
            print(f"  {words} words a line, {FSYS_HZ / divisor / 1e6:4.1f} Mbit/s: {jumps} revolutions in {seconds:.1f} s; "
                  f"empties {empties}, overruns {overruns}, fetches missed {timeouts}; FIFO min {fifo_min}; "
                  f"fetch seen -> jump written {jump_min}-{jump_max} cycles (a fetch every {gap})")
    print("  (the jump is safe if 'fetch seen -> jump written' plus the poll's lateness stays under the fetch gap)")


@experiment
def E32_line_into_slot_cost(p):
    """what writing a line into a slot costs, in assembly: a template copied, or a blank stretch filled"""
    for words in LINE_WORDS:
        n = words * 2
        c = struct.unpack("<H", p.run(copy(REGION_A, REGION_B, n)))[0]
        f = struct.unpack("<H", p.run(copy(0x0000, REGION_B, n, COPY_KIND_FILL)))[0]
        line = FSYS_HZ / 15734.26
        print(f"  {n} bytes: copy {c} cycles ({c / n:.1f} a byte, {100 * c / line:.0f}% of a line), "
              f"fill {f} cycles ({f / n:.1f} a byte, {100 * f / line:.0f}% of a line)")
    print("  (each includes a STAMP's own cost; E00 measures it)")


@experiment
def E33_todays_transport_model(p):
    """today's re-arm (INT0, high priority, core/tv_ring.c's instructions) beside a load at the same priority: the
    FIFO at the count write, and how often it was empty (a line started late)"""
    audio_reload = TIMER1_SPAN - round(FSYS_HZ / AUDIO_FEED_HZ / TIMER1_DIVIDE)
    loads = [(0, 0, "no load"), (audio_reload, 6, "the audio feed's rate, ~30 cycles"),
             (audio_reload, 12, "the audio feed's rate, ~50 cycles"), (TIMER1_SPAN - 56, 6, "4x the feed's rate, ~30 cycles"),
             (TIMER1_SPAN - 56, 20, "4x the feed's rate, ~75 cycles")]
    for words in LINE_WORDS:
        for divisor in (2, 3):
            for reload, spin, name in loads:
                lines = 20000
                seconds = lines * words * BITS_PER_WORD * divisor / FSYS_HZ
                raw = p.run2(setup(divisor), model(words, lines, reload, spin, REGION_A), timeout_ms=int(seconds * 1000) + 5000)
                done_lines, entry_min, cn_min, empties, loads_done, done = struct.unpack("<HBBHHB", raw[:9])
                print(f"  {words} words, {FSYS_HZ / divisor / 1e6:4.1f} Mbit/s, {name:34s}: {done_lines} lines, FIFO min "
                      f"at entry {entry_min}, at the count write {cn_min}; empty at the count write {empties} times; "
                      f"{loads_done} load interrupts{'' if done else '  (DID NOT FINISH)'}")
    print("  (the model writes the count ~7 cycles later than core/tv_ring.c: it errs towards empties)")


def main(argv):
    if "--list" in argv:
        for e in EXPERIMENTS:
            print(f"{e.__name__}: {e.__doc__.splitlines()[0]}")
        return
    wanted = [a for a in argv if not a.startswith("--")]
    p = Probe()
    if "--bootloader" in argv:
        packet = bytes([1, OP_BOOTLOADER]) + struct.pack(">H", BOOTLOADER_KEY) + bytes([OP_END])
        p.device.write(ENDPOINT_OUT, packet, timeout=READ_TIMEOUT_MS)
        print("sent: the board should now re-enumerate as the ROM bootloader (4348:55e0); then make APP=ledring flash")
        return
    if "--heartbeat" in argv:
        p.heartbeats()
    p.write_reserved = "--write-reserved" in argv
    for e in EXPERIMENTS:
        if wanted and not any(e.__name__.startswith(w) for w in wanted) and e.__name__ != "E00_calibrate":
            continue
        print(f"{e.__name__}: {e.__doc__.splitlines()[0]}")
        try:
            e(p)
        except RuntimeError as error:
            print(f"  FAILED: {error}")
            usb.util.dispose_resources(p.device)     # release the interface before the next connection claims it
            p = Probe()
            p.write_reserved = "--write-reserved" in argv
        except Exception as error:
            print(f"  ERROR in the experiment's own reading: {type(error).__name__}: {error}")
    p.run(setup(FAST, RUN))                            # leave the engine stopped


if __name__ == "__main__":
    main(sys.argv[1:])
