/*
 * ch559_stick_file.h -- read one file from a FAT32 USB stick as a stream of 64-byte packets, whatever
 * else is on the stick and whether or not the file is in one piece. Built on core/ch559_usb_stick.c.
 *
 * As little FAT32 as this needs (Microsoft's FAT specification, "FAT32 BPB"): the MBR's first
 * partition; its boot sector's layout; the root directory searched for an 8.3 name; the file read
 * along its cluster chain, consecutive clusters as one run, a run as READ(10)s of at most
 * STICK_FILE_READ_LIMIT_SECTORS (the stick in hand stalls part way through one long READ: measured
 * 2026-12-02, in the tile video player this was written for). Each packet lands by DMA wherever the caller says.
 *
 * The caller lends two 64-byte XRAM buffers at even addresses: a command slot (CBWs, and the sector
 * fields this reads) and a staging packet (status replies, FAT and directory sectors).
 * Main program only. (Extracted on 2026-12-02 from a tile video player since removed; apps/videofromusbstick is its user.)
 */
#ifndef CH559_STICK_FILE_H
#define CH559_STICK_FILE_H
#include <stdint.h>
#include "ch559_usb_stick.h"

#define STICK_FILE_NAME_BYTES          11u    /* 8.3, space-padded: "STREAM  BIN" */
#define STICK_FILE_READ_LIMIT_SECTORS  32u

void    stick_file_buffers(__xdata uint8_t *command_slot, __xdata uint8_t *staging);
/* the stick must be open (usb_stick_open); reads the partition and its FAT layout */
uint8_t stick_file_mount(void) __reentrant;
/* the root directory's entry for name: USB_STICK_NO_DEVICE if it is not there */
uint8_t stick_file_find(__code const char *name) __reentrant;
uint8_t stick_file_open(void);                                  /* the file found, from its start */
uint8_t stick_file_packet(__xdata uint8_t *destination);        /* its next 64 bytes */
uint8_t stick_file_close(void);                                 /* the rest of the READ in progress */

extern __xdata uint32_t stick_file_first_sector, stick_file_bytes;
extern __xdata uint16_t stick_file_runs, stick_file_read_errors;   /* runs opened; packets that failed */

#endif
