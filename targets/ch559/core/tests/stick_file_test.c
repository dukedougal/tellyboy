/*
 * stick_file_test.c -- host test of core/ch559_stick_file.c, the real source compiled on the host,
 * reading synthetic FAT32 sticks through a model of core/ch559_usb_stick.h's three read calls.
 *
 * WHAT THIS TESTS. Each case lays a file out on a model stick as a list of extents (runs of consecutive
 * clusters, in file order), builds the FAT chain for it and a root directory naming it, then mounts,
 * finds, opens and reads the file packet by packet as apps/videofromusbserver does. Checked:
 *   1. every packet is the right 64 bytes of the right sector, in file order (the sector sequence is
 *      the extents', worked out here independently of the code under test);
 *   2. AT MOST ONE FAT SECTOR BETWEEN TWO DATA READS while the file plays (MAX_FAT_SECTORS_BETWEEN_READS):
 *      the run table is a window the walk refills a FAT sector a step. The walk before the run table read
 *      8-64 FAT sectors in a row in the middle of playback at every 32 MB of film; that source fails this;
 *   3. THE DATA READ(10)s ARE THE CHAIN'S RUNS, each cut into STICK_FILE_READ_LIMIT_SECTORS pieces, in
 *      order, worked out here from the extents: the same sequence of commands, sector for sector, as a
 *      walk of the whole chain at open gave (so a run the refill hands over in pieces is read as one);
 *   4. a packet past the chain's end is USB_STICK_BAD_RESPONSE, as it always was;
 *   5. FILMS IN FAR MORE PIECES THAN THE TABLE HOLDS PLAY (17, 200 and 1,000 runs, the last of one to three
 *      one-sector clusters, scattered over 40 FAT sectors), nothing past the table's end is written, and
 *      stick_file_runs_needed is the chain's true run count once it is read. The source before the refill
 *      refused them (STICK_FILE_TOO_FRAGMENTED) and fails here;
 *   6. damaged chains (a loop, a cluster outside the FAT) end in STICK_FILE_BAD_CHAIN, not a hang;
 *   7. the root directory is itself read through the table, including a directory in two pieces.
 * It prints, for each case, the FAT sectors read at open (the open-time cost) and, for the old source,
 * the most FAT sectors read between two data packets (the stall the fix removes).
 *
 * WHAT IT DOES NOT TEST: the stick's timing, the USB layer itself, or SDCC's code (only that the C is
 * right). Cycle costs come from the listing and the emulator (BUILD.md, the stick file section).
 *
 * BUILD: make stick-file-test (the strict host flags), which also builds it against the source before the
 * refill (the 16-run table filled at open), STICK_FILE_SOURCE pointing at a copy of it from git, and
 * requires that build to fail: the films in more than 16 pieces are refused there.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SDCC's keywords mean nothing on the host; CH559.h (SFRs) is not needed by the file layer */
#define __xdata
#define __data
#define __code
#define __reentrant
#define __CH559_H__
#include "../ch559_usb_stick.h"
#ifndef STICK_FILE_SOURCE
#define STICK_FILE_SOURCE "../ch559_stick_file.c"
#endif
#include STICK_FILE_SOURCE

/* the source before the refill named its result STICK_FILE_TOO_FRAGMENTED and returned
 * USB_STICK_BAD_RESPONSE for a damaged chain */
#ifndef STICK_FILE_BAD_CHAIN
#define STICK_FILE_BAD_CHAIN USB_STICK_BAD_RESPONSE
#endif
#define MAX_FAT_SECTORS_BETWEEN_READS  1u    /* the refill's bound: one FAT sector a step, a step a data READ */

/* usb_stick.h's externs, which the file layer does not touch */
__data uint8_t usb_stick_step, usb_stick_last_token, usb_stick_last_status, usb_stick_last_length;
__data uint16_t usb_stick_last_retries;
__xdata uint16_t usb_stick_longest_nak_run, usb_stick_toggle_repeats;

/* ---------------------------------------------------------------- the model stick */
#define MBR_PARTITION_ENTRY_OFFSET   446u    /* MBR: the first partition entry */
#define MBR_ENTRY_START_OFFSET       8u      /* its starting sector, u32 */
#define PARTITION_START_SECTOR       2048u   /* where diskutil puts the first partition (1 MiB) */
/* the MBR's and the boot sector's signature, and the boot sector's bytes-per-sector field (the FAT specification;
 * written here independently of the source under test, which the source before the refill does not name) */
#define SIGNATURE_OFFSET_MODEL       510u
#define SIGNATURE_FIRST_MODEL        0x55u
#define SIGNATURE_SECOND_MODEL       0xAAu
#define BYTES_PER_SECTOR_OFFSET_MODEL 11u
#define RESERVED_SECTORS             32u     /* FAT32's usual */
#define FAT_COPIES                   2u
#define ROOT_CLUSTER                 2u
#define DIRECTORY_ENTRY_BYTES_MODEL  32u
#define END_OF_CHAIN_MARK            0x0FFFFFFFu
#define TABLE_ENTRIES                16u     /* apps/videofromusbstick's: the telemetry's 128 bytes / 8 */
#define READ_LIMIT                   STICK_FILE_READ_LIMIT_SECTORS
#define TABLE_GUARD_ENTRIES          4u      /* written with a pattern; the code must never touch them */
#define GUARD_PATTERN                0xA5u
/* a damaged chain read for this many packets without an error has not been caught (the old source
 * follows a loop for ever); far more than any case's file */
#define DAMAGED_PACKET_CEILING       1000000u

typedef struct { uint32_t first_cluster, clusters; } extent_t;

static uint32_t *fat;               /* the FAT, one u32 an entry */
static uint32_t fat_entry_count, sectors_per_fat_model, cluster_shift_model;
static uint32_t file_first_cluster, file_size_bytes;
static uint32_t root_clusters[2], root_cluster_count;   /* the root directory's clusters, in order */
static int root_entry_in_second;                          /* the file's entry is in the root's 2nd cluster */

static uint32_t fat_start_model(void)  { return PARTITION_START_SECTOR + RESERVED_SECTORS; }
static uint32_t data_start_model(void) { return fat_start_model() + FAT_COPIES * sectors_per_fat_model; }
static uint32_t cluster_sector(uint32_t cluster) { return data_start_model() + ((cluster - 2u) << cluster_shift_model); }

static void put32(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value; at[1] = (uint8_t)(value >> 8); at[2] = (uint8_t)(value >> 16); at[3] = (uint8_t)(value >> 24);
}

/* a data sector's bytes: its own number, then a pattern of it, so a packet from the wrong sector or the
 * wrong place in it is seen */
static uint8_t data_byte(uint32_t sector, uint32_t offset)
{
    if(offset < 4u) return (uint8_t)(sector >> (8u * offset));
    return (uint8_t)(sector * 131u + offset * 7u);
}

static void sector_contents(uint32_t sector, uint8_t out[USB_STICK_SECTOR_BYTES])
{
    uint32_t i;
    memset(out, 0, USB_STICK_SECTOR_BYTES);
    if(sector == 0u){
        put32(out + MBR_PARTITION_ENTRY_OFFSET + MBR_ENTRY_START_OFFSET, PARTITION_START_SECTOR);
        out[SIGNATURE_OFFSET_MODEL] = SIGNATURE_FIRST_MODEL; out[SIGNATURE_OFFSET_MODEL + 1u] = SIGNATURE_SECOND_MODEL;
        return;
    }
    if(sector == PARTITION_START_SECTOR){
        out[SIGNATURE_OFFSET_MODEL] = SIGNATURE_FIRST_MODEL; out[SIGNATURE_OFFSET_MODEL + 1u] = SIGNATURE_SECOND_MODEL;
        out[BYTES_PER_SECTOR_OFFSET_MODEL] = (uint8_t)USB_STICK_SECTOR_BYTES;          /* u16, 512: root entries and */
        out[BYTES_PER_SECTOR_OFFSET_MODEL + 1u] = (uint8_t)(USB_STICK_SECTOR_BYTES >> 8); /* FATSz16 stay 0 (FAT32) */
        out[BOOT_SECTORS_PER_CLUSTER] = (uint8_t)(1u << cluster_shift_model);
        out[BOOT_RESERVED_SECTORS] = (uint8_t)RESERVED_SECTORS;
        out[BOOT_FAT_COPIES] = (uint8_t)FAT_COPIES;
        put32(out + BOOT_SECTORS_PER_FAT, sectors_per_fat_model);
        put32(out + BOOT_ROOT_CLUSTER, ROOT_CLUSTER);
        return;
    }
    if(sector >= fat_start_model() && sector < data_start_model()){
        uint32_t fat_sector = (sector - fat_start_model()) % sectors_per_fat_model;
        for(i = 0u; i < FAT_ENTRIES_PER_SECTOR; i++)
            put32(out + i * FAT_ENTRY_BYTES, fat[fat_sector * FAT_ENTRIES_PER_SECTOR + i]);
        return;
    }
    for(uint32_t r = 0u; r < root_cluster_count; r++){
        if(sector == cluster_sector(root_clusters[r])){
            /* first cluster: a volume label, a directory, then (unless it is in the second) the file;
             * the second: other files, then (if there) the file. A zero first byte ends the list. */
            uint8_t *entry = out;
            const char *names[3] = { r == 0u ? "TELLYBOY   " : "OTHER   TXT", r == 0u ? "SUBDIR     " : "STREAM2 BIN", "STREAM1 BIN" };
            uint8_t attributes[3] = { r == 0u ? 0x08u : 0x20u, r == 0u ? 0x10u : 0x20u, 0x20u };
            int with_file = (r == 1u) == (root_entry_in_second != 0);
            for(i = 0u; i < (with_file ? 3u : 2u); i++, entry += DIRECTORY_ENTRY_BYTES_MODEL){
                memcpy(entry, names[i], STICK_FILE_NAME_BYTES);
                entry[DIRECTORY_ATTRIBUTES] = attributes[i];
                if(i == 2u){
                    entry[DIRECTORY_CLUSTER_HIGH] = (uint8_t)(file_first_cluster >> 16);
                    entry[DIRECTORY_CLUSTER_HIGH + 1u] = (uint8_t)(file_first_cluster >> 24);
                    entry[DIRECTORY_CLUSTER_LOW] = (uint8_t)file_first_cluster;
                    entry[DIRECTORY_CLUSTER_LOW + 1u] = (uint8_t)(file_first_cluster >> 8);
                    put32(entry + DIRECTORY_SIZE, file_size_bytes);
                }
            }
            /* with a second cluster to come, the first is full of deleted entries, never ending the list */
            if(r == 0u && root_cluster_count > 1u)
                for(; entry < out + USB_STICK_SECTOR_BYTES; entry += DIRECTORY_ENTRY_BYTES_MODEL){ entry[0] = 0xE5u; entry[DIRECTORY_ATTRIBUTES] = 0x20u; }
            return;
        }
        /* the rest of a directory cluster's sectors: deleted entries (never the end) for a first cluster
         * with a second to come, else zeros (the end) */
        if(sector > cluster_sector(root_clusters[r]) && sector < cluster_sector(root_clusters[r]) + (1u << cluster_shift_model)){
            if(r == 0u && root_cluster_count > 1u)
                for(i = 0u; i < USB_STICK_SECTOR_BYTES; i += DIRECTORY_ENTRY_BYTES_MODEL){ out[i] = 0xE5u; out[i + DIRECTORY_ATTRIBUTES] = 0x20u; }
            return;
        }
    }
    for(i = 0u; i < USB_STICK_SECTOR_BYTES; i++) out[i] = data_byte(sector, i);
}

/* ---------------------------------------------------------------- the model's read calls */
typedef struct { uint32_t first, count; } read_t;
static uint32_t read_sector, read_packets_left, read_packet_in_sector;
static uint8_t read_buffer[USB_STICK_SECTOR_BYTES];
static int read_open;
static read_t *reads; static size_t read_count, read_capacity;
static int playing;                              /* the file is open: FAT reads now are the defect */
static uint32_t fat_reads_while_playing, fat_reads_since_data, longest_fat_stretch, model_errors;

static int is_fat_sector(uint32_t sector) { return sector >= fat_start_model() && sector < data_start_model(); }
static int is_root_sector(uint32_t sector)
{
    uint32_t r;
    for(r = 0u; r < root_cluster_count; r++)
        if(sector >= cluster_sector(root_clusters[r]) && sector < cluster_sector(root_clusters[r]) + (1u << cluster_shift_model)) return 1;
    return 0;
}
/* a READ of the file's data: after the open, and neither the FAT nor the directory */
static size_t playing_from;
static int is_data_read(size_t r) { return r >= playing_from && !is_fat_sector(reads[r].first) && !is_root_sector(reads[r].first); }

uint8_t usb_stick_read_start(__xdata uint8_t *command_slot, uint32_t first_sector, uint16_t sector_count)
{
    (void)command_slot;
    if(read_open || sector_count == 0u){ model_errors++; return USB_STICK_BAD_STATUS; }
    if(read_count == read_capacity){
        read_capacity = read_capacity ? read_capacity * 2u : 1024u;
        reads = realloc(reads, read_capacity * sizeof *reads);
        if(!reads){ perror("realloc"); exit(2); }
    }
    reads[read_count].first = first_sector; reads[read_count].count = sector_count; read_count++;
    read_sector = first_sector; read_packets_left = (uint32_t)sector_count * USB_STICK_PACKETS_PER_SECTOR;
    read_packet_in_sector = 0u; read_open = 1;
    if(is_fat_sector(first_sector)){
        if(playing){
            fat_reads_while_playing += sector_count;
            fat_reads_since_data += sector_count;
            if(fat_reads_since_data > longest_fat_stretch) longest_fat_stretch = fat_reads_since_data;
        }
    } else fat_reads_since_data = 0u;
    sector_contents(read_sector, read_buffer);
    return USB_STICK_OK;
}

uint8_t usb_stick_read_packet(__xdata uint8_t *destination)
{
    if(!read_open || read_packets_left == 0u){ model_errors++; return USB_STICK_BAD_RESPONSE; }
    memcpy(destination, read_buffer + read_packet_in_sector * USB_STICK_PACKET_BYTES, USB_STICK_PACKET_BYTES);
    read_packets_left--;
    if(++read_packet_in_sector == USB_STICK_PACKETS_PER_SECTOR && read_packets_left){
        read_packet_in_sector = 0u; read_sector++;
        sector_contents(read_sector, read_buffer);
    }
    return USB_STICK_OK;
}

uint8_t usb_stick_read_finish(__xdata uint8_t *command_slot)
{
    (void)command_slot;
    if(!read_open || read_packets_left != 0u){ model_errors++; return USB_STICK_BAD_STATUS; }
    read_open = 0;
    return USB_STICK_OK;
}

/* ---------------------------------------------------------------- the cases */
static uint8_t test_command_slot[USB_STICK_PACKET_BYTES], test_staging[USB_STICK_PACKET_BYTES], packet[USB_STICK_PACKET_BYTES];
static stick_file_run_t run_table_memory[TABLE_ENTRIES + TABLE_GUARD_ENTRIES];
static int failures;

#define CHECK(condition, ...) do { if(!(condition)){ failures++; printf("    FAIL: " __VA_ARGS__); printf("\n"); } } while(0)

typedef enum { EXPECT_PLAYS, EXPECT_BAD_CHAIN } expect_t;

typedef struct {
    const char *name;
    uint32_t cluster_shift;             /* log2 sectors a cluster */
    uint32_t fat_sectors;
    const extent_t *extents; uint32_t extent_count;
    uint32_t chain_override_cluster, chain_override_value;   /* a damaged FAT: one entry rewritten (0: none) */
    int root_in_two_pieces;
    expect_t expect;
} case_t;

static void lay_out(const case_t *c)
{
    uint32_t e, k;
    cluster_shift_model = c->cluster_shift;
    sectors_per_fat_model = c->fat_sectors;
    fat_entry_count = c->fat_sectors * FAT_ENTRIES_PER_SECTOR;
    free(fat); fat = calloc(fat_entry_count, sizeof *fat);
    if(!fat){ perror("calloc"); exit(2); }
    fat[0] = 0x0FFFFFF8u; fat[1] = END_OF_CHAIN_MARK;
    root_cluster_count = c->root_in_two_pieces ? 2u : 1u;
    root_clusters[0] = ROOT_CLUSTER;
    root_clusters[1] = fat_entry_count - 1u;               /* far from the first: a run of its own */
    root_entry_in_second = c->root_in_two_pieces;
    fat[ROOT_CLUSTER] = c->root_in_two_pieces ? root_clusters[1] : END_OF_CHAIN_MARK;
    if(c->root_in_two_pieces) fat[root_clusters[1]] = END_OF_CHAIN_MARK;
    file_first_cluster = c->extents[0].first_cluster;
    file_size_bytes = 0u;
    for(e = 0u; e < c->extent_count; e++){
        for(k = 0u; k < c->extents[e].clusters; k++){
            uint32_t cluster = c->extents[e].first_cluster + k;
            uint32_t next = k + 1u < c->extents[e].clusters ? cluster + 1u
                          : e + 1u < c->extent_count ? c->extents[e + 1u].first_cluster : END_OF_CHAIN_MARK;
            if(cluster >= fat_entry_count || fat[cluster] != 0u){ printf("bad case layout at cluster %u\n", cluster); exit(2); }
            fat[cluster] = next;
        }
        file_size_bytes += c->extents[e].clusters << (c->cluster_shift + 9u);
    }
    if(c->chain_override_cluster) fat[c->chain_override_cluster] = c->chain_override_value;
}

static void run_case(const case_t *c)
{
    uint8_t result;
    uint32_t e, k, s, p, i, bad_packets = 0u, packets = 0u, fat_at_open;
    printf("%s\n", c->name);
    lay_out(c);
    read_count = 0u; read_open = 0; playing = 0; fat_reads_while_playing = 0u; fat_reads_since_data = 0u;
    longest_fat_stretch = 0u; model_errors = 0u;
    stick_file_runs = 0u; stick_file_read_errors = 0u;
    stick_file_buffers(test_command_slot, test_staging);
    memset(run_table_memory, GUARD_PATTERN, sizeof run_table_memory);
    stick_file_run_table(run_table_memory, (uint8_t)TABLE_ENTRIES);
    result = stick_file_mount();
    CHECK(result == USB_STICK_OK, "mount %u", result);
    result = stick_file_find("STREAM1 BIN");
    CHECK(result == USB_STICK_OK, "find %u", result);
    CHECK(stick_file_bytes == file_size_bytes, "size %u, expected %u", stick_file_bytes, file_size_bytes);
    CHECK(stick_file_first_sector == cluster_sector(file_first_cluster), "first sector");
    {   size_t before = read_count; uint32_t fat_reads = 0u; size_t r;
        result = stick_file_open();
        for(r = before; r < read_count; r++) if(is_fat_sector(reads[r].first)) fat_reads += reads[r].count;
        fat_at_open = fat_reads; }
    if(c->expect == EXPECT_BAD_CHAIN){
        /* open, or the first packet past what was walked, must fail; never hang */
        if(result == USB_STICK_OK){
            for(packets = 0u; packets < DAMAGED_PACKET_CEILING; packets++){ result = stick_file_packet(packet); if(result != USB_STICK_OK) break; }
        }
        CHECK(result == STICK_FILE_BAD_CHAIN, "a damaged chain ended with %u, expected STICK_FILE_BAD_CHAIN", result);
        printf("    damaged chain ended with result %u after %u packets\n", result, packets);
        return;
    }
    CHECK(result == USB_STICK_OK, "open %u", result);
    if(result != USB_STICK_OK) return;
    playing = 1;
    playing_from = read_count;
    /* every packet of every sector of every extent, in order */
    for(e = 0u; e < c->extent_count; e++)
        for(k = 0u; k < c->extents[e].clusters; k++)
            for(s = 0u; s < (1u << c->cluster_shift); s++){
                uint32_t sector = cluster_sector(c->extents[e].first_cluster + k) + s;
                for(p = 0u; p < USB_STICK_PACKETS_PER_SECTOR; p++){
                    result = stick_file_packet(packet);
                    packets++;
                    if(result != USB_STICK_OK){ CHECK(0, "packet %u: result %u", packets, result); return; }
                    for(i = 0u; i < USB_STICK_PACKET_BYTES; i++)
                        if(packet[i] != data_byte(sector, p * USB_STICK_PACKET_BYTES + i)){ bad_packets++; break; }
                }
            }
    CHECK(bad_packets == 0u, "%u packets were not the file's bytes in order", bad_packets);
    /* the chain's end */
    result = stick_file_packet(packet);
    CHECK(result == USB_STICK_BAD_RESPONSE, "a packet past the chain's end gave %u, expected USB_STICK_BAD_RESPONSE", result);
    result = stick_file_close();
    CHECK(result == USB_STICK_OK, "close %u", result);
    CHECK(model_errors == 0u, "%u read calls out of order", model_errors);
    CHECK(longest_fat_stretch <= MAX_FAT_SECTORS_BETWEEN_READS, "%u FAT sectors in a row between two data READs "
          "during playback, over the %u allowed", longest_fat_stretch, MAX_FAT_SECTORS_BETWEEN_READS);
    for(i = 0u; i < TABLE_GUARD_ENTRIES; i++){
        const uint8_t *guard = (const uint8_t *)&run_table_memory[TABLE_ENTRIES + i];
        for(k = 0u; k < sizeof(stick_file_run_t); k++) CHECK(guard[k] == GUARD_PATTERN, "the table's guard was written");
    }
    CHECK(stick_file_runs_needed == c->extent_count, "runs counted %u, expected %u", stick_file_runs_needed, c->extent_count);
    {   /* the data READ(10)s: each extent (a run: the cases' extents never touch) cut into READ_LIMIT pieces */
        size_t r, data_read = 0u; uint32_t expected_first, left, count; int mismatch = 0;
        for(r = 0u; r < read_count && !is_data_read(r); r++){ }
        for(e = 0u; e < c->extent_count && !mismatch; e++){
            expected_first = cluster_sector(c->extents[e].first_cluster);
            for(left = c->extents[e].clusters << c->cluster_shift; left; left -= count, expected_first += count){
                count = left > READ_LIMIT ? READ_LIMIT : left;
                while(r < read_count && !is_data_read(r)) r++;
                if(r >= read_count || reads[r].first != expected_first || reads[r].count != count){ mismatch = 1; break; }
                r++; data_read++;
            }
        }
        CHECK(!mismatch, "data READ %zu is not the chain's next piece", data_read);
    }
    {   /* a digest of the READ(10)s of the playback, to compare the old and new sources' commands */
        uint32_t digest = 2166136261u; size_t r; size_t data_reads = 0u;
        for(r = 0u; r < read_count; r++) if(!is_fat_sector(reads[r].first) && reads[r].first >= data_start_model()){
            digest = (digest ^ reads[r].first) * 16777619u; digest = (digest ^ reads[r].count) * 16777619u; data_reads++; }
        printf("    %u packets in order; runs opened %u; FAT sectors read at open %u, during playback %u (at most %u "
               "between two data READs); data READ(10)s %zu, digest %08x\n", packets, stick_file_runs, fat_at_open,
               fat_reads_while_playing, longest_fat_stretch, data_reads, digest);
    }
}

#define MANY_RUNS        200u
#define SINGLE_CLUSTERS  1000u
static extent_t fragmented[12], too_many[TABLE_ENTRIES + 1u], exactly_full[TABLE_ENTRIES], many[MANY_RUNS], singles[SINGLE_CLUSTERS];

static void make_scattered(extent_t *out, uint32_t count, uint32_t clusters_each, uint32_t seed)
{
    /* count extents placed in shuffled slots (backwards, forwards, same FAT sector and not) */
    uint32_t i, slot_stride = clusters_each + 3u, base = 1000u;
    uint32_t *slots = malloc(count * sizeof *slots);
    if(!slots){ perror("malloc"); exit(2); }
    for(i = 0u; i < count; i++) slots[i] = i;
    for(i = count - 1u; i > 0u; i--){
        uint32_t j; seed = seed * 1103515245u + 12345u; j = (seed >> 16) % (i + 1u);
        uint32_t t = slots[i]; slots[i] = slots[j]; slots[j] = t;
    }
    for(i = 0u; i < count; i++){ out[i].first_cluster = base + slots[i] * slot_stride; out[i].clusters = clusters_each + (i % 3u); }
    free(slots);
}

int main(void)
{
    /* 100 MB in one piece: over the old source's 65,535-sector run at both cluster sizes */
    static const extent_t one_small[] = { { 100u, 1024u } };                 /* 4 MB, 4 KB clusters */
    static const extent_t long_4k[] = { { 3u, 25600u } };                    /* 100 MB, 4 KB clusters */
    static const extent_t long_32k[] = { { 3u, 3200u } };                    /* 100 MB, 32 KB clusters */
    static const extent_t same_sector_hops[] = { { 10u, 5u }, { 40u, 3u }, { 20u, 2u }, { 100u, 30u }, { 300u, 1u }, { 131u, 7u } };
    static const extent_t ends_early[] = { { 500u, 20u } };
    static const extent_t loop_target[] = { { 600u, 4u } };
    case_t cases[] = {
        { "contiguous, 4 MB, 4 KB clusters", 3u, 1024u, one_small, 1u, 0u, 0u, 0, EXPECT_PLAYS },
        { "contiguous 100 MB, 4 KB clusters (old: runs split at 65,528 sectors)", 3u, 1024u, long_4k, 1u, 0u, 0u, 0, EXPECT_PLAYS },
        { "contiguous 100 MB, 32 KB clusters (old: runs split at 65,472 sectors)", 6u, 256u, long_32k, 1u, 0u, 0u, 0, EXPECT_PLAYS },
        { "fragmented: 12 runs in shuffled order", 3u, 64u, fragmented, 12u, 0u, 0u, 0, EXPECT_PLAYS },
        { "fragmented: hops forward and back within one FAT sector", 3u, 64u, same_sector_hops, 6u, 0u, 0u, 0, EXPECT_PLAYS },
        { "exactly a full table: 16 runs", 3u, 64u, exactly_full, TABLE_ENTRIES, 0u, 0u, 0, EXPECT_PLAYS },
        { "root directory in two pieces, the file's entry in the second", 3u, 64u, one_small, 1u, 0u, 0u, 1, EXPECT_PLAYS },
        { "17 runs for a 16-entry table (refused before the refill)", 3u, 64u, too_many, TABLE_ENTRIES + 1u, 0u, 0u, 0, EXPECT_PLAYS },
        { "200 runs in shuffled order", 3u, 256u, many, MANY_RUNS, 0u, 0u, 0, EXPECT_PLAYS },
        { "1,000 runs of one to three one-sector clusters, over 40 FAT sectors", 0u, 1024u, singles, SINGLE_CLUSTERS, 0u, 0u, 0, EXPECT_PLAYS },
        { "damaged: the chain loops back on itself", 3u, 64u, loop_target, 1u, 603u, 600u, 0, EXPECT_BAD_CHAIN },
        { "damaged: the chain points outside the FAT", 3u, 64u, ends_early, 1u, 519u, 0x0FFFFFF0u, 0, EXPECT_BAD_CHAIN },
    };
    size_t n;
    make_scattered(fragmented, 12u, 9u, 7u);
    make_scattered(exactly_full, TABLE_ENTRIES, 2u, 11u);
    make_scattered(too_many, TABLE_ENTRIES + 1u, 2u, 13u);
    make_scattered(many, MANY_RUNS, 3u, 17u);
    make_scattered(singles, SINGLE_CLUSTERS, 1u, 19u);
    printf("stick_file_test: %s\n", STICK_FILE_SOURCE);
    for(n = 0u; n < sizeof cases / sizeof cases[0]; n++) run_case(&cases[n]);
    free(fat); free(reads);
    if(failures){ printf("stick_file_test: %d FAILED\n", failures); return 1; }
    printf("stick_file_test: all passed\n");
    return 0;
}
