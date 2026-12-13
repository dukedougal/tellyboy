/*
 * ch559_stick_file.h -- read one file from a FAT32 USB stick as a stream of 64-byte packets, whatever
 * else is on the stick and whether or not the file is in one piece. Built on core/ch559_usb_stick.c.
 *
 * As little FAT32 as this needs (Microsoft's FAT specification, "FAT32 BPB"): the MBR's first
 * partition; its boot sector's layout; the root directory searched for an 8.3 name; the file read
 * along its cluster chain, consecutive clusters as one run, a run as READ(10)s of at most
 * STICK_FILE_READ_LIMIT_SECTORS (the stick in hand stalls part way through one long READ: measured
 * 2026-12-02). Each packet lands by DMA wherever the caller says.
 *
 * THE CHAIN IS WALKED INTO A TABLE OF RUNS the caller lends, (first sector, sector count) for each stretch
 * of consecutive clusters, so reading the file reads data and the walk's FAT sectors only. The table is a
 * window of the runs to come, refilled as it empties: the open walks ahead until it is full (or the chain
 * ends), and then before each data READ(10) that finds room in it the walk takes ONE more FAT sector, never
 * more. So a film in any number of pieces plays, and between two data READs there is at most one FAT
 * sector. Until 2026-12-06 each run's end was found while playing, by reading FAT sectors for as long as
 * the chain stayed contiguous: 8 to 64 FAT sectors at every 32 MB of film, an estimated 24-190 ms in which
 * the player's 7 ms picture ring and 33 ms sound ring ran dry; and from then until the refill (the same
 * day) the whole chain was walked at open into a table of 16 and a film in more pieces was refused.
 * A chain that leaves the FAT, or runs longer than its file (a loop), is STICK_FILE_BAD_CHAIN.
 * The caller lends two 64-byte XRAM buffers at even addresses: a command slot (CBWs, and the sector
 * fields this reads) and a staging packet (status replies, FAT and directory sectors); and the run
 * table (stick_file_run_table), which must be lent before a mount.
 * Main program only. core/tb_file.c is its user.
 */
#ifndef CH559_STICK_FILE_H
#define CH559_STICK_FILE_H
#include <stdint.h>
#include "ch559_usb_stick.h"

#define STICK_FILE_NAME_BYTES          11u    /* 8.3, space-padded: "STREAM  BIN" */
#define STICK_FILE_READ_LIMIT_SECTORS  32u
/* A result beside core/ch559_usb_stick.h's: the file's cluster chain is damaged (a cluster outside the
 * FAT, or more clusters than the file's size needs). Until 2026-12-06 this number was
 * STICK_FILE_TOO_FRAGMENTED, a film in more pieces than the run table held. */
#define STICK_FILE_BAD_CHAIN           (USB_STICK_NAK_LIMIT + 1u)
#define STICK_FILE_RUNS_SATURATED      0xFFFFu   /* stick_file_runs_needed's ceiling: "at least this many" */

/* One stretch of consecutive clusters. A FAT32 file is under 4 GiB, so a count of sectors fits 32 bits. */
typedef struct {
    uint32_t first_sector;
    uint32_t sectors;
} stick_file_run_t;
#define STICK_FILE_RUN_BYTES  8u                 /* the size the callers' XRAM maps are laid out with */

void    stick_file_buffers(__xdata uint8_t *command_slot, __xdata uint8_t *staging_packet);
/* the run table: entries of XRAM, any address (the CPU alone reads it); 1..255 entries, a window of the
 * runs to come (any number of entries plays any file; fewer refill more often) */
void    stick_file_run_table(__xdata stick_file_run_t *table, uint8_t entries);
/* the stick must be open (usb_stick_open); reads the partition and its FAT layout */
uint8_t stick_file_mount(void) __reentrant;
/* the root directory's entry for name: USB_STICK_NO_DEVICE if it is not there */
uint8_t stick_file_find(__xdata const char *name) __reentrant;   /* STICK_FILE_NAME_BYTES, in external RAM */
/* the root directory's index-th file (from 0; directories, deleted entries and the volume label not counted): its
 * STICK_FILE_NAME_BYTES of name into `name`. USB_STICK_NO_DEVICE past the last file. */
uint8_t stick_file_entry(uint16_t index, __xdata char *name) __reentrant;
/* the file found, from its start: walks its chain until the run table is full (USB_STICK_ codes, or
 * STICK_FILE_BAD_CHAIN) */
uint8_t stick_file_open(void);
uint8_t stick_file_packet(__xdata uint8_t *destination);        /* its next 64 bytes */
uint8_t stick_file_close(void);                                 /* the rest of the READ in progress */

extern __xdata uint32_t stick_file_first_sector, stick_file_bytes;
extern __xdata uint16_t stick_file_runs, stick_file_read_errors;   /* runs opened; packets that failed */
/* the pieces of the chain walked so far (the last file's, once it has been read to its end), up to
 * STICK_FILE_RUNS_SATURATED; and the FAT sectors that walk has read, at open and while playing */
extern __xdata uint16_t stick_file_runs_needed;
extern __xdata uint32_t stick_file_fat_sectors_read;

#endif
