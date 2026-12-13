/* tb_file.c -- tellyboy/file.h on the CH559: a file on a FAT32 USB memory stick in the USB2 (HP/HM) socket, read
 * forward a 64-byte packet at a time, each landing by DMA in the caller's buffer.
 *
 * WHERE IT CAME FROM. Nothing here reads the stick itself: core/ch559_usb_stick.c (the host, READ(10)) and
 * core/ch559_stick_file.c (the partition, the root directory, the cluster chain into a refilled table of runs) do,
 * unchanged; this is their sequence (usb_stick_init,
 * usb_stick_open, stick_file_mount, stick_file_find, stick_file_open, stick_file_packet, stick_file_close) behind the
 * four calls of file.h, with the buffers the program lent now tellyboy's. The one other file reader in the tree, the
 * STM32H7's (FatFs, 8.3 names because it is built without long names), shaped the names: "NAME.EXT", case ignored.
 *
 * ITS BUFFERS are hand-placed, because the USB engine lands packets in them by DMA: a command slot and a staging
 * packet at TB_FILE_XRAM (64 bytes each, even), and the run table at TB_FILE_RUN_TABLE_XRAM (a program may share it
 * with a buffer it uses only when no file is being read, as videofromusbstick shares the telemetry's). The program's
 * sources.mk places them, as it places every DMA buffer (docs/API.md C13's open question for this board).
 *
 * Main program only; no interrupt of its own. The USB host is this module's from the first tb_file_state() until
 * tb_file_end().
 * THE USB CONTROLLER IS ONE, shared with tellyboy/console.h's device (docs/API.md D4): whichever of the two starts
 * second is refused with TB_ERR_BUSY, the board's capacity. The controller's own mode bits are the record of who holds
 * it (core/tb_console.c says the same from its side). */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"     /* CH559_XRAM_BYTES, CH559_USB_DMA_ALIGNMENT */
#include "ch559_usb_stick.h"
#include "ch559_stick_file.h"
#include <tellyboy/file.h>

#ifndef TB_FILE_XRAM
#error "define TB_FILE_XRAM: the stick's command slot and staging packet land by USB DMA, at an even address the program's XRAM map gives"
#endif
#ifndef TB_FILE_RUN_TABLE_XRAM
#error "define TB_FILE_RUN_TABLE_XRAM: where the stick file's table of runs goes in the program's XRAM map"
#endif
/* the USB device holds the controller: tellyboy/console.h started first (core/CH559.h USB_CTRL: bUC_HOST_MODE clear and
 * bUC_DEV_PU_EN, the device's pull-up, set, as core/ch559_telemetry.c's init leaves it; in host mode the same bit is
 * bUC_SYS_CTRL1, which the stick's host leaves clear) */
#define USB_HELD_BY_DEVICE()    ((USB_CTRL & (bUC_HOST_MODE | bUC_DEV_PU_EN)) == bUC_DEV_PU_EN)
_Static_assert(TB_FILE_XRAM % CH559_USB_DMA_ALIGNMENT == 0u, "the stick's buffers are at an even address");
_Static_assert(TB_FILE_READ_UNIT == USB_STICK_PACKET_BYTES, "file.h's read unit is the stick's packet");
/* THE RUN TABLE: a window of the runs to come, refilled as the file is read, so any number of entries reads any file
 * and fewer refill more often (core/ch559_stick_file.h). Its size is the program's, given with its place
 * (TB_FILE_RUN_TABLE_BYTES, sources.mk), so the program's map and this table are one number. */
#ifndef TB_FILE_RUN_TABLE_BYTES
#error "define TB_FILE_RUN_TABLE_BYTES: the bytes of the program's XRAM map the stick file's table of runs may take"
#endif
#define RUN_TABLE_ENTRIES       (TB_FILE_RUN_TABLE_BYTES / STICK_FILE_RUN_BYTES)
_Static_assert(RUN_TABLE_ENTRIES >= 1u && RUN_TABLE_ENTRIES <= 0xFFu && TB_FILE_RUN_TABLE_BYTES % STICK_FILE_RUN_BYTES == 0u,
               "the run table is a whole number of runs, 1 to 255 (the walk counts them in a byte)");
_Static_assert(TB_FILE_RUN_TABLE_XRAM + TB_FILE_RUN_TABLE_BYTES <= CH559_XRAM_BYTES, "the run table runs off the end of XRAM");
_Static_assert(sizeof(stick_file_run_t) == STICK_FILE_RUN_BYTES, "the run table's entries are the size its bytes assume");

__xdata __at (TB_FILE_XRAM)                            static uint8_t file_command_slot[USB_STICK_PACKET_BYTES];
__xdata __at (TB_FILE_XRAM + USB_STICK_PACKET_BYTES)   static uint8_t file_staging[USB_STICK_PACKET_BYTES];
__xdata __at (TB_FILE_RUN_TABLE_XRAM)                  static stick_file_run_t file_run_table[RUN_TABLE_ENTRIES];

/* 8.3: eight characters of name and three of extension, space-padded, as the directory stores them */
#define NAME_CHARACTERS         8u
#define EXTENSION_CHARACTERS    3u
_Static_assert(NAME_CHARACTERS + EXTENSION_CHARACTERS == STICK_FILE_NAME_BYTES, "an 8.3 name is the directory's 11 bytes");
#define NAME_PAD                ' '
#define NAME_DOT                '.'
#define LOWER_TO_UPPER          ('a' - 'A')

/* file_at_end: the open file has been read to its end, and the READ that brought it finished */
static __xdata uint8_t file_started, file_mounted, file_fault, file_open, file_at_end;
static __xdata uint32_t file_position;
static __xdata char file_name[STICK_FILE_NAME_BYTES];
static __xdata uint8_t name_at, name_from;
static const char * __xdata open_name;           /* the name tb_file_open was given, for the conversion below */

/* THE CONTROLLER TAKEN for the host (file.h, docs/API.md D4): refused while the console's device holds it */
int tb_file_begin(void)
{
    if(file_started) return TB_OK;
    if(USB_HELD_BY_DEVICE()) return TB_ERR_BUSY;
    usb_stick_init();
    stick_file_buffers(file_command_slot, file_staging);
    stick_file_run_table(file_run_table, (uint8_t)RUN_TABLE_ENTRIES);
    file_started = 1u;
    return TB_OK;
}

int tb_file_state(void)
{
    if(!file_started) return TB_ERR_REFUSED;
    if(!usb_stick_attached()){ file_mounted = 0u; file_fault = 0u; file_open = 0u; return TB_FILE_ABSENT; }
    if(!file_mounted){
        /* a stick just put in, or one that failed: mount it now (each ask tries again). A device with no Bulk-Only
         * mass-storage interface in its configuration is not a stick this reads: a fault, as an unreadable one is. */
        file_fault = usb_stick_open(file_command_slot) != USB_STICK_OK || !usb_stick_is_mass_storage()
                  || stick_file_mount() != USB_STICK_OK;
        file_mounted = !file_fault;
    }
    return file_fault ? TB_FILE_FAULT : TB_FILE_READY;
}

/* open_name, "name.ext", to the directory's "NAME    EXT"; 0 for a name that is not 8.3. No parameter: a pointer
 * parameter here would hold three bytes of internal RAM for good. */
#define name open_name
static uint8_t name_to_directory_form(void)
{
    for(name_at = 0u; name_at < STICK_FILE_NAME_BYTES; name_at++) file_name[name_at] = NAME_PAD;
    name_at = 0u;
    for(name_from = 0u; name[name_from] != '\0' && name[name_from] != NAME_DOT; name_from++){
        if(name_at >= NAME_CHARACTERS) return 0u;
        file_name[name_at++] = name[name_from];
    }
    if(name_at == 0u) return 0u;
    if(name[name_from] == NAME_DOT){
        name_from++;
        for(name_at = NAME_CHARACTERS; name[name_from] != '\0'; name_from++){
            if(name_at >= STICK_FILE_NAME_BYTES || name[name_from] == NAME_DOT) return 0u;
            file_name[name_at++] = name[name_from];
        }
    }
    for(name_at = 0u; name_at < STICK_FILE_NAME_BYTES; name_at++)
        if(file_name[name_at] >= 'a' && file_name[name_at] <= 'z') file_name[name_at] -= LOWER_TO_UPPER;
    return 1u;
}
#undef name

/* the medium has failed: nothing is open, and the next tb_file_state mounts it again */
static void file_failed(void)
{
    file_open = 0u; file_mounted = 0u; file_fault = 1u;
}

int tb_file_open(const char *name) TB_STACK_CALL
{
    open_name = name;
    if(!name_to_directory_form()) return TB_ERR_REFUSED;
    if(!file_mounted) return TB_ERR_ABSENT;
    if(file_open && !file_at_end){
        file_open = 0u;
        if(stick_file_close() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
    }
    file_open = 0u;
    switch(stick_file_find(file_name)){
    case USB_STICK_OK: break;
    case USB_STICK_NO_DEVICE: return TB_ERR_ABSENT;          /* not in the root directory */
    default: file_failed(); return TB_ERR_ABSENT;
    }
    if(stick_file_open() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
    file_position = 0u;
    file_at_end = 0u;
    file_open = 1u;
    return TB_OK;
}

unsigned long tb_file_size(void) { return file_open ? stick_file_bytes : 0u; }

/* THE NEXT PACKET of the open file into `destination` (an even address: USB DMA lands there), the position moved on;
 * the bytes of it that are the file's, 0 at its end, or TB_ERR_ABSENT if the medium failed. Read's and seek's. */
static __xdata uint32_t packet_remaining;
static int file_next_packet(__xdata uint8_t *destination) TB_STACK_CALL
{
    packet_remaining = stick_file_bytes - file_position;
    if(packet_remaining == 0u) return 0;
    if(stick_file_packet(destination) != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
    if(packet_remaining > TB_FILE_READ_UNIT) packet_remaining = TB_FILE_READ_UNIT;
    file_position += packet_remaining;
    if(file_position == stick_file_bytes){
        /* the end: the rest of the READ in progress, so the stick is ready for the next file */
        file_at_end = 1u;
        if(stick_file_close() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
    }
    return (int)packet_remaining;
}

int tb_file_read(void TB_FAR *buffer, unsigned bytes) TB_STACK_CALL
{
    if(!file_open || bytes < TB_FILE_READ_UNIT || ((uint16_t)buffer & (CH559_USB_DMA_ALIGNMENT - 1u))) return TB_ERR_REFUSED;
    return file_next_packet((__xdata uint8_t *)buffer);
}

/* SEEK ON A STREAM OF PACKETS (file.h): back means the file again from its start; then packets read into the staging
 * buffer and dropped until the position, which is whole packets (the file.h rule). The file's directory name is still
 * file_name, from its open. */
static __xdata uint32_t seek_to;
int tb_file_seek(unsigned long position) TB_STACK_CALL
{
    seek_to = position;
    if(!file_open || (seek_to % TB_FILE_READ_UNIT) || seek_to > stick_file_bytes) return TB_ERR_REFUSED;
    if(seek_to < file_position){
        if(!file_at_end && stick_file_close() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
        if(stick_file_find(file_name) != USB_STICK_OK || stick_file_open() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
        file_position = 0u;
        file_at_end = 0u;
    }
    while(file_position < seek_to) if(file_next_packet(file_staging) < 0) return TB_ERR_ABSENT;
    return TB_OK;
}

/* THE ROOT'S FILES BY NUMBER (file.h), from the stick's directory walk; its "NAME    EXT" made "NAME.EXT". Listing
 * closes the open file: the walk reads through the same staging packet and command slot. */
/* the entry's name lands in file_name: listing closes the open file first, so the open's name is not needed again
 * until the next tb_file_open writes it (and tb_file_seek refuses with no file open); 11 bytes of external RAM the
 * stick player's report build does not have */
#define list_name file_name
static __xdata uint8_t list_at, list_out;
static char TB_FAR * __xdata list_destination;
int tb_file_list(unsigned index, char TB_FAR *name) TB_STACK_CALL
{
    list_destination = name;
    if(tb_file_state() != TB_FILE_READY) return TB_ERR_ABSENT;
    if(file_open && !file_at_end && stick_file_close() != USB_STICK_OK){ file_failed(); return TB_ERR_ABSENT; }
    file_open = 0u;
    switch(stick_file_entry((uint16_t)index, list_name)){
    case USB_STICK_OK: break;
    case USB_STICK_NO_DEVICE: return TB_ERR_ABSENT;          /* past the last file */
    default: file_failed(); return TB_ERR_ABSENT;
    }
    list_out = 0u;
    for(list_at = 0u; list_at < NAME_CHARACTERS && list_name[list_at] != NAME_PAD; list_at++) list_destination[list_out++] = list_name[list_at];
    if(list_name[NAME_CHARACTERS] != NAME_PAD){
        list_destination[list_out++] = NAME_DOT;
        for(list_at = NAME_CHARACTERS; list_at < STICK_FILE_NAME_BYTES && list_name[list_at] != NAME_PAD; list_at++)
            list_destination[list_out++] = list_name[list_at];
    }
    list_destination[list_out] = '\0';
    return TB_OK;
}
#undef list_name

/* THE END (file.h, docs/API.md P-CH559-FILE-END): the host gives the controller back, so tellyboy/console.h may begin
 * (its USB_HELD_BY_HOST reads bUC_HOST_MODE, cleared here). The host's SOF off and the HP/HM port's pins released
 * (datasheet §16.4: UH_SETUP bUH_SOF_EN, UHUB1_CTRL bUH1_DISABLE), then the SIE and FIFO reset and the controller left in
 * neither mode: what core/ch559_telemetry.c's init does first, from its side, when it takes the controller. Refused only
 * part way through a file, where the stick is inside a READ(10) whose status it still owes (tb_file_read finishes it at
 * the file's end). Released, nothing is mounted: the next tb_file_state starts the host again, as at reset. Here rather
 * than in core/ch559_usb_stick.c, which the camera's programs link too and would carry it unused. */
int tb_file_end(void)
{
    if(file_open && !file_at_end) return TB_ERR_REFUSED;
    if(!file_started) return TB_OK;
    UH_SETUP   = 0u;
    UHUB1_CTRL = bUH1_DISABLE;
    USB_CTRL   = bUC_RESET_SIE | bUC_CLR_ALL;
    USB_CTRL   = 0u;
    file_started = 0u; file_mounted = 0u; file_fault = 0u; file_open = 0u;
    return TB_OK;
}
