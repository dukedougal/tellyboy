/*
 * ch559_stick_file.c -- see ch559_stick_file.h.
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_stick_file.h"

#define PACKET_BYTES                USB_STICK_PACKET_BYTES
#define SECTOR_BYTES                USB_STICK_SECTOR_BYTES
#define PACKETS_PER_SECTOR          USB_STICK_PACKETS_PER_SECTOR
#define MBR_PARTITION_START_OFFSET  (446u + 8u)   /* the first partition entry's starting sector */
#define BOOT_SECTORS_PER_CLUSTER    13u
#define BOOT_RESERVED_SECTORS       14u           /* u16 */
#define BOOT_FAT_COPIES             16u
#define BOOT_SECTORS_PER_FAT        36u           /* u32 */
#define BOOT_ROOT_CLUSTER           44u           /* u32 */
#define FAT_ENTRY_BYTES             4u
#define FAT_ENTRIES_PER_SECTOR      (SECTOR_BYTES / FAT_ENTRY_BYTES)        /* 128 */
#define FAT_ENTRIES_PER_PACKET      (PACKET_BYTES / FAT_ENTRY_BYTES)        /* 16 */
#define FAT_ENTRY_SHIFT             7u            /* log2(FAT_ENTRIES_PER_SECTOR) */
#define FAT_CLUSTER_MASK            0x0FFFFFFFul
#define FAT_END_OF_CHAIN            0x0FFFFFF8ul
#define FAT_FIRST_DATA_CLUSTER      2u
#define DIRECTORY_ENTRY_BYTES       32u
#define DIRECTORY_ATTRIBUTES        11u
#define DIRECTORY_CLUSTER_HIGH      20u           /* u16 */
#define DIRECTORY_CLUSTER_LOW       26u           /* u16 */
#define DIRECTORY_SIZE              28u           /* u32 */
#define DIRECTORY_END               0x00u         /* a first name byte of 0: no entries follow */
#define ATTRIBUTE_VOLUME_OR_DIRECTORY 0x18u       /* volume label 0x08, directory 0x10 (long names have both) */
#define MAX_RUN_SECTORS             0xFFFFu
_Static_assert(FAT_ENTRIES_PER_SECTOR == (1u << FAT_ENTRY_SHIFT), "FAT_ENTRY_SHIFT");
_Static_assert(PACKET_BYTES % DIRECTORY_ENTRY_BYTES == 0u, "directory entries do not straddle packets");

static __xdata uint8_t *slot, *staging;
__xdata uint32_t stick_file_first_sector, stick_file_bytes;
__xdata uint16_t stick_file_runs, stick_file_read_errors;
/* the layout, and the walk (XRAM: internal RAM is scarce on this part) */
static __xdata uint32_t fat_start, data_start, root_cluster, first_cluster;
static __xdata uint8_t cluster_shift;
static __xdata uint32_t chain_next, run_first, run_clusters, run_packets_left, walk_cluster;
static __xdata uint32_t run_next_sector, run_sectors_left;
static __xdata uint8_t reading;

void stick_file_buffers(__xdata uint8_t *command_slot, __xdata uint8_t *staging_packet)
{
    slot = command_slot;
    staging = staging_packet;
}

static uint32_t little_endian_32(__xdata const uint8_t *at) __reentrant
{
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8) | ((uint32_t)at[2] << 16) | ((uint32_t)at[3] << 24);
}

static uint32_t cluster_first_sector(uint32_t cluster) __reentrant
{
    return data_start + ((cluster - FAT_FIRST_DATA_CLUSTER) << cluster_shift);
}

static uint8_t stick_packet(__xdata uint8_t *destination)
{
    uint8_t result = usb_stick_read_packet(destination);
    if(result != USB_STICK_OK) stick_file_read_errors++;
    return result;
}

/* run_first / run_clusters from chain_next, which moves past the run */
static uint8_t find_run(void) __reentrant
{
    static __xdata uint32_t entry;
    static __xdata uint16_t index;
    uint8_t p, e, result, ended = 0u;
    run_first = chain_next;
    run_clusters = 1u;
    walk_cluster = chain_next;
    while(!ended){
        result = usb_stick_read_start(slot, fat_start + (walk_cluster >> FAT_ENTRY_SHIFT), 1u);
        if(result != USB_STICK_OK) return result;
        index = (uint16_t)(walk_cluster & (FAT_ENTRIES_PER_SECTOR - 1u));
        for(p = 0u; p < PACKETS_PER_SECTOR; p++){
            result = stick_packet(staging);
            if(result != USB_STICK_OK) return result;
            for(e = 0u; e < FAT_ENTRIES_PER_PACKET; e++){
                if(ended || (uint16_t)(p * FAT_ENTRIES_PER_PACKET + e) != index) continue;
                entry = little_endian_32(staging + (uint8_t)(e * FAT_ENTRY_BYTES)) & FAT_CLUSTER_MASK;
                if(entry == walk_cluster + 1u && ((run_clusters + 1u) << cluster_shift) <= MAX_RUN_SECTORS){
                    walk_cluster++; run_clusters++; index++;
                } else {
                    chain_next = entry; ended = 1u;
                }
            }
        }
        result = usb_stick_read_finish(staging);
        if(result != USB_STICK_OK) return result;
    }
    return USB_STICK_OK;
}

static void chain_open(uint32_t cluster) __reentrant
{
    chain_next = cluster;
    run_packets_left = 0u;
    run_sectors_left = 0u;
    reading = 0u;
}

static uint8_t chain_packet(__xdata uint8_t *destination)
{
    uint8_t result;
    uint16_t sectors;
    if(run_packets_left == 0u){
        if(reading){ reading = 0u; result = usb_stick_read_finish(staging); if(result != USB_STICK_OK) return result; }
        if(run_sectors_left == 0u){
            if(chain_next < FAT_FIRST_DATA_CLUSTER || chain_next >= FAT_END_OF_CHAIN) return USB_STICK_BAD_RESPONSE;
            result = find_run();
            if(result != USB_STICK_OK) return result;
            run_next_sector = cluster_first_sector(run_first);
            run_sectors_left = run_clusters << cluster_shift;
            stick_file_runs++;
        }
        sectors = run_sectors_left > STICK_FILE_READ_LIMIT_SECTORS ? STICK_FILE_READ_LIMIT_SECTORS : (uint16_t)run_sectors_left;
        result = usb_stick_read_start(slot, run_next_sector, sectors);
        if(result != USB_STICK_OK) return result;
        reading = 1u;
        run_next_sector += sectors;
        run_sectors_left -= sectors;
        run_packets_left = (uint32_t)sectors * PACKETS_PER_SECTOR;
    }
    run_packets_left--;
    return stick_packet(destination);
}

uint8_t stick_file_close(void)
{
    uint8_t result;
    while(run_packets_left){ run_packets_left--; result = stick_packet(staging); if(result != USB_STICK_OK) return result; }
    if(!reading) return USB_STICK_OK;
    reading = 0u;
    return usb_stick_read_finish(staging);
}

/* one sector: packet keep_packet into the slot, the rest into staging */
static uint8_t read_one_sector(uint32_t sector, uint8_t keep_packet) __reentrant
{
    uint8_t p, result = usb_stick_read_start(slot, sector, 1u);
    if(result != USB_STICK_OK) return result;
    for(p = 0u; p < PACKETS_PER_SECTOR; p++){
        result = stick_packet(p == keep_packet ? slot : staging);
        if(result != USB_STICK_OK) return result;
    }
    return usb_stick_read_finish(staging);
}

uint8_t stick_file_mount(void) __reentrant
{
    static __xdata uint32_t partition, sectors_per_fat;
    uint8_t per_cluster, copies, i, result;
    result = read_one_sector(0u, (uint8_t)(MBR_PARTITION_START_OFFSET / PACKET_BYTES));
    if(result != USB_STICK_OK) return result;
    partition = little_endian_32(slot + MBR_PARTITION_START_OFFSET % PACKET_BYTES);
    result = read_one_sector(partition, 0u);
    if(result != USB_STICK_OK) return result;
    per_cluster = slot[BOOT_SECTORS_PER_CLUSTER];
    copies = slot[BOOT_FAT_COPIES];
    sectors_per_fat = little_endian_32(slot + BOOT_SECTORS_PER_FAT);
    root_cluster = little_endian_32(slot + BOOT_ROOT_CLUSTER);
    fat_start = partition + (uint16_t)(slot[BOOT_RESERVED_SECTORS] | ((uint16_t)slot[BOOT_RESERVED_SECTORS + 1u] << 8));
    data_start = fat_start;
    for(i = 0u; i < copies; i++) data_start += sectors_per_fat;        /* no library multiply */
    if(per_cluster == 0u) return USB_STICK_BAD_RESPONSE;
    for(cluster_shift = 0u; per_cluster > 1u; per_cluster >>= 1) cluster_shift++;
    return USB_STICK_OK;
}

uint8_t stick_file_find(__code const char *name) __reentrant
{
    uint8_t result = USB_STICK_OK, i, entry_at, found = 0u, finished = 0u;
    chain_open(root_cluster);
    while(!finished){
        result = chain_packet(staging);
        if(result != USB_STICK_OK) break;
        for(entry_at = 0u; entry_at < PACKET_BYTES && !finished; entry_at = (uint8_t)(entry_at + DIRECTORY_ENTRY_BYTES)){
            if(staging[entry_at] == DIRECTORY_END){ finished = 1u; break; }
            if(staging[(uint8_t)(entry_at + DIRECTORY_ATTRIBUTES)] & ATTRIBUTE_VOLUME_OR_DIRECTORY) continue;
            for(i = 0u; i < STICK_FILE_NAME_BYTES; i++) if(staging[(uint8_t)(entry_at + i)] != (uint8_t)name[i]) break;
            if(i < STICK_FILE_NAME_BYTES) continue;
            first_cluster = ((uint32_t)(staging[(uint8_t)(entry_at + DIRECTORY_CLUSTER_HIGH)] | ((uint16_t)staging[(uint8_t)(entry_at + DIRECTORY_CLUSTER_HIGH + 1u)] << 8)) << 16)
                          | (uint16_t)(staging[(uint8_t)(entry_at + DIRECTORY_CLUSTER_LOW)] | ((uint16_t)staging[(uint8_t)(entry_at + DIRECTORY_CLUSTER_LOW + 1u)] << 8));
            stick_file_bytes = little_endian_32(staging + (uint8_t)(entry_at + DIRECTORY_SIZE));
            stick_file_first_sector = cluster_first_sector(first_cluster);
            found = 1u; finished = 1u;
        }
    }
    if(result == USB_STICK_BAD_RESPONSE && !found) result = USB_STICK_OK;   /* the directory's chain ended */
    if(result != USB_STICK_OK) return result;
    result = stick_file_close();
    if(result != USB_STICK_OK) return result;
    return found ? USB_STICK_OK : USB_STICK_NO_DEVICE;
}

uint8_t stick_file_open(void)
{
    chain_open(first_cluster);
    return USB_STICK_OK;
}

uint8_t stick_file_packet(__xdata uint8_t *destination)
{
    return chain_packet(destination);
}
