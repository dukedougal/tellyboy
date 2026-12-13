/* tv_snapshot.c -- the snapshot hand-over between the main program and the producer. The rules and
 * the reason for three blocks are in tv_snapshot.h; the host test is core/tests/tv_snapshot_test.c,
 * which models present and latch below step for step: change one, change the other. */
#include "CH559.h"
#include <stdint.h>
#include "tv_snapshot.h"
#include "tv_ring.h"                 /* tb_lines_snapshot: the renderer's parameter block */
#include <tellyboy/lines.h>           /* the blocks' storage, the program's (TB_LINES_SNAPSHOTS) */

/* THE BLOCKS ARE THE PROGRAM'S, reserved by its TB_LINES_SNAPSHOTS(type) (tellyboy/lines.h): tb_lines_snapshot_storage,
 * TV_SNAPSHOT_COUNT blocks of tb_lines_snapshot_storage_bytes each. */
_Static_assert(TV_SNAPSHOT_COUNT == TB_LINES_SNAPSHOT_COUNT, "lines.h reserves the blocks this module hands over");
/* the blocks' addresses, so the producer never multiplies an index by the block size (SDCC's
 * multiply helper keeps its arguments in the overlay the main path uses). Filled by tv_snapshot_init
 * with constant indices, because SDCC 4.5 does not take an XRAM address in a code-memory initialiser
 * ("Initializer element is not a constant expression"). */
static __xdata unsigned char * __xdata snapshot_address[TV_SNAPSHOT_COUNT];
/* the three indices name the three blocks, so they sum to this whenever none is TV_SNAPSHOT_NONE */
#define SNAPSHOT_INDEX_SUM  (0u + 1u + 2u)
_Static_assert(TV_SNAPSHOT_COUNT == 3u, "SNAPSHOT_INDEX_SUM lists three blocks");

static __xdata uint8_t snapshot_drawing;              /* main program only */
static volatile __xdata uint8_t snapshot_waiting;     /* main (producer held off) and producer */
static volatile __xdata uint8_t snapshot_showing;     /* producer only (and init, before the stream) */
__xdata uint32_t tv_snapshot_presented, tv_snapshot_replaced;
volatile __xdata uint32_t tv_snapshot_taken, tv_snapshot_shown;
/* the producer's: 1 while the field running is the first of a block just taken */
static volatile __xdata uint8_t snapshot_first_field;

/* the main program's working values, file-scope so that nothing of present() is in the overlay */
static __xdata uint8_t present_published, present_previous, present_showing;
/* the producer's interrupt enable as present found it, put back as it was: present after the stream has stopped must
 * not start the producer */
static __xdata uint8_t present_producer_enabled;

void tv_snapshot_init(void)
{
    snapshot_address[0] = tb_lines_snapshot_storage;
    snapshot_address[1] = snapshot_address[0] + tb_lines_snapshot_storage_bytes;
    snapshot_address[2] = snapshot_address[1] + tb_lines_snapshot_storage_bytes;
    snapshot_showing = 0u;
    snapshot_drawing = 1u;
    snapshot_waiting = TV_SNAPSHOT_NONE;
    tv_snapshot_presented = 0u; tv_snapshot_replaced = 0u; tv_snapshot_taken = 0u; tv_snapshot_shown = 0u;
    snapshot_first_field = 0u;
    tb_lines_snapshot = snapshot_address[0];
}

__xdata uint8_t *tv_snapshot_drawing(void)
{
    return snapshot_address[snapshot_drawing];
}

void tv_snapshot_present(void)
{
    present_published = snapshot_drawing;
    /* THE ONE READ-AND-REPLACE THE PRODUCER ALSO MAKES. Holding the producer off for these two
     * moves is not waiting on it: it delays the producer by a few cycles, inside the lead the ring
     * gives it, and returns at once whatever the producer is doing. */
    present_producer_enabled = ET0;
    ET0 = 0;
    present_previous = snapshot_waiting;
    snapshot_waiting = present_published;
    ET0 = present_producer_enabled;
    tv_snapshot_presented++;
    if(present_previous != TV_SNAPSHOT_NONE){
        /* rule 3: the block that was waiting was never taken, so it is free to draw into again */
        tv_snapshot_replaced++;
        snapshot_drawing = present_previous;
        return;
    }
    /* Nothing was waiting, so the free block is the one neither published nor showing. Read the
     * showing index AFTER publishing: if the producer has taken the block just published, the block
     * it was showing is free, and either block other than the published one may be drawn. */
    present_showing = snapshot_showing;
    if(present_showing == present_published)
        snapshot_drawing = (present_published + 1u < TV_SNAPSHOT_COUNT) ? (uint8_t)(present_published + 1u) : 0u;
    else
        snapshot_drawing = (uint8_t)(SNAPSHOT_INDEX_SUM - present_published - present_showing);
}

uint8_t tv_snapshot_wanted(void)
{
    return (uint8_t)(snapshot_waiting == TV_SNAPSHOT_NONE);
}

/* tv_ring_start, with the stream stopped: a field cut short by the restart was not shown whole */
void tv_snapshot_latch_at_start(void)
{
    snapshot_first_field = 0u;
    tv_snapshot_latch();
}

/* the producer, at the field wrap: newest wins, and a field never sees two blocks */
void tv_snapshot_latch(void)
{
    /* the field that has just ended showed the block in snapshot_showing: if it was that block's first,
     * the block has now been shown whole */
    if(snapshot_first_field){ tv_snapshot_shown++; snapshot_first_field = 0u; }
    if(snapshot_waiting == TV_SNAPSHOT_NONE) return;
    snapshot_first_field = 1u;
    snapshot_showing = snapshot_waiting;
    snapshot_waiting = TV_SNAPSHOT_NONE;
    tv_snapshot_taken++;
    tb_lines_snapshot = snapshot_address[snapshot_showing];
}
