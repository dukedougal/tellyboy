#!/usr/bin/env python3
"""stick_file_cost.py -- the CPU cycles core/ch559_stick_file.c spends, run as compiled in a program's
main.bin on tools/ch559_emulate.py, with the stick replaced by a model.

WHAT IT MEASURES. usb_stick_read_start, _read_packet and _read_finish are stubbed: each is answered at
its entry (the packet copied to the destination the code gave, OK returned) and costs no cycles, so the
figures are the file layer's own C, not the bus. Then, on a model FAT32 stick holding one contiguous
film: mount, find, open (the walk of the whole chain into the run table) and a stretch of packets.
Reported: cycles for the open and per FAT sector it read; cycles a packet (mean and most) during play.
The bus time is extra: each FAT sector is a READ(10) of one sector (CBW, 8 packets, CSW), the stick's
first-data delay included, which only the board can time (the report's open fields).

    python3 tools/stick_file_cost.py build/videofromusbstick [CLUSTER_SHIFT] [CLUSTERS] [PACKETS] [RUN_CLUSTERS]

RUN_CLUSTERS, if given and not 0, lays the film out in pieces of that many clusters with a free cluster
between each two, so the run table's refill walks the chain while the film plays (one FAT sector a step,
core/ch559_stick_file.h): the packets that took a step are then reported apart, with their cycles.
"""
import glob
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ch559_emulate as E   # found through the path set just above

SECTOR_BYTES, PACKET_BYTES = 512, 64              # core/ch559_usb_stick.h
PACKETS_PER_SECTOR = SECTOR_BYTES // PACKET_BYTES
FAT_ENTRIES_PER_SECTOR = SECTOR_BYTES // 4
PARTITION, RESERVED, COPIES, ROOT = 2048, 32, 2, 2  # as core/tests/stick_file_test.c lays a stick out
FILE_FIRST_CLUSTER = 3
SLOT, STAGING = 0x1500, 0x1540                    # apps/videofromusbserver/sources.mk VIDEOFROMUSB_SLOT_XRAM
DESTINATION = 0x0800                              # where the measured packets land: any XRAM the code does not use
RETURN_MARK = 0xFFF0                              # a code address nothing runs: "the call has returned"
EOC = 0x0FFFFFFF

build = sys.argv[1]
cluster_shift = int(sys.argv[2]) if len(sys.argv) > 2 else 6
clusters = int(sys.argv[3]) if len(sys.argv) > 3 else 3200
packets_to_time = int(sys.argv[4]) if len(sys.argv) > 4 else 4096
run_clusters = int(sys.argv[5]) if len(sys.argv) > 5 else 0
PIECE_GAP_CLUSTERS = 1                            # the free cluster between two pieces: no two pieces touch

sym = dict(E.parse_map(build + '/main.map'))      # the globals; then the statics, from the listings
for rst in glob.glob(build + '/*.rst'):
    with open(rst, errors='replace') as listing:
        lines = listing.readlines()
    for line in lines:
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m:
            sym.setdefault(m.group(2), int(m.group(1), 16))
with open(build + '/main.map') as link_map:
    stack_start = int(re.search(r'([0-9A-F]{8})\s+__start__stack', link_map.read()).group(1), 16) - 1

# the film's clusters in order: one piece, or pieces of run_clusters with a free cluster between
chain = [FILE_FIRST_CLUSTER + k + (k // run_clusters * PIECE_GAP_CLUSTERS if run_clusters else 0) for k in range(clusters)]
sectors_per_fat = (chain[-1] + FAT_ENTRIES_PER_SECTOR) // FAT_ENTRIES_PER_SECTOR + 1
fat_start = PARTITION + RESERVED
data_start = fat_start + COPIES * sectors_per_fat
fat = [0] * (sectors_per_fat * FAT_ENTRIES_PER_SECTOR)
fat[0], fat[1], fat[ROOT] = 0x0FFFFFF8, EOC, EOC
for k, cluster in enumerate(chain):
    fat[cluster] = chain[k + 1] if k + 1 < clusters else EOC
size = clusters << (cluster_shift + 9)


def sector(lba):
    out = bytearray(SECTOR_BYTES)
    if lba == 0:
        struct.pack_into('<I', out, 446 + 8, PARTITION)
    elif lba == PARTITION:
        out[13] = 1 << cluster_shift; struct.pack_into('<H', out, 14, RESERVED); out[16] = COPIES
        struct.pack_into('<I', out, 36, sectors_per_fat); struct.pack_into('<I', out, 44, ROOT)
    elif fat_start <= lba < data_start:
        s = (lba - fat_start) % sectors_per_fat
        struct.pack_into(f'<{FAT_ENTRIES_PER_SECTOR}I', out, 0, *fat[s * FAT_ENTRIES_PER_SECTOR:(s + 1) * FAT_ENTRIES_PER_SECTOR])
    elif lba == data_start:              # the root directory's first sector: the film's entry
        out[0:11] = b'STREAM1 BIN'; out[11] = 0x20
        struct.pack_into('<H', out, 20, FILE_FIRST_CLUSTER >> 16); struct.pack_into('<H', out, 26, FILE_FIRST_CLUSTER & 0xFFFF)
        struct.pack_into('<I', out, 28, size)
    return out


with open(build + '/main.bin', 'rb') as image:
    mach = E.CH559(image.read(), sym)
stick = {'lba': 0, 'left': 0, 'index': 0, 'buffer': b'', 'fat_reads': 0, 'reads': 0}


def stub_return(m, value):
    m.sfr[E.SFR_DPL] = value
    high = m.pop(); low = m.pop()
    m.pc = (high << 8) | low


def read_start(m):
    parm2 = sym['_usb_stick_read_start_PARM_2']; parm3 = sym['_usb_stick_read_start_PARM_3']
    first = int.from_bytes(m.iram[parm2:parm2 + 4], 'little'); count = m.iram[parm3] | m.iram[parm3 + 1] << 8
    stick.update(lba=first, left=count * PACKETS_PER_SECTOR, index=0, buffer=sector(first))
    stick['reads'] += 1
    if fat_start <= first < data_start:
        stick['fat_reads'] += count
    stub_return(m, 0)


def read_packet(m):
    destination = m.dptr()
    if stick['left'] == 0:
        raise E.Halt('a packet asked for beyond the READ')
    if stick['index'] == PACKETS_PER_SECTOR:
        stick['lba'] += 1; stick['index'] = 0; stick['buffer'] = sector(stick['lba'])
    start = stick['index'] * PACKET_BYTES
    mach.xram[destination:destination + PACKET_BYTES] = stick['buffer'][start:start + PACKET_BYTES]
    stick['index'] += 1; stick['left'] -= 1
    stub_return(m, 0)


def read_finish(m):
    if stick['left']:
        raise E.Halt('READ finished early')
    stub_return(m, 0)


mach.hooks[sym['_usb_stick_read_start']] = read_start
mach.hooks[sym['_usb_stick_read_packet']] = read_packet
mach.hooks[sym['_usb_stick_read_finish']] = read_finish


INSTRUCTION_LIMIT = int(os.environ.get('INSTRUCTION_LIMIT', '500000000'))   # a call that has not returned by then is stuck


def call(name, dptr=0, limit=INSTRUCTION_LIMIT):
    mach.set_dptr(dptr)
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = stack_start
    mach.push(RETURN_MARK & 0xFF); mach.push(RETURN_MARK >> 8)
    before = mach.cycles_max
    mach.run_until(lambda m: m.pc == RETURN_MARK, limit)
    return mach.cycles_max - before, mach.sfr[E.SFR_DPL]


mach.iram[sym['_stick_file_buffers_PARM_2']] = STAGING & 0xFF
mach.iram[sym['_stick_file_buffers_PARM_2'] + 1] = STAGING >> 8
call('_stick_file_buffers', SLOT)
if '_stick_file_run_table' in sym:
    table = sym['_run_table']
    with open(build + '/main.asm') as listing:     # what the program lends: its own call's constant
        entries = int(re.search(r'mov\s+_stick_file_run_table_PARM_2,#0x([0-9a-fA-F]+)', listing.read()).group(1), 16)
    mach.iram[sym['_stick_file_run_table_PARM_2']] = entries
    call('_stick_file_run_table', table)
_, result = call('_stick_file_mount'); assert result == 0, result
_, result = call('_stick_file_find', sym['_stream_names']); assert result == 0, result
stick['fat_reads'] = 0
open_cycles, result = call('_stick_file_open'); assert result == 0, result
open_fat = stick['fat_reads']
stick['fat_reads'] = 0
costs, step_costs = [], []
for _ in range(packets_to_time):
    fat_before = stick['fat_reads']
    cycles, result = call('_stick_file_packet', DESTINATION); assert result == 0, result
    (step_costs if stick['fat_reads'] != fat_before else costs).append(cycles)
    assert stick['fat_reads'] - fat_before <= 1, "more than one FAT sector before one packet"
layout = f"in pieces of {run_clusters} clusters" if run_clusters else "contiguous"
print(f"{build}: a film of {clusters} clusters of {1 << cluster_shift} sectors ({size / 1e6:.1f} MB), {layout}")
print(f"  open: {open_cycles} cycles, {open_fat} FAT sectors read"
      + (f", {open_cycles / open_fat:.0f} cycles a FAT sector" if open_fat else "")
      + f" ({open_cycles / 48e6 * 1e3:.1f} ms of CPU at 48 MHz, bus time extra)")
print(f"  {len(costs)} packets without a refill step: mean {sum(costs) / len(costs):.1f} cycles, most {max(costs)}")
if step_costs:
    print(f"  {len(step_costs)} packets with a refill step (one FAT sector each): mean "
          f"{sum(step_costs) / len(step_costs):.0f} cycles, most {max(step_costs)} "
          f"({max(step_costs) / 48e3:.2f} ms of CPU at 48 MHz, bus time extra)")
print(f"  FAT sectors read while playing {stick['fat_reads']}")

# In the player (apps/videofromusbserver/stream_player.c in apps/videofromusbstick): one whole picture packet, the main
# program's per-packet path from picture_packet() down to the stubbed read, with the ring never full and
# the packet's lines still to come (the normal case while playing).
if '_picture_packet' in sym:
    written, shown = sym['_lines_written'], sym['_lines_shown']
    costs = []
    for _ in range(packets_to_time):
        mach.iram[shown] = mach.iram[written]; mach.iram[shown + 1] = mach.iram[written + 1]
        cycles, result = call('_picture_packet'); assert result == 0, result
        costs.append(cycles)
    print(f"  player picture_packet: mean {sum(costs) / len(costs):.1f} cycles, most {max(costs)} ({packets_to_time} packets)")
