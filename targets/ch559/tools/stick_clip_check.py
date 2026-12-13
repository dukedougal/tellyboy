#!/usr/bin/env python3
# stick_clip_check.py -- is a file on a FAT32 stick stored in one piece, and where? apps/videofromusbstick
# follows its film's clusters in the FAT, so pieces play too (its run table is refilled one FAT sector at a
# time while the film plays, core/ch559_stick_file.h); one piece reads as a single run and costs the fewest
# FAT reads. A film in more than one piece is reported with a WARNING line, and the exit status is 2
# (1 for a damaged chain); tools/stream_movie.sh runs this with CHECK_STICK set.
#
#   sudo python3 tools/stick_clip_check.py DISK [NAME]      e.g. disk166, STREAM1.BIN (the default)
#
# Reads the raw disk, read-only (root needed: /dev/rdiskN is root:operator). The disk's MBR gives the
# partition, its boot sector the FAT layout; the root directory's first cluster is searched for the
# 8.3 name, and the file's cluster chain followed in the FAT. macOS's FAT32 driver does not answer
# F_LOG2PHYS, so this is the way to see where a file lies without the board.
import os, struct, sys

SECTOR = 512
MBR_PARTITION_START = 446 + 8
END_OF_CHAIN = 0x0FFFFFF8
CLUSTER_MASK = 0x0FFFFFFF
DIRECTORY_ENTRY = 32
FIRST_DATA_CLUSTER = 2

disk = sys.argv[1] if len(sys.argv) > 1 else sys.exit("usage: sudo python3 tools/stick_clip_check.py DISK [NAME]")
name = (sys.argv[2] if len(sys.argv) > 2 else "STREAM1.BIN").upper()
base, _, extension = name.partition(".")
short_name = (base.ljust(8) + extension.ljust(3)).encode("ascii")
# read-only: opened for reading and never written
# (a disk image file, for a test without a stick, is read the same way)
device = open(disk if os.path.isfile(disk) else f"/dev/r{disk.removeprefix('/dev/').removeprefix('r')}", "rb", buffering=0)

def sectors(first, count):
    device.seek(first * SECTOR)
    return device.read(count * SECTOR)

partition = struct.unpack_from("<I", sectors(0, 1), MBR_PARTITION_START)[0]
boot = sectors(partition, 1)
per_cluster = boot[13]
reserved = struct.unpack_from("<H", boot, 14)[0]
copies = boot[16]
per_fat = struct.unpack_from("<I", boot, 36)[0]
root_cluster = struct.unpack_from("<I", boot, 44)[0]
fat_start = partition + reserved
data_start = fat_start + copies * per_fat

def cluster_sector(cluster):
    return data_start + (cluster - FIRST_DATA_CLUSTER) * per_cluster

def fat_entry(cluster):
    byte = cluster * 4
    sector = sectors(fat_start + byte // SECTOR, 1)
    return struct.unpack_from("<I", sector, byte % SECTOR)[0] & CLUSTER_MASK

directory = sectors(cluster_sector(root_cluster), per_cluster)
for at in range(0, len(directory), DIRECTORY_ENTRY):
    entry = directory[at:at + DIRECTORY_ENTRY]
    if entry[:11] == short_name:
        first = struct.unpack_from("<H", entry, 20)[0] << 16 | struct.unpack_from("<H", entry, 26)[0]
        size = struct.unpack_from("<I", entry, 28)[0]
        break
else:
    sys.exit(f"{name} not in the root directory's first cluster")

clusters_needed = -(-size // (per_cluster * SECTOR))
cluster, pieces, count = first, 1, 1
while True:
    following = fat_entry(cluster)
    if following >= END_OF_CHAIN:
        break
    if count >= clusters_needed or following < FIRST_DATA_CLUSTER:
        print(f"{name}: the cluster chain is damaged (longer than the file, or a free cluster in it): "
              f"the board stops at it with ERROR 10")
        sys.exit(1)
    if following != cluster + 1:
        pieces += 1
    cluster = following
    count += 1
print(f"{name}: {size} bytes from sector {cluster_sector(first)} (cluster {first}), {count} of {clusters_needed} clusters")
if pieces == 1:
    print("in one piece: the board reads it as one run")
else:
    print(f"WARNING: {name} is fragmented, in {pieces} pieces. The board plays it, refilling its table of "
          f"runs one FAT sector between two data reads; copied to a freshly formatted stick it would be one piece")
    sys.exit(2)
