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
/* THE BOOT SECTOR'S FIELDS (Microsoft's FAT specification, "FAT: General Overview of On-Disk Format", 2000, §3.1-§3.3,
 * the BPB and its FAT32 extension; byte offsets). Every one the reader uses is checked before it is used (mount). */
#define BOOT_BYTES_PER_SECTOR       11u           /* u16 BPB_BytsPerSec: must be the reader's 512 */
#define BOOT_SECTORS_PER_CLUSTER    13u           /* BPB_SecPerClus: a power of two */
#define BOOT_RESERVED_SECTORS       14u           /* u16 BPB_RsvdSecCnt: never 0 */
#define BOOT_FAT_COPIES             16u           /* BPB_NumFATs */
#define BOOT_ROOT_ENTRIES           17u           /* u16 BPB_RootEntCnt: 0 on FAT32, whose root is a cluster chain */
#define BOOT_SECTORS_PER_FAT_16     22u           /* u16 BPB_FATSz16: 0 on FAT32, which uses BPB_FATSz32 */
#define BOOT_SECTORS_PER_FAT        36u           /* u32 BPB_FATSz32 */
#define BOOT_ROOT_CLUSTER           44u           /* u32 BPB_RootClus */
#define FAT_COPIES_MAX              2u            /* §3.1 BPB_NumFATs: "should always contain the value 2", 1 allowed */
/* the signature 0x55 0xAA at bytes 510-511 of the MBR and of the boot sector (§3.1, "Signature_word") */
#define SECTOR_SIGNATURE_OFFSET     510u
#define SECTOR_SIGNATURE_FIRST      0x55u
#define SECTOR_SIGNATURE_SECOND     0xAAu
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
#define DIRECTORY_DELETED           0xE5u         /* a first name byte of E5h: the entry is free (FAT spec §6.1) */
#define ATTRIBUTE_VOLUME_OR_DIRECTORY 0x18u       /* volume label 0x08, directory 0x10 (long names have both) */
#define NO_ENTRY_WANTED             0xFFu
#define SECTOR_SHIFT                9u            /* log2(SECTOR_BYTES) */
/* the most FAT sectors a FAT32 volume has: one entry for each of the 2^28 cluster numbers FAT_CLUSTER_MASK spans (so
 * the directory's cluster limit, fat_sectors << FAT_ENTRY_SHIFT, stays inside 32 bits) */
#define FAT32_FAT_SECTORS_MAX       ((FAT_CLUSTER_MASK + 1ul) >> FAT_ENTRY_SHIFT)
_Static_assert(FAT_ENTRIES_PER_SECTOR == (1u << FAT_ENTRY_SHIFT), "FAT_ENTRY_SHIFT");
_Static_assert(SECTOR_BYTES == (1u << SECTOR_SHIFT), "SECTOR_SHIFT");
#define BITS_ABOVE_ENTRY_SHIFT      (8u - FAT_ENTRY_SHIFT)   /* a byte's bits the shift moves into the byte above */
_Static_assert(FAT_ENTRY_SHIFT < 8u, "walk_step works out a cluster's FAT sector a byte at a time: a shift within one byte");
_Static_assert(FAT_ENTRIES_PER_SECTOR <= NO_ENTRY_WANTED, "an entry's index in its sector is a byte, and never NO_ENTRY_WANTED");
_Static_assert(PACKET_BYTES % DIRECTORY_ENTRY_BYTES == 0u, "directory entries do not straddle packets");
_Static_assert(sizeof(stick_file_run_t) == STICK_FILE_RUN_BYTES, "the callers' maps are laid out with STICK_FILE_RUN_BYTES");

static __xdata uint8_t *slot, *staging;
__xdata uint32_t stick_file_first_sector, stick_file_bytes;
__xdata uint16_t stick_file_runs, stick_file_read_errors;
__xdata uint16_t stick_file_runs_needed;
__xdata uint32_t stick_file_fat_sectors_read;
/* the layout, and the walk (XRAM: internal RAM is scarce on this part) */
static __xdata uint32_t fat_start, fat_sectors, data_start, root_cluster, first_cluster;
static __xdata uint8_t cluster_shift;
/* THE WALK, CARRIED FROM ONE STEP TO THE NEXT: the run being walked (run_first to walk_cluster, both in the
 * chain; run_first one past walk_cluster just after a stretch was handed to the table, until the next
 * entry says where the chain goes), whether any chain is left to walk, and the clusters handed to the
 * table against the most the chain may have (the file's size; for a directory, every cluster the FAT
 * has), past which the chain is damaged */
static __xdata uint32_t run_first, walk_cluster;
static __xdata uint8_t walking;
static __xdata uint32_t clusters_walked, cluster_limit;
/* THE RUN TABLE (the caller's) IS A RING OF UPCOMING RUNS: the walk writes at run_write, the reads take
 * from run_read, and run_filled are waiting; the walk refills it a FAT sector a step as reads empty it */
static __xdata stick_file_run_t * __xdata lent_run_table;
static __xdata uint8_t run_table_entries, run_write, run_read, run_filled;
/* the run being read; packets left in the READ in progress, at most STICK_FILE_READ_LIMIT_SECTORS
 * sectors' worth, so 16 bits (32 bits until 2026-12-06: a u32 test and decrement on every packet) */
static __xdata uint16_t run_packets_left;
static __xdata uint32_t run_next_sector, run_sectors_left;
_Static_assert(STICK_FILE_READ_LIMIT_SECTORS * PACKETS_PER_SECTOR <= 0xFFFFu, "a READ's packets fit run_packets_left");
static __xdata uint8_t reading;

void stick_file_buffers(__xdata uint8_t *command_slot, __xdata uint8_t *staging_packet)
{
    slot = command_slot;
    staging = staging_packet;
}

void stick_file_run_table(__xdata stick_file_run_t *table, uint8_t entries)
{
    lent_run_table = table;
    run_table_entries = entries;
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

static uint8_t cluster_in_chain(uint32_t cluster) __reentrant
{
    return cluster >= FAT_FIRST_DATA_CLUSTER && cluster < FAT_END_OF_CHAIN;
}

/* walk_cluster's entry, if the chain goes on in the same run: walk_cluster + 1, as the FAT stores it
 * (little-endian; the top nibble of the last byte is reserved, FAT_CLUSTER_MASK). Kept as bytes so a
 * contiguous chain's entries are checked a byte at a time, never as u32 arithmetic: about 390 cycles
 * an entry as u32 arithmetic (50k a FAT sector, the emulator, 2026-12-06). */
static __xdata uint8_t expected_entry[FAT_ENTRY_BYTES];
#define FAT_CLUSTER_MASK_LAST_BYTE  ((uint8_t)(FAT_CLUSTER_MASK >> 24))

static void walk_to(uint32_t cluster) __reentrant
{
    uint8_t i;
    walk_cluster = cluster;
    cluster++;
    for(i = 0u; i < FAT_ENTRY_BYTES; i++){ expected_entry[i] = (uint8_t)cluster; cluster >>= 8; }
}

/* run_first to walk_cluster into the table (the caller has made sure of room), unless the stretch is
 * empty; a chain that grows past cluster_limit is damaged */
/* Not reentrant, and its working values in XRAM, one operation a statement: it is called from the deepest
 * path the player has (stick_file_packet, next_read, walk_step), where every byte of stack is counted
 * (tools/stack_depth.py) */
static __xdata uint32_t table_clusters, table_sector;
static __xdata uint8_t table_shift;
static uint8_t run_to_table(void)
{
    if(walk_cluster < run_first) return USB_STICK_OK;
    table_clusters = walk_cluster;
    table_clusters -= run_first;
    table_clusters++;
    clusters_walked += table_clusters;
    if(clusters_walked > cluster_limit) return STICK_FILE_BAD_CHAIN;
    table_sector = run_first;
    table_sector -= FAT_FIRST_DATA_CLUSTER;
    for(table_shift = cluster_shift; table_shift; table_shift--){ table_sector <<= 1; table_clusters <<= 1; }
    table_sector += data_start;
    lent_run_table[run_write].first_sector = table_sector;
    lent_run_table[run_write].sectors = table_clusters;
    if(++run_write == run_table_entries) run_write = 0u;
    run_filled++;
    return USB_STICK_OK;
}

/* THE WALK BEGINS: nothing read yet. An empty chain is an empty table: the first packet is
 * USB_STICK_BAD_RESPONSE, as it always was. */
static void chain_begin(uint32_t cluster, uint32_t limit) __reentrant
{
    run_write = 0u; run_read = 0u; run_filled = 0u;
    run_packets_left = 0u;
    run_sectors_left = 0u;
    reading = 0u;
    stick_file_runs_needed = 0u;
    stick_file_fat_sectors_read = 0u;
    clusters_walked = 0u;
    cluster_limit = limit;
    walking = cluster_in_chain(cluster);
    run_first = cluster;
    walk_to(cluster);
}

/* ONE STEP OF THE WALK: ONE FAT SECTOR, a READ(10) of its own, never more (the walk before the run table
 * read 8 to 64 in a row in the middle of playback, 24-190 ms in which the player's rings ran dry). Called
 * with no READ in progress and room in the table. Within the sector the walk follows the chain for as long
 * as it moves forward, handing each run that ends to the table while there is room; at the sector's end
 * the run still being walked is handed over as far as it goes (it is joined up again as it is read:
 * next_read), so a step always leaves the table at least one run fuller unless the chain ends. A cluster
 * outside the FAT, or a chain longer than its file, is STICK_FILE_BAD_CHAIN. */
static __xdata uint32_t step_entry, step_sector, step_sector_first_cluster;
/* step_entry's FAT entry is in the sector being read: the two cluster numbers agree above the entry's
 * index bits (compared a byte at a time: as u32 arithmetic it took internal RAM this program lacks) */
#define ENTRY_INDEX_MASK_LOW_BYTE  ((uint8_t)(FAT_ENTRIES_PER_SECTOR - 1u))
static uint8_t entry_in_sector(void)
{
    return (((__xdata uint8_t *)&step_entry)[0] & (uint8_t)~ENTRY_INDEX_MASK_LOW_BYTE)
               == (((__xdata uint8_t *)&step_sector_first_cluster)[0] & (uint8_t)~ENTRY_INDEX_MASK_LOW_BYTE)
        && ((__xdata uint8_t *)&step_entry)[1] == ((__xdata uint8_t *)&step_sector_first_cluster)[1]
        && ((__xdata uint8_t *)&step_entry)[2] == ((__xdata uint8_t *)&step_sector_first_cluster)[2]
        && ((__xdata uint8_t *)&step_entry)[3] == ((__xdata uint8_t *)&step_sector_first_cluster)[3];
}
static __xdata uint8_t * __xdata step_at;   /* the pointer in XRAM too: internal RAM is full */
static __xdata uint8_t step_byte, step_packet, step_entry_in_packet, step_index, step_position, step_result;
static uint8_t walk_step(void)
{
    /* sector = walk_cluster >> FAT_ENTRY_SHIFT, a byte at a time (as u32 arithmetic it took four bytes of
     * internal RAM): each byte of the sector is its cluster byte shifted up one, and the next one's top bit */
    ((__xdata uint8_t *)&step_sector)[0] = (uint8_t)((((__xdata uint8_t *)&walk_cluster)[1] << BITS_ABOVE_ENTRY_SHIFT) | (((__xdata uint8_t *)&walk_cluster)[0] >> FAT_ENTRY_SHIFT));
    ((__xdata uint8_t *)&step_sector)[1] = (uint8_t)((((__xdata uint8_t *)&walk_cluster)[2] << BITS_ABOVE_ENTRY_SHIFT) | (((__xdata uint8_t *)&walk_cluster)[1] >> FAT_ENTRY_SHIFT));
    ((__xdata uint8_t *)&step_sector)[2] = (uint8_t)((((__xdata uint8_t *)&walk_cluster)[3] << BITS_ABOVE_ENTRY_SHIFT) | (((__xdata uint8_t *)&walk_cluster)[2] >> FAT_ENTRY_SHIFT));
    ((__xdata uint8_t *)&step_sector)[3] = (uint8_t)(((__xdata uint8_t *)&walk_cluster)[3] >> FAT_ENTRY_SHIFT);
    if(step_sector >= fat_sectors) return STICK_FILE_BAD_CHAIN;
    step_sector_first_cluster = walk_cluster;
    step_result = usb_stick_read_start(slot, fat_start + step_sector, 1u);
    if(step_result != USB_STICK_OK) return step_result;
    stick_file_fat_sectors_read++;
    step_index = (uint8_t)(walk_cluster & (FAT_ENTRIES_PER_SECTOR - 1u));
    /* index: the entry wanted in this sector, never behind position (the packet's first entry);
     * past the sector's last entry, or NO_ENTRY_WANTED, nothing more here is wanted */
    for(step_packet = 0u, step_position = 0u; step_packet < PACKETS_PER_SECTOR; step_packet++, step_position = (uint8_t)(step_position + FAT_ENTRIES_PER_PACKET)){
        step_result = stick_packet(staging);
        if(step_result != USB_STICK_OK) return step_result;
        for(step_entry_in_packet = (uint8_t)(step_index - step_position); step_entry_in_packet < FAT_ENTRIES_PER_PACKET; step_entry_in_packet = (uint8_t)(step_index - step_position)){
            step_at = staging + (uint8_t)(step_entry_in_packet * FAT_ENTRY_BYTES);
            if(step_at[0] == expected_entry[0] && step_at[1] == expected_entry[1] && step_at[2] == expected_entry[2]
               && (step_at[3] & FAT_CLUSTER_MASK_LAST_BYTE) == expected_entry[3]){
                /* the run goes on: walk_cluster + 1, and the entry expected after it */
                walk_cluster++; step_index++;
                for(step_byte = 0u; step_byte < FAT_ENTRY_BYTES && ++expected_entry[step_byte] == 0u; step_byte++){ }
                continue;
            }
            /* a piece of the file ends here */
            /* the entry copied a byte at a time into XRAM, both little-endian (as a u32 expression it took
             * four bytes of internal RAM, which this program does not have) */
            for(step_byte = 0u; step_byte < FAT_ENTRY_BYTES; step_byte++) ((__xdata uint8_t *)&step_entry)[step_byte] = step_at[step_byte];
            ((__xdata uint8_t *)&step_entry)[FAT_ENTRY_BYTES - 1u] &= FAT_CLUSTER_MASK_LAST_BYTE;
            step_result = run_to_table();
            if(step_result != USB_STICK_OK) return step_result;
            if(stick_file_runs_needed != STICK_FILE_RUNS_SATURATED) stick_file_runs_needed++;
            if(!cluster_in_chain(step_entry)){ walking = 0u; step_index = NO_ENTRY_WANTED; break; }
            run_first = step_entry;
            walk_to(step_entry);
            /* further on in this sector, with room in the table: taken in this same pass; anywhere else, or
             * with the table full: a step of its own */
            step_index = run_filled < run_table_entries && entry_in_sector()
                    && (uint8_t)(step_entry & (FAT_ENTRIES_PER_SECTOR - 1u)) > step_index
                  ? (uint8_t)(step_entry & (FAT_ENTRIES_PER_SECTOR - 1u)) : NO_ENTRY_WANTED;
        }
    }
    step_result = usb_stick_read_finish(staging);
    if(step_result != USB_STICK_OK) return step_result;
    /* the run still being walked, as far as it goes: walk_cluster's successor is the next step's */
    if(walking && run_filled < run_table_entries){
        step_result = run_to_table();
        if(step_result != USB_STICK_OK) return step_result;
        run_first = walk_cluster + 1u;
    }
    return USB_STICK_OK;
}

/* the walk until the table is full or the chain ends: at open, before anything is read */
static uint8_t walk_ahead(void) __reentrant
{
    uint8_t result;
    while(walking && run_filled < run_table_entries){
        result = walk_step();
        if(result != USB_STICK_OK) return result;
    }
    return USB_STICK_OK;
}

static uint8_t chain_open(uint32_t cluster, uint32_t limit) __reentrant
{
    chain_begin(cluster, limit);
    return walk_ahead();
}

/* BETWEEN TWO DATA READS: finish the one in progress, then refill the table by one FAT sector if it has
 * room and the chain is not all walked. A function of its own, called before next_read and not from it,
 * so the walk's step stands on the stack one frame higher than next_read's (tools/stack_depth.py: the
 * player's deepest path, the directory's read in stick_file_find, had one byte to spare the other way). */
static __xdata uint8_t between_result;
static uint8_t between_reads(void)
{
    if(reading){ reading = 0u; between_result = usb_stick_read_finish(staging); if(between_result != USB_STICK_OK) return between_result; }
    if(walking && run_filled < run_table_entries) return walk_step();
    return USB_STICK_OK;
}

/* the next READ: open the next run if this one is done (joining every run that carries straight on from
 * it, so a run the walk handed over in pieces is read as one), and ask for the next
 * STICK_FILE_READ_LIMIT_SECTORS of it. Once a READ, so kept out of the per-packet path below, and
 * reentrant so its temporaries go on the stack, not into full internal RAM. */
static uint8_t next_read(void) __reentrant
{
    uint8_t result;
    uint16_t sectors;
    if(run_sectors_left == 0u){
        if(run_filled == 0u) return USB_STICK_BAD_RESPONSE;          /* the chain's end */
        run_next_sector = lent_run_table[run_read].first_sector;
        run_sectors_left = lent_run_table[run_read].sectors;
        if(++run_read == run_table_entries) run_read = 0u;
        run_filled--;
        stick_file_runs++;
    }
    while(run_sectors_left < STICK_FILE_READ_LIMIT_SECTORS && run_filled
          && lent_run_table[run_read].first_sector == run_next_sector + run_sectors_left){
        run_sectors_left += lent_run_table[run_read].sectors;
        if(++run_read == run_table_entries) run_read = 0u;
        run_filled--;
    }
    sectors = run_sectors_left > STICK_FILE_READ_LIMIT_SECTORS ? STICK_FILE_READ_LIMIT_SECTORS : (uint16_t)run_sectors_left;
    result = usb_stick_read_start(slot, run_next_sector, sectors);
    if(result != USB_STICK_OK) return result;
    reading = 1u;
    run_next_sector += sectors;
    run_sectors_left -= sectors;
    run_packets_left = (uint16_t)(sectors * PACKETS_PER_SECTOR);
    return USB_STICK_OK;
}

static uint8_t chain_packet(__xdata uint8_t *destination)
{
    uint8_t result;
    if(run_packets_left == 0u){
        result = between_reads();
        if(result != USB_STICK_OK) return result;
        result = next_read();
        if(result != USB_STICK_OK) return result;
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

/* one sector: packet keep_packet into the slot, the rest into staging; a sector without the signature in its last
 * packet (looked at before the status reply lands in staging) is not one of the two this reads */
#define SIGNATURE_PACKET  (SECTOR_SIGNATURE_OFFSET / PACKET_BYTES)
#define SIGNATURE_AT      (SECTOR_SIGNATURE_OFFSET % PACKET_BYTES)
_Static_assert(SIGNATURE_PACKET == PACKETS_PER_SECTOR - 1u, "the signature is in a sector's last packet");
static uint8_t read_one_sector(uint32_t sector, uint8_t keep_packet) __reentrant
{
    uint8_t p, result = usb_stick_read_start(slot, sector, 1u);
    __xdata uint8_t *last;
    if(result != USB_STICK_OK) return result;
    for(p = 0u; p < PACKETS_PER_SECTOR; p++){
        result = stick_packet(p == keep_packet ? slot : staging);
        if(result != USB_STICK_OK) return result;
    }
    last = keep_packet == SIGNATURE_PACKET ? slot : staging;
    p = last[SIGNATURE_AT] == SECTOR_SIGNATURE_FIRST && last[SIGNATURE_AT + 1u] == SECTOR_SIGNATURE_SECOND;
    result = usb_stick_read_finish(staging);
    if(result != USB_STICK_OK) return result;
    return p ? USB_STICK_OK : USB_STICK_BAD_RESPONSE;
}

/* a 16-bit field of the boot sector in the slot */
#define BOOT_U16(at)  ((uint16_t)(slot[(at)] | ((uint16_t)slot[(at) + 1u] << 8)))
uint8_t stick_file_mount(void) __reentrant
{
    static __xdata uint32_t partition;
    uint8_t per_cluster, copies, i, result;
    result = read_one_sector(0u, (uint8_t)(MBR_PARTITION_START_OFFSET / PACKET_BYTES));
    if(result != USB_STICK_OK) return result;
    partition = little_endian_32(slot + MBR_PARTITION_START_OFFSET % PACKET_BYTES);
    if(partition == 0u) return USB_STICK_BAD_RESPONSE;                 /* sector 0 is this MBR, not a boot sector */
    result = read_one_sector(partition, 0u);
    if(result != USB_STICK_OK) return result;
    /* FAT32, as this reader walks it, and every field it uses in range, before any is used: 512-byte sectors, a
     * power-of-two cluster, one or two FATs of a size, a reserved area, and a root cluster inside the FAT */
    if(BOOT_U16(BOOT_BYTES_PER_SECTOR) != SECTOR_BYTES || BOOT_U16(BOOT_ROOT_ENTRIES) != 0u
       || BOOT_U16(BOOT_SECTORS_PER_FAT_16) != 0u || BOOT_U16(BOOT_RESERVED_SECTORS) == 0u) return USB_STICK_BAD_RESPONSE;
    per_cluster = slot[BOOT_SECTORS_PER_CLUSTER];
    if(per_cluster == 0u || (per_cluster & (uint8_t)(per_cluster - 1u)) != 0u) return USB_STICK_BAD_RESPONSE;
    copies = slot[BOOT_FAT_COPIES];
    if(copies == 0u || copies > FAT_COPIES_MAX) return USB_STICK_BAD_RESPONSE;
    fat_sectors = little_endian_32(slot + BOOT_SECTORS_PER_FAT);
    root_cluster = little_endian_32(slot + BOOT_ROOT_CLUSTER);
    if(fat_sectors == 0u || fat_sectors > FAT32_FAT_SECTORS_MAX
       || root_cluster < FAT_FIRST_DATA_CLUSTER || (root_cluster >> FAT_ENTRY_SHIFT) >= fat_sectors)
        return USB_STICK_BAD_RESPONSE;
    fat_start = partition + BOOT_U16(BOOT_RESERVED_SECTORS);
    data_start = fat_start;
    for(i = 0u; i < copies; i++) data_start += fat_sectors;            /* no library multiply */
    if(fat_start < partition || data_start < fat_start) return USB_STICK_BAD_RESPONSE;   /* past the last sector: wrapped */
    for(cluster_shift = 0u; per_cluster > 1u; per_cluster >>= 1) cluster_shift++;
    return USB_STICK_OK;
}

uint8_t stick_file_find(__xdata const char *name) __reentrant
{
    uint8_t result, i, entry_at, found = 0u, finished = 0u;
    /* a directory has no size: its chain may be as long as the FAT has clusters */
    result = chain_open(root_cluster, fat_sectors << FAT_ENTRY_SHIFT);
    if(result != USB_STICK_OK) return result;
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

uint8_t stick_file_entry(uint16_t index, __xdata char *name) __reentrant
{
    uint8_t result, i, entry_at, found = 0u, finished = 0u;
    uint16_t files = 0u;
    result = chain_open(root_cluster, fat_sectors << FAT_ENTRY_SHIFT);   /* as stick_file_find: a directory has no size */
    if(result != USB_STICK_OK) return result;
    while(!finished){
        result = chain_packet(staging);
        if(result != USB_STICK_OK) break;
        for(entry_at = 0u; entry_at < PACKET_BYTES && !finished; entry_at = (uint8_t)(entry_at + DIRECTORY_ENTRY_BYTES)){
            if(staging[entry_at] == DIRECTORY_END){ finished = 1u; break; }
            if(staging[entry_at] == DIRECTORY_DELETED) continue;
            if(staging[(uint8_t)(entry_at + DIRECTORY_ATTRIBUTES)] & ATTRIBUTE_VOLUME_OR_DIRECTORY) continue;
            if(files++ != index) continue;
            for(i = 0u; i < STICK_FILE_NAME_BYTES; i++) name[i] = (char)staging[(uint8_t)(entry_at + i)];
            found = 1u; finished = 1u;
        }
    }
    if(result == USB_STICK_BAD_RESPONSE && !found) result = USB_STICK_OK;   /* the directory's chain ended */
    if(result != USB_STICK_OK) return result;
    result = stick_file_close();
    if(result != USB_STICK_OK) return result;
    return found ? USB_STICK_OK : USB_STICK_NO_DEVICE;
}

/* the file's clusters, rounded up: the most its chain may have. Reentrant, so the u32 arithmetic's
 * temporaries go on the stack (this path is shallow) and not into internal RAM, which is full. */
static uint32_t file_cluster_limit(void) __reentrant
{
    uint8_t shift = (uint8_t)(cluster_shift + SECTOR_SHIFT);
    return (stick_file_bytes >> shift) + ((stick_file_bytes & (((uint32_t)1u << shift) - 1u)) != 0u);
}

uint8_t stick_file_open(void)
{
    return chain_open(first_cluster, file_cluster_limit());
}

uint8_t stick_file_packet(__xdata uint8_t *destination)
{
    return chain_packet(destination);
}
