#!/usr/bin/env python3
"""ch559_emulate.py -- run a CH559 program's real main.bin on the host, with its two video interrupts.

WHY. A renderer's output can only be compared byte for byte with the code it replaces by running the
code that was compiled, and the port has no simulator. This is a plain 8051 interpreter with the two
things this port adds that matter here: opcode 0xA5 (MOVX @DPTR1,A then INC DPTR1, one cycle, WCH's
CH55X instruction notes) and DPS (XBUS_AUX bit 0) selecting which of two data pointers DPL/DPH and
every DPTR instruction mean (core/ch559_isr_dptr.h). Peripherals are modelled only as far as the video
needs: Timer0 in mode 2 overflowing every 256 x 12 cycles while TR0 is set, and the LED DMA, which
sends LED_DMA_CN words of 32 cycles each (16 bits at Fsys/2, LED_CK_SE = 2: ch559_system.h) from
LED_DMA_AH:AL once LED_DMA_CN is written and raises INT0 when it has; MOVX @Ri reaches the xSFR page
when GLOBAL_CFG.bXIR_XSFR is set. Every other SFR is memory: a status bit a program waits on reads
what was last written, so a wait with a timeout runs to its timeout.

CYCLES are WCH's (the notes, as tools/path_cycles.py has them): an instruction that does not jump
costs its byte count; MOVC 5-7, LJMP/LCALL/AJMP/ACALL 5-6, SJMP and a taken JZ/JNZ/JC/JNC 4-5,
JMP @A+DPTR 3-5, RET/RETI 4-5, a taken DJNZ 4-6, a taken CJNE/JB/JNB/JBC 5-7. Both ends are counted;
the clock that times the interrupts runs on the LONGER figure, so the model errs towards lines late.

WHAT IT IS NOT: a model of the LED FIFO, of the USB engine, or of the two-instruction interrupt
latency rules beyond "not straight after RETI". Use it to compare what code computes, and to measure
cycles of code paths; a late line on the board is the board's to report.
"""
import re

TIMER0_PERIOD_CYCLES = 256 * 12          # mode 2, full reload span, Fsys/12 (core/tv_ring.c)
LED_WORD_CYCLES = 16 * 2                 # 16 bits a word, one bit per two Fsys cycles (LED_CK_SE = 2)
SFR_SP, SFR_DPL, SFR_DPH, SFR_P2, SFR_TCON, SFR_IE, SFR_IP = 0x81, 0x82, 0x83, 0xA0, 0x88, 0xA8, 0xB8
SFR_XBUS_AUX, SFR_GLOBAL_CFG, SFR_PSW, SFR_ACC, SFR_B = 0xA2, 0xB1, 0xD0, 0xE0, 0xF0
DPS = 0x01
XIR_XSFR = 0x02
XSFR_PAGE = 0x29                         # pLED_DMA_AH is 0x2984 (core/CH559.h): MOVX @Ri's page
LED_DMA_AH, LED_DMA_AL, LED_DMA_CN = 0x2884, 0x2885, 0x2886
PAGED_LED_DMA_AH, PAGED_LED_DMA_AL, PAGED_LED_DMA_CN = 0x2984, 0x2985, 0x2986
TCON_IE0, TCON_TR0, TCON_TF0 = 0x02, 0x10, 0x20
IE_EA, IE_EX0, IE_ET0 = 0x80, 0x01, 0x02
IP_PX0, IP_PT0 = 0x01, 0x02
VECTOR_INT0, VECTOR_TIMER0 = 0x0003, 0x000B


def parse_map(path):
    symbols = {}
    for line in open(path, errors="replace"):
        match = re.match(r"^(?:[A-Z]:)?\s+([0-9A-F]{8})\s+(_\w+)\s", line)
        if match:
            symbols.setdefault(match.group(2), int(match.group(1), 16))
    return symbols


class Halt(Exception):
    pass


class CH559:
    def __init__(self, binary, symbols):
        self.code = bytearray(binary) + bytearray(0x10000 - len(binary))
        self.symbols = symbols
        self.iram = bytearray(256)       # 0x00-0x7F direct and indirect, 0x80-0xFF indirect only
        self.sfr = bytearray(256)        # 0x80-0xFF direct
        self.xram = bytearray(0x10000)
        self.dptr1 = [0, 0]              # the pointer DPS does NOT select (DPL/DPH hold the one it does)
        self.pc = 0
        self.sfr[SFR_SP] = 0x07
        self.cycles_min = self.cycles_max = 0
        self.timer0_accumulated = 0
        self.dma_busy_until = None       # cycle count at which the transfer in progress completes
        self.dma_address = 0
        self.in_service = []             # priority level of each interrupt being served
        self.after_reti = False
        self.hooks = {}                  # pc -> callable(machine), called before the instruction
        self.on_dma_start = None         # callable(machine, address) when a transfer is armed
        self.instructions = 0
        self.high_cycles = 0             # cycles spent inside a high-priority handler

    # ---------------------------------------------------------------- memory
    def selected_dps(self):
        return self.sfr[SFR_XBUS_AUX] & DPS

    def read_direct(self, address):
        if address < 0x80:
            return self.iram[address]
        return self.sfr[address]

    def write_direct(self, address, value):
        value &= 0xFF
        if address < 0x80:
            self.iram[address] = value
            return
        if address == SFR_XBUS_AUX:
            old = self.sfr[address] & DPS
            new = value & DPS
            if old != new:               # DPL/DPH are banked by DPS: swap the visible pair
                visible = [self.sfr[SFR_DPL], self.sfr[SFR_DPH]]
                self.sfr[SFR_DPL], self.sfr[SFR_DPH] = self.dptr1
                self.dptr1 = visible
        self.sfr[address] = value

    def dptr(self):
        return self.sfr[SFR_DPL] | (self.sfr[SFR_DPH] << 8)

    def set_dptr(self, value):
        self.sfr[SFR_DPL] = value & 0xFF
        self.sfr[SFR_DPH] = (value >> 8) & 0xFF

    def dptr1_value(self):
        if self.selected_dps():
            return self.dptr()
        return self.dptr1[0] | (self.dptr1[1] << 8)

    def set_dptr1_value(self, value):
        if self.selected_dps():
            self.set_dptr(value)
        else:
            self.dptr1 = [value & 0xFF, (value >> 8) & 0xFF]

    def register_address(self, n):
        return (self.sfr[SFR_PSW] & 0x18) + n

    def reg(self, n):
        return self.iram[self.register_address(n)]

    def set_reg(self, n, value):
        self.iram[self.register_address(n)] = value & 0xFF

    def bit_address(self, bit):
        if bit < 0x80:
            return 0x20 + (bit >> 3), bit & 7
        return bit & 0xF8, bit & 7

    def read_bit(self, bit):
        byte, position = self.bit_address(bit)
        return (self.read_direct(byte) >> position) & 1

    def write_bit(self, bit, value):
        byte, position = self.bit_address(bit)
        current = self.read_direct(byte)
        current = (current | (1 << position)) if value else (current & ~(1 << position))
        self.write_direct(byte, current)

    def xram_read(self, address):
        return self.xram[address & 0xFFFF]

    def xram_write(self, address, value):
        address &= 0xFFFF
        self.xram[address] = value & 0xFF
        if address in (LED_DMA_CN, PAGED_LED_DMA_CN):
            base = LED_DMA_AH if address == LED_DMA_CN else PAGED_LED_DMA_AH
            self.dma_address = (self.xram[base] << 8) | self.xram[base + 1]
            self.dma_busy_until = self.cycles_max + (value & 0xFF) * LED_WORD_CYCLES
            if self.on_dma_start:
                self.on_dma_start(self, self.dma_address)

    def ri_address(self, n):
        low = self.reg(n)
        if self.sfr[SFR_GLOBAL_CFG] & XIR_XSFR:
            return (XSFR_PAGE << 8) | low
        return (self.sfr[SFR_P2] << 8) | low

    @property
    def a(self):
        return self.sfr[SFR_ACC]

    @a.setter
    def a(self, value):
        self.sfr[SFR_ACC] = value & 0xFF

    def carry(self):
        return (self.sfr[SFR_PSW] >> 7) & 1

    def set_carry(self, value):
        self.sfr[SFR_PSW] = (self.sfr[SFR_PSW] | 0x80) if value else (self.sfr[SFR_PSW] & 0x7F)

    def push(self, value):
        sp = (self.sfr[SFR_SP] + 1) & 0xFF
        self.sfr[SFR_SP] = sp
        self.iram[sp] = value & 0xFF

    def pop(self):
        sp = self.sfr[SFR_SP]
        value = self.iram[sp]
        self.sfr[SFR_SP] = (sp - 1) & 0xFF
        return value

    # ---------------------------------------------------------------- arithmetic flags
    def add(self, operand, with_carry):
        a = self.a
        c = self.carry() if with_carry else 0
        total = a + operand + c
        psw = self.sfr[SFR_PSW] & ~(0x80 | 0x40 | 0x04)
        if total > 0xFF:
            psw |= 0x80
        if (a & 0x0F) + (operand & 0x0F) + c > 0x0F:
            psw |= 0x40
        if ((a ^ total) & (operand ^ total) & 0x80):
            psw |= 0x04
        self.sfr[SFR_PSW] = psw
        self.a = total

    def subb(self, operand):
        a = self.a
        c = self.carry()
        total = a - operand - c
        psw = self.sfr[SFR_PSW] & ~(0x80 | 0x40 | 0x04)
        if total < 0:
            psw |= 0x80
        if (a & 0x0F) - (operand & 0x0F) - c < 0:
            psw |= 0x40
        if ((a ^ operand) & (a ^ total) & 0x80):
            psw |= 0x04
        self.sfr[SFR_PSW] = psw
        self.a = total

    # ---------------------------------------------------------------- the clock and interrupts
    def tick(self, minimum, maximum):
        self.cycles_min += minimum
        self.cycles_max += maximum
        if self.in_service and self.in_service[-1] == 1:
            self.high_cycles += maximum
        if self.sfr[SFR_TCON] & TCON_TR0:
            self.timer0_accumulated += maximum
            while self.timer0_accumulated >= TIMER0_PERIOD_CYCLES:
                self.timer0_accumulated -= TIMER0_PERIOD_CYCLES
                self.sfr[SFR_TCON] |= TCON_TF0
        if self.dma_busy_until is not None and self.cycles_max >= self.dma_busy_until:
            self.dma_busy_until = None
            self.sfr[SFR_TCON] |= TCON_IE0

    def interrupt(self, vector, level, flag):
        self.sfr[SFR_TCON] &= ~flag & 0xFF
        self.push(self.pc & 0xFF)
        self.push(self.pc >> 8)
        self.pc = vector
        self.in_service.append(level)
        self.tick(5, 6)                  # the hardware's LCALL to the vector

    def poll_interrupts(self):
        if self.after_reti:
            self.after_reti = False
            return
        ie, tcon, ip = self.sfr[SFR_IE], self.sfr[SFR_TCON], self.sfr[SFR_IP]
        if not ie & IE_EA:
            return
        top = self.in_service[-1] if self.in_service else -1
        candidates = []
        if tcon & TCON_IE0 and ie & IE_EX0:
            candidates.append((1 if ip & IP_PX0 else 0, 0, VECTOR_INT0, TCON_IE0))
        if tcon & TCON_TF0 and ie & IE_ET0:
            candidates.append((1 if ip & IP_PT0 else 0, 1, VECTOR_TIMER0, TCON_TF0))
        candidates = [c for c in candidates if c[0] > top]
        if candidates:
            level, _, vector, flag = sorted(candidates, key=lambda c: (-c[0], c[1]))[0]
            self.interrupt(vector, level, flag)

    # ---------------------------------------------------------------- one instruction
    def step(self):
        hook = self.hooks.get(self.pc)
        if hook:
            hook(self)
        pc = self.pc
        op = self.code[pc]
        b1 = self.code[(pc + 1) & 0xFFFF]
        b2 = self.code[(pc + 2) & 0xFFFF]
        self.instructions += 1
        handler = OPCODES.get(op)
        if handler is None:
            raise Halt(f"opcode {op:02X} at {pc:04X} not modelled")
        handler(self, op, b1, b2)
        self.poll_interrupts()

    def run_until(self, predicate, limit):
        start = self.instructions
        while not predicate(self):
            self.step()
            if self.instructions - start > limit:
                raise Halt(f"no result after {limit} instructions (pc {self.pc:04X})")


# ---------------------------------------------------------------- the instruction set
OPCODES = {}


def opcode(*codes):
    def register(function):
        for code in codes:
            OPCODES[code] = function
        return function
    return register


def operand_value(m, op, b1):
    """the source of the 0x_4..0x_F column: #imm, direct, @R0, @R1, R0..R7 (bytes used)"""
    low = op & 0x0F
    if low == 0x4:
        return b1, 2
    if low == 0x5:
        return m.read_direct(b1), 2
    if low in (0x6, 0x7):
        return m.iram[m.reg(low - 6)], 1
    return m.reg(low - 8), 1


def relative(pc_after, offset):
    return (pc_after + (offset - 256 if offset > 127 else offset)) & 0xFFFF


@opcode(0x00)
def nop(m, op, b1, b2):
    m.pc += 1; m.tick(1, 1)


@opcode(0xA5)
def movx_dptr1(m, op, b1, b2):
    address = m.dptr1_value()
    m.xram_write(address, m.a)
    m.set_dptr1_value(address + 1)
    m.pc += 1; m.tick(1, 1)


for _base in (0x01, 0x21, 0x41, 0x61, 0x81, 0xA1, 0xC1, 0xE1):
    @opcode(_base)
    def ajmp(m, op, b1, b2):
        m.pc = ((m.pc + 2) & 0xF800) | ((op >> 5) << 8) | b1; m.tick(5, 6)
for _base in (0x11, 0x31, 0x51, 0x71, 0x91, 0xB1, 0xD1, 0xF1):
    @opcode(_base)
    def acall(m, op, b1, b2):
        ret = m.pc + 2
        m.push(ret & 0xFF); m.push(ret >> 8)
        m.pc = (ret & 0xF800) | ((op >> 5) << 8) | b1; m.tick(5, 6)


@opcode(0x02)
def ljmp(m, op, b1, b2):
    m.pc = (b1 << 8) | b2; m.tick(5, 6)


@opcode(0x12)
def lcall(m, op, b1, b2):
    ret = m.pc + 3
    m.push(ret & 0xFF); m.push(ret >> 8)
    m.pc = (b1 << 8) | b2; m.tick(5, 6)


@opcode(0x22)
def ret(m, op, b1, b2):
    high = m.pop(); low = m.pop()
    m.pc = (high << 8) | low; m.tick(4, 5)


@opcode(0x32)
def reti(m, op, b1, b2):
    high = m.pop(); low = m.pop()
    m.pc = (high << 8) | low; m.tick(4, 5)
    if m.in_service:
        m.in_service.pop()
    m.after_reti = True


@opcode(0x80)
def sjmp(m, op, b1, b2):
    m.pc = relative(m.pc + 2, b1); m.tick(4, 5)


@opcode(0x73)
def jmp_a_dptr(m, op, b1, b2):
    m.pc = (m.a + m.dptr()) & 0xFFFF; m.tick(3, 5)


def conditional(m, taken, length, target, taken_cycles):
    if taken:
        m.pc = target; m.tick(*taken_cycles)
    else:
        m.pc += length; m.tick(length, length)


@opcode(0x60)
def jz(m, op, b1, b2):
    conditional(m, m.a == 0, 2, relative(m.pc + 2, b1), (4, 5))


@opcode(0x70)
def jnz(m, op, b1, b2):
    conditional(m, m.a != 0, 2, relative(m.pc + 2, b1), (4, 5))


@opcode(0x40)
def jc(m, op, b1, b2):
    conditional(m, m.carry() == 1, 2, relative(m.pc + 2, b1), (4, 5))


@opcode(0x50)
def jnc(m, op, b1, b2):
    conditional(m, m.carry() == 0, 2, relative(m.pc + 2, b1), (4, 5))


@opcode(0x20)
def jb(m, op, b1, b2):
    conditional(m, m.read_bit(b1) == 1, 3, relative(m.pc + 3, b2), (5, 7))


@opcode(0x30)
def jnb(m, op, b1, b2):
    conditional(m, m.read_bit(b1) == 0, 3, relative(m.pc + 3, b2), (5, 7))


@opcode(0x10)
def jbc(m, op, b1, b2):
    taken = m.read_bit(b1) == 1
    if taken:
        m.write_bit(b1, 0)
    conditional(m, taken, 3, relative(m.pc + 3, b2), (5, 7))


@opcode(0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF)
def cjne(m, op, b1, b2):
    if op == 0xB4:
        left, right = m.a, b1
    elif op == 0xB5:
        left, right = m.a, m.read_direct(b1)
    elif op in (0xB6, 0xB7):
        left, right = m.iram[m.reg(op - 0xB6)], b1
    else:
        left, right = m.reg(op - 0xB8), b1
    m.set_carry(left < right)
    conditional(m, left != right, 3, relative(m.pc + 3, b2), (5, 7))


@opcode(0xD5, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF)
def djnz(m, op, b1, b2):
    if op == 0xD5:
        value = (m.read_direct(b1) - 1) & 0xFF
        m.write_direct(b1, value)
        conditional(m, value != 0, 3, relative(m.pc + 3, b2), (4, 6))
    else:
        value = (m.reg(op - 0xD8) - 1) & 0xFF
        m.set_reg(op - 0xD8, value)
        conditional(m, value != 0, 2, relative(m.pc + 2, b1), (4, 6))


# ---- arithmetic and logic on A: ADD 0x24-2F, ADDC 0x34-3F, ORL 0x44-4F, ANL 0x54-5F, XRL 0x64-6F,
#      SUBB 0x94-9F
def alu(kind):
    def handler(m, op, b1, b2):
        value, length = operand_value(m, op, b1)
        if kind == "add":
            m.add(value, False)
        elif kind == "addc":
            m.add(value, True)
        elif kind == "subb":
            m.subb(value)
        elif kind == "orl":
            m.a = m.a | value
        elif kind == "anl":
            m.a = m.a & value
        elif kind == "xrl":
            m.a = m.a ^ value
        m.pc += length; m.tick(length, length)
    return handler


for _row, _kind in ((0x20, "add"), (0x30, "addc"), (0x40, "orl"), (0x50, "anl"), (0x60, "xrl"), (0x90, "subb")):
    for _low in range(0x4, 0x10):
        OPCODES[_row | _low] = alu(_kind)


def logic_direct(kind):
    def handler(m, op, b1, b2):
        current = m.read_direct(b1)
        low = op & 0x0F
        if low == 0x2:
            value, length = m.a, 2
        else:
            value, length = b2, 3
        result = {"orl": current | value, "anl": current & value, "xrl": current ^ value}[kind]
        m.write_direct(b1, result)
        m.pc += length; m.tick(length, length)
    return handler


for _row, _kind in ((0x40, "orl"), (0x50, "anl"), (0x60, "xrl")):
    OPCODES[_row | 0x2] = logic_direct(_kind)
    OPCODES[_row | 0x3] = logic_direct(_kind)


@opcode(0x04)
def inc_a(m, op, b1, b2):
    m.a = m.a + 1; m.pc += 1; m.tick(1, 1)


@opcode(0x05)
def inc_direct(m, op, b1, b2):
    m.write_direct(b1, m.read_direct(b1) + 1); m.pc += 2; m.tick(2, 2)


@opcode(0x06, 0x07)
def inc_indirect(m, op, b1, b2):
    address = m.reg(op - 0x06); m.iram[address] = (m.iram[address] + 1) & 0xFF; m.pc += 1; m.tick(1, 1)


for _n in range(8):
    @opcode(0x08 + _n)
    def inc_register(m, op, b1, b2):
        m.set_reg(op - 0x08, m.reg(op - 0x08) + 1); m.pc += 1; m.tick(1, 1)


@opcode(0x14)
def dec_a(m, op, b1, b2):
    m.a = m.a - 1; m.pc += 1; m.tick(1, 1)


@opcode(0x15)
def dec_direct(m, op, b1, b2):
    m.write_direct(b1, m.read_direct(b1) - 1); m.pc += 2; m.tick(2, 2)


@opcode(0x16, 0x17)
def dec_indirect(m, op, b1, b2):
    address = m.reg(op - 0x16); m.iram[address] = (m.iram[address] - 1) & 0xFF; m.pc += 1; m.tick(1, 1)


for _n in range(8):
    @opcode(0x18 + _n)
    def dec_register(m, op, b1, b2):
        m.set_reg(op - 0x18, m.reg(op - 0x18) - 1); m.pc += 1; m.tick(1, 1)


@opcode(0xA3)
def inc_dptr(m, op, b1, b2):
    m.set_dptr(m.dptr() + 1); m.pc += 1; m.tick(1, 1)


@opcode(0xA4)
def mul_ab(m, op, b1, b2):
    product = m.a * m.sfr[SFR_B]
    m.a = product & 0xFF; m.sfr[SFR_B] = product >> 8
    psw = m.sfr[SFR_PSW] & ~(0x80 | 0x04)
    if product > 0xFF:
        psw |= 0x04
    m.sfr[SFR_PSW] = psw
    m.pc += 1; m.tick(1, 1)


@opcode(0x84)
def div_ab(m, op, b1, b2):
    divisor = m.sfr[SFR_B]
    psw = m.sfr[SFR_PSW] & ~(0x80 | 0x04)
    if divisor == 0:
        psw |= 0x04
    else:
        quotient, remainder = divmod(m.a, divisor)
        m.a = quotient; m.sfr[SFR_B] = remainder
    m.sfr[SFR_PSW] = psw
    m.pc += 1; m.tick(1, 1)


@opcode(0xD4)
def da_a(m, op, b1, b2):
    a = m.a
    if (a & 0x0F) > 9 or (m.sfr[SFR_PSW] & 0x40):
        a += 6
    if (a >> 4) > 9 or m.carry() or a > 0xFF:
        a += 0x60
        m.set_carry(1)
    m.a = a; m.pc += 1; m.tick(1, 1)


@opcode(0xE4)
def clr_a(m, op, b1, b2):
    m.a = 0; m.pc += 1; m.tick(1, 1)


@opcode(0xF4)
def cpl_a(m, op, b1, b2):
    m.a = ~m.a; m.pc += 1; m.tick(1, 1)


@opcode(0x23)
def rl_a(m, op, b1, b2):
    m.a = ((m.a << 1) | (m.a >> 7)); m.pc += 1; m.tick(1, 1)


@opcode(0x33)
def rlc_a(m, op, b1, b2):
    c = m.a >> 7; m.a = (m.a << 1) | m.carry(); m.set_carry(c); m.pc += 1; m.tick(1, 1)


@opcode(0x03)
def rr_a(m, op, b1, b2):
    m.a = ((m.a >> 1) | (m.a << 7)); m.pc += 1; m.tick(1, 1)


@opcode(0x13)
def rrc_a(m, op, b1, b2):
    c = m.a & 1; m.a = (m.a >> 1) | (m.carry() << 7); m.set_carry(c); m.pc += 1; m.tick(1, 1)


@opcode(0xC4)
def swap_a(m, op, b1, b2):
    m.a = ((m.a << 4) | (m.a >> 4)); m.pc += 1; m.tick(1, 1)


@opcode(0xC3)
def clr_c(m, op, b1, b2):
    m.set_carry(0); m.pc += 1; m.tick(1, 1)


@opcode(0xD3)
def setb_c(m, op, b1, b2):
    m.set_carry(1); m.pc += 1; m.tick(1, 1)


@opcode(0xB3)
def cpl_c(m, op, b1, b2):
    m.set_carry(1 - m.carry()); m.pc += 1; m.tick(1, 1)


@opcode(0xC2)
def clr_bit(m, op, b1, b2):
    m.write_bit(b1, 0); m.pc += 2; m.tick(2, 2)


@opcode(0xD2)
def setb_bit(m, op, b1, b2):
    m.write_bit(b1, 1); m.pc += 2; m.tick(2, 2)


@opcode(0xB2)
def cpl_bit(m, op, b1, b2):
    m.write_bit(b1, 1 - m.read_bit(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0x82)
def anl_c_bit(m, op, b1, b2):
    m.set_carry(m.carry() & m.read_bit(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0xB0)
def anl_c_not_bit(m, op, b1, b2):
    m.set_carry(m.carry() & (1 - m.read_bit(b1))); m.pc += 2; m.tick(2, 2)


@opcode(0x72)
def orl_c_bit(m, op, b1, b2):
    m.set_carry(m.carry() | m.read_bit(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0xA0)
def orl_c_not_bit(m, op, b1, b2):
    m.set_carry(m.carry() | (1 - m.read_bit(b1))); m.pc += 2; m.tick(2, 2)


@opcode(0xA2)
def mov_c_bit(m, op, b1, b2):
    m.set_carry(m.read_bit(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0x92)
def mov_bit_c(m, op, b1, b2):
    m.write_bit(b1, m.carry()); m.pc += 2; m.tick(2, 2)


# ---- moves
@opcode(0x74)
def mov_a_imm(m, op, b1, b2):
    m.a = b1; m.pc += 2; m.tick(2, 2)


@opcode(0x75)
def mov_direct_imm(m, op, b1, b2):
    m.write_direct(b1, b2); m.pc += 3; m.tick(3, 3)


@opcode(0x76, 0x77)
def mov_indirect_imm(m, op, b1, b2):
    m.iram[m.reg(op - 0x76)] = b1; m.pc += 2; m.tick(2, 2)


for _n in range(8):
    @opcode(0x78 + _n)
    def mov_register_imm(m, op, b1, b2):
        m.set_reg(op - 0x78, b1); m.pc += 2; m.tick(2, 2)


@opcode(0x85)
def mov_direct_direct(m, op, b1, b2):
    m.write_direct(b2, m.read_direct(b1)); m.pc += 3; m.tick(3, 3)   # source is the FIRST byte


@opcode(0x86, 0x87)
def mov_direct_indirect(m, op, b1, b2):
    m.write_direct(b1, m.iram[m.reg(op - 0x86)]); m.pc += 2; m.tick(2, 2)


for _n in range(8):
    @opcode(0x88 + _n)
    def mov_direct_register(m, op, b1, b2):
        m.write_direct(b1, m.reg(op - 0x88)); m.pc += 2; m.tick(2, 2)


@opcode(0x90)
def mov_dptr_imm(m, op, b1, b2):
    m.set_dptr((b1 << 8) | b2); m.pc += 3; m.tick(3, 3)


@opcode(0xA6, 0xA7)
def mov_indirect_direct(m, op, b1, b2):
    m.iram[m.reg(op - 0xA6)] = m.read_direct(b1); m.pc += 2; m.tick(2, 2)


for _n in range(8):
    @opcode(0xA8 + _n)
    def mov_register_direct(m, op, b1, b2):
        m.set_reg(op - 0xA8, m.read_direct(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0xE5)
def mov_a_direct(m, op, b1, b2):
    m.a = m.read_direct(b1); m.pc += 2; m.tick(2, 2)


@opcode(0xE6, 0xE7)
def mov_a_indirect(m, op, b1, b2):
    m.a = m.iram[m.reg(op - 0xE6)]; m.pc += 1; m.tick(1, 1)


for _n in range(8):
    @opcode(0xE8 + _n)
    def mov_a_register(m, op, b1, b2):
        m.a = m.reg(op - 0xE8); m.pc += 1; m.tick(1, 1)


@opcode(0xF5)
def mov_direct_a(m, op, b1, b2):
    m.write_direct(b1, m.a); m.pc += 2; m.tick(2, 2)


@opcode(0xF6, 0xF7)
def mov_indirect_a(m, op, b1, b2):
    m.iram[m.reg(op - 0xF6)] = m.a; m.pc += 1; m.tick(1, 1)


for _n in range(8):
    @opcode(0xF8 + _n)
    def mov_register_a(m, op, b1, b2):
        m.set_reg(op - 0xF8, m.a); m.pc += 1; m.tick(1, 1)


@opcode(0x93)
def movc_dptr(m, op, b1, b2):
    m.a = m.code[(m.a + m.dptr()) & 0xFFFF]; m.pc += 1; m.tick(5, 7)


@opcode(0x83)
def movc_pc(m, op, b1, b2):
    m.pc += 1; m.a = m.code[(m.a + m.pc) & 0xFFFF]; m.tick(5, 7)


@opcode(0xE0)
def movx_a_dptr(m, op, b1, b2):
    m.a = m.xram_read(m.dptr()); m.pc += 1; m.tick(1, 1)


@opcode(0xE2, 0xE3)
def movx_a_indirect(m, op, b1, b2):
    m.a = m.xram_read(m.ri_address(op - 0xE2)); m.pc += 1; m.tick(1, 1)


@opcode(0xF0)
def movx_dptr_a(m, op, b1, b2):
    m.xram_write(m.dptr(), m.a); m.pc += 1; m.tick(1, 1)


@opcode(0xF2, 0xF3)
def movx_indirect_a(m, op, b1, b2):
    m.xram_write(m.ri_address(op - 0xF2), m.a); m.pc += 1; m.tick(1, 1)


@opcode(0xC0)
def push_direct(m, op, b1, b2):
    m.push(m.read_direct(b1)); m.pc += 2; m.tick(2, 2)


@opcode(0xD0)
def pop_direct(m, op, b1, b2):
    value = m.pop(); m.write_direct(b1, value); m.pc += 2; m.tick(2, 2)


@opcode(0xC5)
def xch_direct(m, op, b1, b2):
    value = m.read_direct(b1); m.write_direct(b1, m.a); m.a = value; m.pc += 2; m.tick(2, 2)


@opcode(0xC6, 0xC7)
def xch_indirect(m, op, b1, b2):
    address = m.reg(op - 0xC6); value = m.iram[address]; m.iram[address] = m.a; m.a = value
    m.pc += 1; m.tick(1, 1)


for _n in range(8):
    @opcode(0xC8 + _n)
    def xch_register(m, op, b1, b2):
        value = m.reg(op - 0xC8); m.set_reg(op - 0xC8, m.a); m.a = value; m.pc += 1; m.tick(1, 1)


@opcode(0xD6, 0xD7)
def xchd(m, op, b1, b2):
    address = m.reg(op - 0xD6); value = m.iram[address]
    m.iram[address] = (value & 0xF0) | (m.a & 0x0F); m.a = (m.a & 0xF0) | (value & 0x0F)
    m.pc += 1; m.tick(1, 1)
