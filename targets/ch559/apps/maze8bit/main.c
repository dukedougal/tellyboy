/*
 * apps/maze8bit — a first-person maze, designed for this part and this display. See DESIGN.md.
 *
 * WHAT IT INHERITS: the shared transport (core/tv_ring.c) through the line driver (tellyboy/lines.h), whose
 * shade derivation (TB_LINES_SHADE_BYTE) gives the picture's shades.
 *
 * THE MODEL, in one paragraph. The viewer stands at a cell centre facing one of four ways and never
 * leaves that lattice, so every wall that can ever be seen lands in one of 46 fixed screen SLOTS
 * whose outlines were computed on the host (gen_geometry.py) and live in flash. Rendering is: which
 * slots are walls? That is a bit per slot, from the map. The picture is then static until the next
 * move, so it is built ONCE per move in the main loop — each column's wall, top row to bottom row,
 * from the slot tables — and handed over as a snapshot. The producer draws each line from that
 * snapshot alone (tb_lines_render). No projection arithmetic and nothing carried from line to line.
 *
 * BUILD: make APP=maze8bit     FLASH: make APP=maze8bit flash
 */
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/lines_asm.h>   /* the 8051 renderer's store and write position */
#include <tellyboy/video.h>
#include "maze8bit_geometry.h"
#include "maze8bit_sprites.h"

/* THE PICTURE: 320 x 200, 160 bytes of two pixels each (tellyboy/lines.h) */
#define PICTURE_COLUMNS   160u
#define PICTURE_LINES     200u
_Static_assert(GEOM_ROWS == PICTURE_LINES && GEOM_COLUMNS == PICTURE_COLUMNS,
               "the geometry tables were generated for a different picture");

/* THE FIELD CLOCK is tellyboy/video.h's, which runs on across a change of standard. */
__xdata uint16_t tv_fields_per_second;              /* derived from the clock plan in force */
#define tv_fields  ((uint16_t)tb_video_fields())

/* ================================================================== the map
 * 16 x 16 cells, one bit each (1 = wall), two bytes a row: 32 bytes. Anything outside is wall. */
#define MAP_SIZE        16u
#define MAP_BYTES_ROW   (MAP_SIZE / 8u)
static __xdata uint8_t map_bits[MAP_SIZE][MAP_BYTES_ROW];
static uint8_t map_wall(int8_t x, int8_t y);

/* ================================================================== the viewer
 * A cell and a facing. facing 0 = north (-y), 1 = east (+x), 2 = south (+y), 3 = west (-x). The
 * "right" of a facing is the next one round. */
#define FACING_COUNT   4u
static __code const int8_t FACING_DX[FACING_COUNT] = { 0, 1, 0, -1 };
static __code const int8_t FACING_DY[FACING_COUNT] = { -1, 0, 1, 0 };
static __xdata int8_t  viewer_x = 1, viewer_y = 1;
static __xdata uint8_t viewer_facing = 1u;
/* THE MANOEUVRE. The viewer is always part-way through one of five baked paths — a walk to the
 * next cell, an anticipatory turn (walk a cell while swinging a quarter turn), or a quarter turn on
 * the spot — and man_state says which frame of it. The map, and so the visibility of every panel,
 * belongs to the cell and facing the manoeuvre STARTED from; only the shapes change per frame. */
#define MAN_WALK      0u
#define MAN_TURN_L    1u
#define MAN_TURN_R    2u
#define MAN_PIVOT_L   3u
#define MAN_PIVOT_R   4u
static __xdata uint8_t manoeuvre = MAN_WALK, man_state, man_total = GEOM_WALK_STATES;
/* the family in force, resolved once per frame so the build loop reads no switch */
static __code const geom_panel_t *__xdata cur_panel;
static __code const geom_quad_t  *__xdata cur_quad;
static __xdata uint8_t cur_count;

static void select_family(void)
{
    switch(manoeuvre){
    case MAN_TURN_L:  cur_panel = geom_turn_l_panel;  cur_quad = geom_turn_l_quad[man_state];
                      cur_count = GEOM_TURN_L_PANELS; break;
    case MAN_TURN_R:  cur_panel = geom_turn_r_panel;  cur_quad = geom_turn_r_quad[man_state];
                      cur_count = GEOM_TURN_R_PANELS; break;
    case MAN_PIVOT_L: cur_panel = geom_pivot_l_panel; cur_quad = geom_pivot_l_quad[man_state];
                      cur_count = GEOM_PIVOT_L_PANELS; break;
    case MAN_PIVOT_R: cur_panel = geom_pivot_r_panel; cur_quad = geom_pivot_r_quad[man_state];
                      cur_count = GEOM_PIVOT_R_PANELS; break;
    default:          cur_panel = geom_walk_panel;    cur_quad = geom_walk_quad[man_state];
                      cur_count = GEOM_WALK_PANELS; break;
    }
}

/* a small linear congruential generator: 8-bit state is plenty for picking a corridor */
static __xdata uint8_t random_state = 0x5Au;
static uint8_t random_byte(void)
{
    random_state = (uint8_t)(random_state * 37u + 11u);    /* cold path: MUL AB is one clock here */
    return random_state;
}

/* ================================================================== the maze, generated here
 * MAZE CELLS SIT AT ODD BLOCK COORDINATES (1, 3, ..., 15): an 8 x 8 maze whose passages and walls
 * are each one block wide, on a 16 x 16 block map whose far boundary is the off-map "wall". The
 * maze is a spanning tree carved by HUNT-AND-KILL: walk to random unvisited neighbours carving as
 * you go; when stuck, scan the grid for an unvisited cell next to a visited one, carve into it, and
 * walk on. No stack, no lists — the visited bitmap is the only state — and it makes the long
 * committed corridors that read well in first person (Pullen: ~11 % dead ends, high "river").
 * Then a BRAIDING pass opens some dead ends into loops, which defeats wall-following and removes
 * the long walk back out of a cul-de-sac. */
#define MAZE_CELLS      (MAP_SIZE / 2u)          /* 8 */
/* ---- THE SHAPE THE MAZE FILLS ----
 * The maze does not have to be a square, and making it something else costs nothing: cells outside
 * the shape are simply never carved, so hunt-and-kill never enters them and the renderer never
 * learns the outline exists. A round maze changes corridor lengths, where dead ends cluster and
 * the whole topology, for one predicate.
 *
 * The test is on the CELL grid (8 x 8), in quarter-cell units so the radius can fall between
 * cells without a float: cell (cx, cy) is inside when its distance from the centre is within
 * SHAPE_RADIUS_Q2. Centre is (3.5, 3.5) in cells, i.e. 14 in quarter units. */
#define SHAPE_CENTRE_Q2   14        /* 3.5 cells, in quarter-cell units */
#define SHAPE_RADIUS_Q2   17        /* just over four cells: a disc that fills the 8 x 8 grid */
static uint8_t cell_in_shape(int8_t cx, int8_t cy) __reentrant
{
    static __xdata int16_t ax, ay;
    ax = (int16_t)(cx * 4 - SHAPE_CENTRE_Q2);
    ay = (int16_t)(cy * 4 - SHAPE_CENTRE_Q2);
    return (uint8_t)((ax * ax + ay * ay) <= (int16_t)(SHAPE_RADIUS_Q2 * SHAPE_RADIUS_Q2));
}

/* ---- ROOMS ----
 * An open area wider than one cell needs no engine change at all: a panel is a FACE, and the rule
 * that draws it ("this cell is wall and the cell across the face is open") is indifferent to how
 * much open space lies beyond. Knocking the four wall blocks out of a 2 x 2 group of cells after
 * the maze is carved makes a chamber, and it reads completely differently from a corridor. The one
 * thing to know is that the far side of a big room lies past the six-cell drawing depth and goes
 * black — which at this resolution reads as darkness rather than as a missing wall. */
#define ROOM_COUNT        3u
#define CELL_BLOCK(c)   ((uint8_t)((c) * 2u + 1u))
#define BRAID_ONE_IN    3u                        /* open every third dead end */
static __xdata uint8_t cell_visited[MAZE_CELLS];  /* one bit per column, a byte per row */

static void block_open(uint8_t bx, uint8_t by){ map_bits[by][bx >> 3] &= (uint8_t)~(1u << (bx & 7u)); }
static uint8_t cell_seen(uint8_t cx, uint8_t cy){ return (uint8_t)((cell_visited[cy] >> cx) & 1u); }
static void cell_mark(uint8_t cx, uint8_t cy){ cell_visited[cy] |= (uint8_t)(1u << cx); }

/* carve from cell (cx, cy) into its neighbour in direction f: the wall block and the cell block */
static void carve(uint8_t cx, uint8_t cy, uint8_t f) __reentrant
{
    block_open((uint8_t)(CELL_BLOCK(cx) + FACING_DX[f]), (uint8_t)(CELL_BLOCK(cy) + FACING_DY[f]));
    block_open((uint8_t)(CELL_BLOCK(cx) + 2 * FACING_DX[f]), (uint8_t)(CELL_BLOCK(cy) + 2 * FACING_DY[f]));
}
/* a cell may be carved only if it is on the grid AND inside the shape the maze fills */
static uint8_t cell_in_range(int8_t cx, int8_t cy) __reentrant
{
    if(cx < 0 || cy < 0 || cx >= (int8_t)MAZE_CELLS || cy >= (int8_t)MAZE_CELLS) return 0u;
    return cell_in_shape(cx, cy);
}

static void generate_maze(void) __reentrant
{
    static __xdata uint8_t x, y, cx, cy, f, tries, found, walls, choice, candidates, candidate[FACING_COUNT];
    static __xdata uint8_t rooms_made;
    static __xdata int8_t nx, ny;
    rooms_made = 0u;
    for(y = 0; y < MAP_SIZE; y++){ map_bits[y][0] = 0xFFu; map_bits[y][1] = 0xFFu; }
    for(y = 0; y < MAZE_CELLS; y++) cell_visited[y] = 0u;
    /* start at the middle of the shape, which is inside it whatever the shape is */
    cx = (uint8_t)(MAZE_CELLS / 2u); cy = (uint8_t)(MAZE_CELLS / 2u);
    cell_mark(cx, cy); block_open(CELL_BLOCK(cx), CELL_BLOCK(cy));
    /* cells outside the shape are marked seen so the hunt never looks for them */
    for(y = 0; y < MAZE_CELLS; y++)
        for(x = 0; x < MAZE_CELLS; x++)
            if(!cell_in_shape((int8_t)x, (int8_t)y)) cell_mark(x, y);
    for(;;){
        /* KILL: wander into unvisited neighbours while there are any. List the open directions,
         * pick one at random; an empty list is "stuck". */
        for(;;){
            candidates = 0u;
            for(f = 0; f < FACING_COUNT; f++){
                nx = (int8_t)(cx + FACING_DX[f]); ny = (int8_t)(cy + FACING_DY[f]);
                if(cell_in_range(nx, ny) && !cell_seen((uint8_t)nx, (uint8_t)ny)) candidate[candidates++] = f;
            }
            if(candidates == 0u) break;
            f = candidate[random_byte() % candidates];       /* 8-bit modulo: DIV AB, no helper */
            carve(cx, cy, f);
            cx = (uint8_t)(cx + FACING_DX[f]); cy = (uint8_t)(cy + FACING_DY[f]);
            cell_mark(cx, cy);
        }
        /* HUNT: the first unvisited cell with a visited neighbour; carve from that neighbour */
        found = 0u;
        for(y = 0; y < MAZE_CELLS && !found; y++)
            for(x = 0; x < MAZE_CELLS && !found; x++){
                if(cell_seen(x, y)) continue;
                for(f = 0; f < FACING_COUNT && !found; f++){
                    nx = (int8_t)(x + FACING_DX[f]); ny = (int8_t)(y + FACING_DY[f]);
                    if(cell_in_range(nx, ny) && cell_seen((uint8_t)nx, (uint8_t)ny)){
                        cx = x; cy = y; cell_mark(cx, cy);
                        /* FROM THE VISITED NEIGHBOUR INTO THE NEW CELL. carve() opens the wall
                         * block and the DESTINATION cell; carving the other way left every
                         * hunt-entered cell's own block walled — five cells in the first
                         * simulated maze, and a maze in two pieces. */
                        carve((uint8_t)nx, (uint8_t)ny, (uint8_t)((f + 2u) & (FACING_COUNT - 1u)));
                        found = 1u;
                    }
                }
            }
        if(!found) break;                               /* every cell is in the tree */
    }
    /* ROOMS: knock the wall block out of the middle of a few 2 x 2 cell groups, so those four
     * cells become one chamber. Only where every cell of the group is inside the shape and already
     * part of the maze, so a room can never be sealed off from it. */
    for(y = 1u; y + 1u < MAZE_CELLS; y++)
        for(x = 1u; x + 1u < MAZE_CELLS; x++){
            if(rooms_made >= ROOM_COUNT) break;
            if(!cell_in_shape((int8_t)x, (int8_t)y) || !cell_in_shape((int8_t)(x + 1u), (int8_t)y)
               || !cell_in_shape((int8_t)x, (int8_t)(y + 1u)) || !cell_in_shape((int8_t)(x + 1u), (int8_t)(y + 1u)))
                continue;
            if((random_byte() % 10u) != 0u) continue;
            block_open((uint8_t)(CELL_BLOCK(x) + 1u), CELL_BLOCK(y));
            block_open(CELL_BLOCK(x), (uint8_t)(CELL_BLOCK(y) + 1u));
            block_open((uint8_t)(CELL_BLOCK(x) + 1u), (uint8_t)(CELL_BLOCK(y) + 1u));
            block_open((uint8_t)(CELL_BLOCK(x) + 1u), (uint8_t)(CELL_BLOCK(y) + 2u));
            block_open((uint8_t)(CELL_BLOCK(x) + 2u), (uint8_t)(CELL_BLOCK(y) + 1u));
            rooms_made++;
        }

    /* BRAID: a dead end is a cell with three wall blocks round it; open one of them (not into
     * the boundary) for every BRAID_ONE_IN-th dead end */
    choice = 0u;
    for(y = 0; y < MAZE_CELLS; y++)
        for(x = 0; x < MAZE_CELLS; x++){
            walls = 0u;
            for(f = 0; f < FACING_COUNT; f++)
                if(map_wall((int8_t)(CELL_BLOCK(x) + FACING_DX[f]), (int8_t)(CELL_BLOCK(y) + FACING_DY[f]))) walls++;
            if(walls != 3u) continue;
            if(++choice % BRAID_ONE_IN != 0u) continue;
            for(tries = 0; tries < 8u; tries++){
                f = (uint8_t)(random_byte() & (FACING_COUNT - 1u));
                nx = (int8_t)(x + FACING_DX[f]); ny = (int8_t)(y + FACING_DY[f]);
                if(!cell_in_range(nx, ny)) continue;
                if(!map_wall((int8_t)(CELL_BLOCK(x) + FACING_DX[f]), (int8_t)(CELL_BLOCK(y) + FACING_DY[f]))) continue;
                carve(x, y, f);
                break;
            }
        }
}

/* is the cell at (x, y) a wall? Off-map counts as wall, which is what keeps every ray inside. */
static uint8_t map_wall(int8_t x, int8_t y)
{
    if(x < 0 || y < 0 || x >= (int8_t)MAP_SIZE || y >= (int8_t)MAP_SIZE) return 1u;
    return (uint8_t)((map_bits[y][(uint8_t)x >> 3] >> ((uint8_t)x & 7u)) & 1u);
}

/* the cell at depth d ahead and k to the right of the viewer, in map coordinates */
static uint8_t wall_at(uint8_t depth, int8_t lateral) __reentrant
{
    static __xdata uint8_t right;
    right = (uint8_t)((viewer_facing + 1u) & (FACING_COUNT - 1u));
    return map_wall((int8_t)(viewer_x + FACING_DX[viewer_facing] * (int8_t)depth + FACING_DX[right] * lateral),
                    (int8_t)(viewer_y + FACING_DY[viewer_facing] * (int8_t)depth + FACING_DY[right] * lateral));
}

/* ================================================================== the sky
 * A STAR IS AT INFINITY. Nothing the walker does by MOVING can shift it — only turning — so the
 * starfield is fixed for all eight frames of a walk and scrolls only through the twelve frames of
 * a turn. There is no parallax to compute, no depth, and no elevation change, because the camera
 * has no roll and no pitch: a star's column is a function of (heading + the azimuth that column
 * looks along), and its row never moves at all.
 *
 * NO STAR TABLE. Where a star is, and how high, come from a HASH of the absolute azimuth — so the
 * same azimuth always yields the same star, which is exactly what makes the sky hold still as the
 * walker turns past it and come back unchanged. Three shift-and-xor rounds on one byte, no ROM,
 * no RAM, and no multiply. The only stored data the sky needs is the arctangent table the geometry
 * already emits for the columns, and one heading byte per baked frame.
 *
 * WHAT IT COSTS: a list of the few stars actually in view — not a row per column — so the memory is
 * two bytes each and the scan-time cost is one comparison per star per row. Stars behind a wall are
 * dropped while the list is built, so a corridor with little sky in it does proportionally less
 * work, and each one costs two events out of the frame's budget. */
#define STAR_MAX        24u      /* the list; two bytes each, and a ceiling on the event cost */
#define STAR_DENSITY    3u       /* a star at one azimuth in (this + 1) */
#define STAR_SKY_FIRST  10u      /* clear of the instrument digits along the top */
#define STAR_SKY_ROWS   56u      /* the band stars occupy: near the horizon, where sky is visible */
#define STAR_SHADE      (TB_LINES_SHADES - 1u)
/* THE LIVE LIST IS IN WORLD COORDINATES, NOT SCREEN ONES. A star is an absolute azimuth and a
 * row: it was put there once and is never recomputed, so it cannot drift against the walls no
 * matter how the view turns. Each frame the list is asked, per star, which column that azimuth
 * now falls on — one subtraction and one table read — instead of every column being asked what
 * azimuth it looks along, which was 160 hashes whether there was any sky in view or not.
 *
 * Stars enter and leave. Turning uncovers a sliver of sky at one edge and buries the same width
 * at the other, so new stars are sown across the uncovered sliver and any that fall off the far
 * edge are dropped. Walking straight uncovers nothing, so the sky is then perfectly still and
 * costs one pass over a short list. A star that leaves is gone for good: turning back shows a
 * fresh sky rather than the one that was there before, which is the price of holding the view
 * rather than the whole sphere. */
static __xdata uint8_t star_az[STAR_MAX], star_row[STAR_MAX], star_count;
static __xdata uint8_t star_col[STAR_MAX], star_vrow[STAR_MAX], star_visible;
static __xdata uint8_t star_prev_yaw, star_seeded;



/* ============================== the column description: what the device draws ==============================
 * A PANEL IS DRAWN when its cell is a wall and the cell across that face is open — two map lookups,
 * and the same rule at every heading, because the panel carries its cell as an offset in the
 * manoeuvre's own frame and its face as a direction in that frame.
 *
 * ONLY THE NEAREST WALL SHOWS IN A COLUMN. Every wall is one cell tall with the eye at half height,
 * so a farther wall's extent on a column lies strictly inside a nearer one's: nearer is always
 * TALLER, and the panel with the smallest top row wins. That is a depth test with no sorting and no
 * depth buffer — the painter's algorithm without the painting.
 *
 * SHADE IS A WORLD PROPERTY: the face's world direction (a fixed light), its distance (the depth
 * cue), and the parity of its world cell (which is what separates two like faces side by side).
 * None of the three depends on where the viewer is looking, so a wall keeps its shade through a
 * turn instead of changing as the manoeuvre ends.
 */
/* INTERLEAVED, (top, bottom, shade) per column, so the assembly edge walk advances one pointer
 * three times per column instead of computing three addresses. Three separate arrays would need
 * three pointers, and this core has two — the third would be a reload per column. */
#define COL_STRIDE   3u
#define COL_TOP_OF   0u
#define COL_BOT_OF   1u
#define COL_SHADE_OF 2u
/* IN THE SNAPSHOT BEING BUILT (below, "the snapshot"): build_description points this at it */
static __xdata uint8_t *__xdata col_desc;
#define COL_IDX(c)      ((uint16_t)(((uint16_t)(c) << 1) + (c)))          /* x3 with no multiply */
#define col_top(c)      col_desc[COL_IDX(c) + COL_TOP_OF]
#define col_bot(c)      col_desc[COL_IDX(c) + COL_BOT_OF]
#define col_shade(c)    col_desc[COL_IDX(c) + COL_SHADE_OF]

static __xdata int8_t  panel_cell_x, panel_cell_y;
static __xdata uint8_t panel_world_face;

/* resolve a panel to a map cell and its face's world direction; 1 if it is drawn */
static uint8_t panel_resolve(__code const geom_panel_t *p)
{
    __xdata uint8_t right = (uint8_t)((viewer_facing + 1u) & 3u);
    panel_cell_x = (int8_t)(viewer_x + FACING_DX[viewer_facing] * p->dz + FACING_DX[right] * p->dx);
    panel_cell_y = (int8_t)(viewer_y + FACING_DY[viewer_facing] * p->dz + FACING_DY[right] * p->dx);
    if(!map_wall(panel_cell_x, panel_cell_y)) return 0u;
    panel_world_face = (uint8_t)((viewer_facing + p->face) & 3u);
    return (uint8_t)!map_wall((int8_t)(panel_cell_x + FACING_DX[panel_world_face]),
                              (int8_t)(panel_cell_y + FACING_DY[panel_world_face]));
}

/* the distance comes from the QUAD, not the panel: it is baked per frame so a wall steps
 * brightness when its own distance crosses, not in lockstep with every other wall at a cell edge */
static uint8_t panel_shade(__code const geom_panel_t *p, __code const geom_quad_t *q)
{
    __xdata int16_t s = (int16_t)geom_shade_orient[panel_world_face]
                      - (int16_t)(GEOM_SHADE_DEPTH_STEP * q->depth)
                      + (int16_t)(GEOM_SHADE_PARITY
                                  * ((uint8_t)(p->parity + (uint8_t)viewer_x + (uint8_t)viewer_y) & 1u));
    if(s < (int16_t)GEOM_SHADE_MIN) s = (int16_t)GEOM_SHADE_MIN;      /* compared as the signed shade they bound */
    if(s > (int16_t)GEOM_SHADE_MAX) s = (int16_t)GEOM_SHADE_MAX;
    return (uint8_t)s;
}

/* the absolute heading of this frame, in 256ths of a turn: the facing, plus how far into the
 * manoeuvre the baked path has swung */
static uint8_t current_yaw(void)
{
    __xdata uint8_t within;
    switch(manoeuvre){
    case MAN_TURN_L:  within = geom_turn_l_yaw[man_state];  break;
    case MAN_TURN_R:  within = geom_turn_r_yaw[man_state];  break;
    case MAN_PIVOT_L: within = geom_pivot_l_yaw[man_state]; break;
    case MAN_PIVOT_R: within = geom_pivot_r_yaw[man_state]; break;
    default:          within = geom_walk_yaw[man_state];    break;
    }
    return (uint8_t)((uint8_t)(viewer_facing << 6) + within);   /* a quarter turn is 64 of 256 */
}

static __xdata uint8_t star_i, star_k, star_turned, star_yaw;
static __xdata int8_t  star_rel;

/* sow one star at an absolute azimuth, if the list has room and the die says so */
static void star_sow(uint8_t azimuth)
{
    if(star_count >= STAR_MAX) return;
    if((random_byte() & STAR_DENSITY) != 0u) return;     /* one azimuth in (STAR_DENSITY + 1) */
    star_az[star_count] = azimuth;
    star_row[star_count] = (uint8_t)(STAR_SKY_FIRST + (random_byte() % STAR_SKY_ROWS));
    star_count++;
}

static void build_stars(void)
{
    star_yaw = current_yaw();
    if(!star_seeded){                                    /* the first frame: sow the whole view */
        star_seeded = 1u; star_prev_yaw = star_yaw;
        for(star_k = 0; star_k < GEOM_AZIMUTH_SPAN; star_k++)
            star_sow((uint8_t)(star_yaw + (uint8_t)GEOM_AZIMUTH_MIN + star_k));
    }
    /* DROP WHAT HAS LEFT THE VIEW. The last star fills the hole, so the list stays packed and
     * nothing is shuffled down. */
    star_i = 0u;
    while(star_i < star_count){
        star_rel = (int8_t)(star_az[star_i] - star_yaw);
        if(star_rel < GEOM_AZIMUTH_MIN || star_rel > GEOM_AZIMUTH_MAX){
            star_count--;
            star_az[star_i] = star_az[star_count]; star_row[star_i] = star_row[star_count];
        } else star_i++;
    }
    /* SOW WHAT HAS JUST BEEN UNCOVERED. The turn is the change in heading since the last frame,
     * read as a signed 8-bit step: a right turn uncovers that many azimuths past the right edge,
     * a left turn the same past the left. A change wider than the view leaves nothing of the old
     * sky, so the sliver is capped at the view and the whole of it is sown afresh. */
    star_turned = (uint8_t)(star_yaw - star_prev_yaw);
    if(star_turned != 0u){
        if(star_turned < 128u){                          /* turned right */
            if(star_turned > GEOM_AZIMUTH_SPAN) star_turned = GEOM_AZIMUTH_SPAN;
            for(star_k = 1u; star_k <= star_turned; star_k++)
                star_sow((uint8_t)(star_prev_yaw + (uint8_t)GEOM_AZIMUTH_MAX + star_k));
        } else {                                         /* turned left */
            star_turned = (uint8_t)(0u - star_turned);
            if(star_turned > GEOM_AZIMUTH_SPAN) star_turned = GEOM_AZIMUTH_SPAN;
            for(star_k = 1u; star_k <= star_turned; star_k++)
                star_sow((uint8_t)(star_prev_yaw - (uint8_t)(-(GEOM_AZIMUTH_MIN)) - star_k));
        }
        star_prev_yaw = star_yaw;
    }
    /* WHERE EACH ONE FALLS THIS FRAME. Occlusion does not kill a star — the wall in front of it
     * will move — it only keeps it out of this frame's list. */
    star_visible = 0u;
    for(star_i = 0; star_i < star_count; star_i++){
        star_rel = (int8_t)(star_az[star_i] - star_yaw);
        star_k = geom_column_of_azimuth[star_rel - GEOM_AZIMUTH_MIN];
        if(star_row[star_i] >= col_top(star_k)) continue;     /* a wall stands in front of it */
        star_col[star_visible] = star_k; star_vrow[star_visible] = star_row[star_i];
        star_visible++;
    }
}

/* ============================== THE EDGE WALK, IN ASSEMBLY ==============================
 * One panel: step its top and bottom edges across its columns in 8.8 fixed point and claim every
 * column where its top is above what is already there. The integer part of an 8.8 accumulator is
 * its high byte, so there is no shift anywhere; the two accumulators and two steps live in direct
 * RAM and are added with ADD/ADDC; the pointer into the interleaved description advances by
 * INC DPTR only. C rebuilt three XRAM addresses per column. */
/* all in idata: loaded into registers at entry. ew_acc is top lo, top hi, bottom lo, bottom hi;
 * ew_step the same order; ew_ptr low then high. */
static __idata uint8_t ew_count, ew_shade, ew_ptr[2], ew_acc[4], ew_step[4];

static void edge_walk(void)
{
    __asm__("mov  r0,#_ew_count\n"
            "mov  a,@r0\n"
            "jz   39$\n"
            "mov  r7,a\n"
            "mov  r0,#_ew_shade\n"
            "mov  a,@r0\n"
            "mov  b,a\n"                       /* B = the shade */
            "mov  r0,#_ew_ptr\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "mov  r0,#_ew_acc\n"               /* R2:R3 = top, R4:R5 = bottom (lo:hi, 8.8) */
            "mov  a,@r0\n"
            "mov  r2,a\n"
            "inc  r0\n"
            "mov  a,@r0\n"
            "mov  r3,a\n"
            "inc  r0\n"
            "mov  a,@r0\n"
            "mov  r4,a\n"
            "inc  r0\n"
            "mov  a,@r0\n"
            "mov  r5,a\n"
            "30$:\n"
            "movx a,@dptr\n"                   /* the column's current top */
            "mov  r6,a\n"
            "mov  a,r3\n"                      /* this panel's top here: the integer part */
            "clr  c\n"
            "subb a,r6\n"                      /* carry set: ours is nearer (a smaller row) */
            "jnc  31$\n"
            "mov  a,r3\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "mov  a,r5\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "mov  a,b\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "sjmp 32$\n"
            "31$:\n"
            "inc  dptr\n"
            "inc  dptr\n"
            "inc  dptr\n"
            "32$:\n"
            "mov  r0,#_ew_step\n"              /* top += step; bottom += step (16-bit each) */
            "mov  a,r2\n"
            "add  a,@r0\n"
            "mov  r2,a\n"
            "inc  r0\n"
            "mov  a,r3\n"
            "addc a,@r0\n"
            "mov  r3,a\n"
            "inc  r0\n"
            "mov  a,r4\n"
            "add  a,@r0\n"
            "mov  r4,a\n"
            "inc  r0\n"
            "mov  a,r5\n"
            "addc a,@r0\n"
            "mov  r5,a\n"
            "djnz r7,30$\n"
            "39$:\n");
}

static __xdata uint8_t build_i, build_width;
static __xdata int16_t build_step;
static __xdata uint16_t build_addr;

static void build_columns(void) __reentrant
{
    __code const geom_quad_t *q;
    static __xdata uint16_t i;
    select_family();
    for(i = 0; i < COL_STRIDE * PICTURE_COLUMNS; i += COL_STRIDE){ col_desc[i] = 255u; col_desc[i + COL_SHADE_OF] = 0u; }
    for(build_i = 0; build_i < cur_count; build_i++){
        q = &cur_quad[build_i];
        if(q->first == 255u) continue;                       /* not drawn at this frame */
        if(!panel_resolve(&cur_panel[build_i])) continue;
        ew_shade = panel_shade(&cur_panel[build_i], q);
        build_width = (uint8_t)(q->last - q->first);
        /* A PANEL SEEN EDGE-ON HAS NO COLUMNS, and zero is the one width that is not harmless.
         * It is the divisor of both edge steps below, and it is the count edge_walk loads into R7
         * — where DJNZ reads 0 as 256, so the walk would step 256 columns of three bytes each
         * through a col_desc that holds 160, scribbling three hundred bytes over whatever follows
         * it. This is the third place in this app where a length of zero had to be refused before
         * a DJNZ could see it; see SOLVED-PROBLEMS. */
        if(build_width == 0u) continue;
        ew_count = build_width;
        /* the two divides per panel — in the main loop, never the interrupt */
        ew_acc[0] = 0u; ew_acc[1] = q->top_first;
        ew_acc[2] = 0u; ew_acc[3] = q->bot_first;
        build_step = (int16_t)((((int16_t)q->top_last - (int16_t)q->top_first) << 8) / (int16_t)build_width);
        ew_step[0] = (uint8_t)build_step; ew_step[1] = (uint8_t)(build_step >> 8);
        build_step = (int16_t)((((int16_t)q->bot_last - (int16_t)q->bot_first) << 8) / (int16_t)build_width);
        ew_step[2] = (uint8_t)build_step; ew_step[3] = (uint8_t)(build_step >> 8);
        build_addr = (uint16_t)col_desc + COL_IDX(q->first);
        ew_ptr[0] = (uint8_t)build_addr; ew_ptr[1] = (uint8_t)(build_addr >> 8);
        edge_walk();
    }
}

/* ================================================================== the instruments
 * TWO NUMBERS ACROSS THE TOP, because a bar says "some" and a number says how many. The left is
 * how many fields the last picture took to BUILD — the frame interval, so 1 or 2 means the walker
 * moves at the pace it was asked to and anything larger means it is being held back by the
 * renderer. The right is how many scanlines the producer MISSED since the previous build: this one
 * should read zero, and any other value is the row hook overrunning its scanline.
 *
 * The digits are three columns wide — six pixels — which is the smallest that stays legible
 * through a composite cable, and they are composited into the row image like the compass, so they
 * cost nothing at scan time. */
#define DIGIT_W          3u
#define DIGIT_H          5u
#define DIGIT_GAP        1u
#define DIGIT_ROW        2u
#define INSTRUMENT_SHADE (TB_LINES_SHADES - 1u)
#define BUILD_DIGITS     2u          /* fields per build: two digits is plenty */
#define LATE_DIGITS      3u
#define BUILD_COLUMN     8u
#define LATE_COLUMN      (BUILD_COLUMN + BUILD_DIGITS * (DIGIT_W + DIGIT_GAP) + 3u)
/* each row of a digit as three bits, most significant on the left */
static __code const uint8_t digit_glyph[10][DIGIT_H] = {
    {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
    {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,1,1}, {7,5,7,5,7}, {7,5,7,1,7},
};
static __xdata uint16_t instrument_build_fields, instrument_late_lines;
/* PICTURES PER SECOND, counted rather than derived. The walker asks for a rebuild every
 * FRAME_FIELDS fields, so the nominal rate is known — but the number worth showing is the one the
 * device actually achieves, which falls below the nominal one as soon as a build outlasts its
 * slot. Builds are tallied as they finish and the tally is latched once a second against the
 * field counter, which is the only clock this program has. */
static __xdata uint16_t fps_mark;
static __xdata uint8_t  fps_builds;
/* the digits, worked out once per build: composite_row runs 200 times and must not divide 200 times */
static __xdata uint8_t instrument_digit[BUILD_DIGITS + LATE_DIGITS];

static void instrument_update(void)
{
    __xdata uint16_t v;
    __xdata uint8_t i;
    v = instrument_build_fields;
    for(i = BUILD_DIGITS; i-- > 0u; ){ instrument_digit[i] = (uint8_t)(v % 10u); v /= 10u; }
    v = instrument_late_lines;
    for(i = LATE_DIGITS; i-- > 0u; ){ instrument_digit[BUILD_DIGITS + i] = (uint8_t)(v % 10u); v /= 10u; }
}

/* ================================================================== the compass
 * The view alone cannot say which way is north: with flat-shaded walls every facing looks the same,
 * which is why Monster Maze carried a compass and Wayout an automap. A letter in the top-left
 * corner, drawn at COLUMN resolution (each glyph cell is one byte, two pixels wide) so that it
 * composites into the row image like anything else and costs nothing at scan time. */
#define COMPASS_COLUMN   2u
#define COMPASS_ROW      2u
#define COMPASS_W        4u          /* columns: 8 pixels */
#define COMPASS_H        7u          /* rows */
#define COMPASS_SHADE    (TB_LINES_SHADES - 1u)
/* N E S W as 4-wide bit rows, MSB = left */
static __code const uint8_t compass_glyph[FACING_COUNT][COMPASS_H] = {
    { 0x9, 0xD, 0xB, 0x9, 0x9, 0x9, 0x9 },   /* N */
    { 0xF, 0x8, 0x8, 0xE, 0x8, 0x8, 0xF },   /* E */
    { 0x7, 0x8, 0x8, 0x6, 0x1, 0x1, 0xE },   /* S */
    { 0x9, 0x9, 0x9, 0x9, 0xB, 0xF, 0x9 },   /* W */
};

/* ================================================================== the walker
 * FIVE MANOEUVRES AND A PAUSE, chosen at the moment one ends.
 *
 * THE TURN IS ANTICIPATORY, which is the whole reason the turn families exist: the decision to look
 * down a side corridor is taken BEFORE the walk into the corner begins, and the turn family then
 * walks that same cell while swinging the heading. The eye enters the corner already looking into
 * it, instead of arriving and then rotating on the spot.
 *
 * AT A CORNER IT LOOKS, WITH A CHANCE, AND THEN THINKS. Reaching a cell with a side opening, there
 * is CORNER_LOOK_PERCENT chance of turning into it. A turn is followed by a pause of
 * PAUSE_TENTHS — long enough to take in what is down there — after which it either carries on that
 * way or pivots back and carries on as it was.
 *
 * A turn is also slower than a walk by construction: GEOM_TURN_STATES frames against
 * GEOM_WALK_STATES, and each frame held the same length of time.
 */
/* THE PACE, in one place. A cell is covered in WALK_TENTHS_PER_CELL, divided into the walk
 * family's frames; every manoeuvre holds each frame for that same length of time, so a turn —
 * GEOM_TURN_STATES frames against a walk's GEOM_WALK_STATES — is slower than a walk by
 * construction rather than by a separate constant. Derived from tv_fields_per_second, so the pace
 * is the same on NTSC's 60 fields and PAL's 50. A frame cannot be shown faster than its picture is
 * built; the left instrument bar says how long that takes. */
/* ONE PACE, FLAT OUT, timed by the field clock like any program's (tellyboy/video.h; docs/API.md D5). A cell in two
 * tenths puts FRAME_FIELDS at 1 -- a new frame asked for every field, which is the floor, because a picture is
 * published at a field end and so cannot appear sooner than one field after the last -- so the pace stops deciding the
 * frame rate and the BUILD decides it: the main loop will not start a build while the previous one is still waiting to
 * be published, so the walker advances exactly as fast as build_description finishes and the left instrument reads the
 * rate the device achieves. Until 2026-12-08 a build switch (make PACE=watch) gave back a strolling pace of a cell in
 * 1.6 s with a 1.8 s corner dwell; the owner removed it (D5): a program's own build options are not the API's. */
#define WALK_TENTHS_PER_CELL  2u
#define FRAME_FIELDS          (tv_fields_per_second * WALK_TENTHS_PER_CELL / 10u / GEOM_WALK_STATES)
/* SLOWED BY A QUARTER, TWICE, at the user's request (2026-11-21): the walk runs at 3/4 x 3/4 = 9/16
 * of the speed it would otherwise reach, i.e. every frame is held for 16/9 of the time it naturally
 * took. The hold
 * is a fraction of each frame's MEASURED interval, not a fixed field count, because at
 * performance pace FRAME_FIELDS is already 1 and the rate is set by how long build_description
 * takes, which varies with the view — no constant could slow that by an exact quarter. The
 * remainder of each division is carried to the next frame, so the average is exact even though
 * each hold is a whole number of fields. */
#define PACE_SLOWDOWN_NUMERATOR    (4u * 4u)   /* two successive quarter slowdowns: (4/3)^2 */
#define PACE_SLOWDOWN_DENOMINATOR  (3u * 3u)
_Static_assert(PACE_SLOWDOWN_NUMERATOR >= PACE_SLOWDOWN_DENOMINATOR,
               "the slowdown holds a frame longer; it cannot shorten one");
_Static_assert(60u * WALK_TENTHS_PER_CELL / 10u / GEOM_WALK_STATES >= 1u,
               "FRAME_FIELDS must not reach zero: a picture cannot be published twice in a field");

#define CORNER_LOOK_PERCENT   60u    /* chance of turning to look down a side corridor */
#define CONTINUE_PERCENT      55u    /* ...and, after the pause, of carrying on that way */
/* ONE TENTH, NOT NONE. At zero the wait condition is unsigned "< 0", permanently false, and the whole pause branch
 * including its early return is removed by the preprocessor -- which changes the shape of walker_frame rather than just
 * its timing. A single tenth is imperceptible at this pace. */
#define PAUSE_TENTHS          1u
/* NO VISIT COUNT. The old walker steered toward the least-visited neighbour and needed a byte per
 * cell for it; this one chooses by chance at corners, so those 256 bytes of XRAM went to the
 * column description instead — which is where the picture now comes from. */
static __xdata uint8_t pausing, last_turn_was_left;
static __xdata uint16_t pause_started_field;

static uint8_t cell_open(int8_t x, int8_t y) __reentrant { return (uint8_t)!map_wall(x, y); }
static uint8_t open_in(uint8_t facing_dir)
{
    return cell_open((int8_t)(viewer_x + FACING_DX[facing_dir]), (int8_t)(viewer_y + FACING_DY[facing_dir]));
}
/* is direction d open from the cell one step ahead in `from`? */
static uint8_t open_beyond(uint8_t from, uint8_t d) __reentrant
{
    static __xdata int8_t ax, ay;
    ax = (int8_t)(viewer_x + FACING_DX[from]); ay = (int8_t)(viewer_y + FACING_DY[from]);
    return cell_open((int8_t)(ax + FACING_DX[d]), (int8_t)(ay + FACING_DY[d]));
}

static void begin(uint8_t which, uint8_t total)
{
    manoeuvre = which; man_state = 0u; man_total = total;
}

/* choose what to do from a standing start at a cell centre */
static void choose_manoeuvre(void)
{
    __xdata uint8_t left = (uint8_t)((viewer_facing + 3u) & 3u);
    __xdata uint8_t right = (uint8_t)((viewer_facing + 1u) & 3u);
    __xdata uint8_t can_left, can_right;
    if(open_in(viewer_facing)){
        /* THE DECISION IS TAKEN HERE, one cell early, which is what lets the turn be anticipatory */
        can_left  = open_beyond(viewer_facing, left);
        can_right = open_beyond(viewer_facing, right);
        if((can_left || can_right) && (random_byte() % 100u) < CORNER_LOOK_PERCENT){
            if(can_left && (!can_right || (random_byte() & 1u))){
                last_turn_was_left = 1u; begin(MAN_TURN_L, GEOM_TURN_STATES);
            } else {
                last_turn_was_left = 0u; begin(MAN_TURN_R, GEOM_TURN_STATES);
            }
            return;
        }
        begin(MAN_WALK, GEOM_WALK_STATES);
        return;
    }
    /* a wall ahead: pivot on the spot toward somewhere open, preferring a way not yet taken */
    if(open_in(left) && (!open_in(right) || (random_byte() & 1u))){
        last_turn_was_left = 1u; begin(MAN_PIVOT_L, GEOM_TURN_STATES);
    } else if(open_in(right)){
        last_turn_was_left = 0u; begin(MAN_PIVOT_R, GEOM_TURN_STATES);
    } else {
        last_turn_was_left = 1u; begin(MAN_PIVOT_L, GEOM_TURN_STATES);   /* a dead end: turn round */
    }
}

/* one frame. Returns 1 if the picture must be rebuilt. */
static uint8_t walker_frame(void)
{
    if(pausing){
        if((uint16_t)(tv_fields - pause_started_field) < (uint16_t)(tv_fields_per_second * PAUSE_TENTHS / 10u))
            return 0u;
        pausing = 0u;
        /* CARRY ON THAT WAY, OR TURN BACK. Turning back is a pivot the other way, after which the
         * walker is looking as it was before the corner and carries on. */
        if(open_in(viewer_facing) && (random_byte() % 100u) < CONTINUE_PERCENT) choose_manoeuvre();
        else begin(last_turn_was_left ? MAN_PIVOT_R : MAN_PIVOT_L, GEOM_TURN_STATES);
        return 1u;
    }
    if(++man_state < man_total) return 1u;                 /* part way through: new shapes only */
    man_state = 0u;
    /* the manoeuvre has landed: commit its effect on the lattice */
    switch(manoeuvre){
    case MAN_TURN_L:
        viewer_x = (int8_t)(viewer_x + FACING_DX[viewer_facing]);
        viewer_y = (int8_t)(viewer_y + FACING_DY[viewer_facing]);
        viewer_facing = (uint8_t)((viewer_facing + 3u) & 3u);
        pausing = 1u; pause_started_field = tv_fields; break;
    case MAN_TURN_R:
        viewer_x = (int8_t)(viewer_x + FACING_DX[viewer_facing]);
        viewer_y = (int8_t)(viewer_y + FACING_DY[viewer_facing]);
        viewer_facing = (uint8_t)((viewer_facing + 1u) & 3u);
        pausing = 1u; pause_started_field = tv_fields; break;
    case MAN_PIVOT_L: viewer_facing = (uint8_t)((viewer_facing + 3u) & 3u); break;
    case MAN_PIVOT_R: viewer_facing = (uint8_t)((viewer_facing + 1u) & 3u); break;
    default:
        viewer_x = (int8_t)(viewer_x + FACING_DX[viewer_facing]);
        viewer_y = (int8_t)(viewer_y + FACING_DY[viewer_facing]);
        break;
    }
    if(!pausing) choose_manoeuvre();
    return 1u;
}

/* ================================================================== creatures and objects
 * ONE CREATURE AND ONE CHEST, drawn only in the viewer's own column at depths 2..5 — Daggorath's
 * rule, and the reason is occlusion: in the straight-ahead column nothing nearer than the sprite
 * can overlap its slot, so it needs no clipping at all. Line of sight is a map test: every cell
 * between the viewer and the sprite must be open. The creature wanders; the chest sits.
 *
 * NOT DRAWN AT PRESENT, as before: the sprites were switched off while the maze was stabilised, and
 * their overlay was part of the row hook the line renderer contract replaced (2026-12-05). The
 * placements are still worked out; drawing them again means carrying them in the snapshot and
 * overlaying them in tb_lines_render. */
/* READ BY THE INTERRUPT IN THIS ORDER, byte by byte through one pointer: active, top, height,
 * left, then the address of the image's first row descriptor (low byte first — SDCC's byte order
 * for a 16-bit value, and what the assembly expects). */
typedef struct {
    uint8_t  active, top, height, left;
    uint8_t  desc_lo, desc_hi;
} sprite_place_t;
#define SPRITE_SLOTS      2u             /* [0] is the farther of the two: drawn first */
static __xdata sprite_place_t sprite_next[SPRITE_SLOTS];

static __xdata int8_t  creature_x = CELL_BLOCK(5), creature_y = CELL_BLOCK(3), creature_facing = 1;
static __xdata uint8_t creature_frame;
static __xdata int8_t  chest_x = CELL_BLOCK(2), chest_y = CELL_BLOCK(6);
/* the creature walks at the viewer's pace, and takes two steps per cell */
#define CREATURE_PERIOD_FIELDS   (tv_fields_per_second * WALK_TENTHS_PER_CELL * PACE_SLOWDOWN_NUMERATOR \
                                  / (10u * PACE_SLOWDOWN_DENOMINATOR))   /* a cell, same (slowed) pace */
#define CREATURE_FRAME_FIELDS    (CREATURE_PERIOD_FIELDS / 2u)

static void creature_step(void)
{
    __xdata uint8_t f, tries, back = (uint8_t)((creature_facing + 2u) & (FACING_COUNT - 1u));
    __xdata int8_t nx, ny;
    for(tries = 0; tries < 8u; tries++){
        f = (uint8_t)(random_byte() & (FACING_COUNT - 1u));
        if(f == back) continue;                             /* do not turn round in a corridor */
        nx = (int8_t)(creature_x + FACING_DX[f]); ny = (int8_t)(creature_y + FACING_DY[f]);
        if(map_wall(nx, ny)) continue;
        creature_x = nx; creature_y = ny; creature_facing = f;
        return;
    }
    creature_facing = back;                                 /* a dead end: turn round, move next time */
}

/* depth of (x, y) straight ahead of the viewer with open line of sight, or 0 if not in view */
static uint8_t depth_in_view(int8_t x, int8_t y) __reentrant
{
    static __xdata uint8_t d;
    static __xdata int8_t px, py;
    px = viewer_x; py = viewer_y;
    for(d = 1; d <= SPRITE_DEPTH_LAST; d++){
        px = (int8_t)(px + FACING_DX[viewer_facing]); py = (int8_t)(py + FACING_DY[viewer_facing]);
        if(px == x && py == y) return (d >= SPRITE_DEPTH_FIRST) ? d : 0u;
        if(map_wall(px, py)) return 0u;
    }
    return 0u;
}

/* THE SLOT A SPRITE STANDS IN is the far face of the cell straight ahead at that depth — panel
 * (dx 0, dz d, face 2 = pointing back at the eye) in the WALK family. Found once at boot. */
static __xdata uint8_t sprite_slot_panel[GEOM_DEPTH_MAX + 1u];
static void find_sprite_slots(void)
{
    __xdata uint8_t i;
    for(i = 0; i <= GEOM_DEPTH_MAX; i++) sprite_slot_panel[i] = 0xFFu;
    for(i = 0; i < GEOM_WALK_PANELS; i++)
        if(geom_walk_panel[i].dx == 0 && geom_walk_panel[i].face == 2u
           && geom_walk_panel[i].dz >= 0 && geom_walk_panel[i].dz <= (int8_t)GEOM_DEPTH_MAX)
            sprite_slot_panel[geom_walk_panel[i].dz] = i;
}

/* SPRITES ARE DRAWN DURING A STRAIGHT WALK ONLY. Through a turn the view sweeps and a creature
 * would have to swing across it, which needs a projection the device does not carry — so they are
 * held back rather than drawn in the wrong place. */
static __xdata uint16_t place_addr;
static void place_sprite(sprite_place_t *place, uint8_t depth, uint8_t image_index) __reentrant
{
    __code const sprite_image_t *img;
    __code const geom_quad_t *slot;
    static __xdata uint8_t idx;
    if(depth == 0u || manoeuvre != MAN_WALK){ place->active = 0u; return; }
    idx = sprite_slot_panel[depth];
    if(idx == 0xFFu){ place->active = 0u; return; }
    slot = &geom_walk_quad[man_state][idx];
    if(slot->first == 255u || slot->last <= slot->first){ place->active = 0u; return; }
    img = &sprite_image[(depth - SPRITE_DEPTH_FIRST) * SPRITE_IMAGES_PER_DEPTH + image_index];
    place->active = 1u; place->height = img->height;
    place->top  = (uint8_t)(slot->bot_first - img->height);
    place->left = (uint8_t)(slot->first + ((slot->last - slot->first) - img->width) / 2u);
    place_addr = (uint16_t)&sprite_rowdesc[img->rowdesc];
    place->desc_lo = (uint8_t)place_addr; place->desc_hi = (uint8_t)(place_addr >> 8);
}

/* work out both placements for the current viewer, farther one first, and hand them to the hook */
static void update_sprites(void)
{
    __xdata uint8_t dc = depth_in_view(creature_x, creature_y);
    __xdata uint8_t dk = depth_in_view(chest_x, chest_y);
    __xdata uint8_t creature_image = creature_frame;                    /* frames come first */
    __xdata uint8_t chest_image = SPRITE_CREATURE_FRAMES;                /* then the chest */
    if(dk >= dc){ place_sprite(&sprite_next[0], dk, chest_image); place_sprite(&sprite_next[1], dc, creature_image); }
    else        { place_sprite(&sprite_next[0], dc, creature_image); place_sprite(&sprite_next[1], dk, chest_image); }
}

/* HOW MANY RUNS A SINGLE ROW CAN CARRY, derived rather than chosen. A glyph column of w pixels
 * breaks into at most (w + 1) / 2 runs — alternate pixels lit — so the instrument digits and the
 * compass each contribute that much, and the stars get a little headroom on top for the rows where
 * one happens to sit beside the rest.
 *
 * IT MUST NOT BE EXACTLY THE WORST CASE. The emitting loop tests this cap before deciding whether
 * to extend the previous run or start a new one, so at the cap even a pixel that would have MERGED
 * into the run beside it is thrown away — the run count stops growing but the picture keeps losing
 * pixels. Five digits at two runs plus a two-run compass comes to exactly twelve, which is what the
 * cap used to be, and the missing pixels showed up as black lines through the numbers. */
#define DIGIT_RUNS_MAX    ((DIGIT_W + 1u) / 2u)
#define COMPASS_RUNS_MAX  ((COMPASS_W + 1u) / 2u)
#define STAR_RUNS_SPARE   2u
#define OVERLAY_RUNS_MAX  ((BUILD_DIGITS + LATE_DIGITS) * DIGIT_RUNS_MAX \
                           + COMPASS_RUNS_MAX + STAR_RUNS_SPARE)
static __xdata uint8_t ov_first[OVERLAY_RUNS_MAX], ov_last[OVERLAY_RUNS_MAX], ov_shade[OVERLAY_RUNS_MAX];
static __xdata uint8_t ov_count;

/* the overlay runs on `row`: the compass, the instrument digits and the stars, as (first, last,
 * shade). Called by both passes so the two always agree about how many there are. */
static __xdata uint8_t ovl_i, ovl_b, ovl_col, ovl_bits, ovl_gr;
static void overlay_runs(uint8_t row)
{
    ov_count = 0u;
    /* --- the instrument digits --- */
    if(row >= DIGIT_ROW && row < DIGIT_ROW + DIGIT_H){
        ovl_gr = (uint8_t)(row - DIGIT_ROW);
        for(ovl_i = 0; ovl_i < BUILD_DIGITS + LATE_DIGITS; ovl_i++){
            ovl_col = (ovl_i < BUILD_DIGITS)
                    ? (uint8_t)(BUILD_COLUMN + ovl_i * (DIGIT_W + DIGIT_GAP))
                    : (uint8_t)(LATE_COLUMN + (ovl_i - BUILD_DIGITS) * (DIGIT_W + DIGIT_GAP));
            ovl_bits = digit_glyph[instrument_digit[ovl_i]][ovl_gr];
            for(ovl_b = 0; ovl_b < DIGIT_W; ovl_b++)
                if((ovl_bits & (uint8_t)(4u >> ovl_b)) && ov_count < OVERLAY_RUNS_MAX){
                    /* extend the previous run when this pixel abuts it */
                    if(ov_count && ov_shade[ov_count - 1u] == INSTRUMENT_SHADE
                       && ov_last[ov_count - 1u] == (uint8_t)(ovl_col + ovl_b))
                        ov_last[ov_count - 1u]++;
                    else { ov_first[ov_count] = (uint8_t)(ovl_col + ovl_b);
                           ov_last[ov_count] = (uint8_t)(ovl_col + ovl_b + 1u);
                           ov_shade[ov_count] = INSTRUMENT_SHADE; ov_count++; }
                }
        }
    }
    /* --- the compass --- */
    if(row >= COMPASS_ROW && row < COMPASS_ROW + COMPASS_H){
        ovl_bits = compass_glyph[viewer_facing][row - COMPASS_ROW];
        for(ovl_b = 0; ovl_b < COMPASS_W; ovl_b++)
            if((ovl_bits & (uint8_t)(0x8u >> ovl_b)) && ov_count < OVERLAY_RUNS_MAX){
                if(ov_count && ov_shade[ov_count - 1u] == COMPASS_SHADE
                   && ov_last[ov_count - 1u] == (uint8_t)(COMPASS_COLUMN + ovl_b))
                    ov_last[ov_count - 1u]++;
                else { ov_first[ov_count] = (uint8_t)(COMPASS_COLUMN + ovl_b);
                       ov_last[ov_count] = (uint8_t)(COMPASS_COLUMN + ovl_b + 1u);
                       ov_shade[ov_count] = COMPASS_SHADE; ov_count++; }
            }
    }
    /* --- the stars --- */
    for(ovl_i = 0; ovl_i < star_visible && ov_count < OVERLAY_RUNS_MAX; ovl_i++)
        if(star_vrow[ovl_i] == row){
            ov_first[ov_count] = star_col[ovl_i];
            ov_last[ov_count] = (uint8_t)(star_col[ovl_i] + 1u);
            ov_shade[ov_count] = STAR_SHADE; ov_count++;
        }
}

/* ================================================================== the snapshot
 * WHAT ONE FRAME IS DRAWN FROM, and all the producer ever reads (core/tv_ring.h, "THE LINE RENDERER
 * CONTRACT"; core/tv_snapshot.h). main() builds it into the block tv_snapshot_drawing() names and
 * presents it; tellyboy keeps three (the one being built, the newest complete one, the one on the
 * screen) and latches the newest at each field wrap.
 *
 * WHY THE COLUMN DESCRIPTION AND NOT THE EVENTS. Until 2026-12-05 the frame was a per-row list of span
 * events, and the producer applied each row's events to a line buffer that still held the row two
 * above: every line was the sum of every line before it. Under the contract a line must be a function
 * of the snapshot and its own number, and the column description already is one: a column is wall
 * from its top row to its bottom row and background elsewhere, so line r is, column by column,
 * (top <= r < bottom) ? shade : background. It is also smaller -- 480 bytes against 1,618 for a bank
 * of events -- which is what lets three blocks fit where two banks of events did.
 *
 * ONE COMPARISON A COLUMN, BECAUSE EVERY WALL STRADDLES THE HORIZON. The eye is at half the wall
 * height, so every wall a column can show spans the picture's middle row: over every drawn quad of
 * every manoeuvre in maze8bit_geometry.h the top is at most row 94 and the bottom at least row 106
 * (checked over all 4,560 quads, 2026-12-05). Above WALL_SPLIT_ROW a column is wall exactly when its
 * top is at or above the line, below it exactly when its bottom is below the line. The builder counts
 * any column that breaks this (wall_straddle_breaks), which the geometry says cannot happen.
 *
 * THE OVERLAYS -- the instrument digits, the compass and the stars -- are the runs overlay_runs()
 * gives each row, stored per row and drawn over the walls. Only rows above OVERLAY_ROW_LIMIT carry
 * any. The event list drew the same runs, and restored what was under one when it ended with the
 * shade of the run's first column; drawn over walls computed afresh, a line needs no restore. */
#define WALL_SPLIT_ROW          (PICTURE_LINES / 2u)
#define OVERLAY_BAND_FIRST_ROW  ((DIGIT_ROW < COMPASS_ROW) ? DIGIT_ROW : COMPASS_ROW)
#define OVERLAY_BAND_END_ROW    ((DIGIT_ROW + DIGIT_H > COMPASS_ROW + COMPASS_H) ? DIGIT_ROW + DIGIT_H : COMPASS_ROW + COMPASS_H)
#define OVERLAY_ROW_LIMIT       (STAR_SKY_FIRST + STAR_SKY_ROWS)
#define OVERLAY_RUN_BYTES       3u          /* first column, last column (exclusive), shade */
#define OVERLAY_RUN_MAX         ((OVERLAY_BAND_END_ROW - OVERLAY_BAND_FIRST_ROW) * OVERLAY_RUNS_MAX + STAR_MAX)
_Static_assert(OVERLAY_BAND_END_ROW <= STAR_SKY_FIRST, "a star row can also carry digits or the compass: the run bound is wrong");
_Static_assert(OVERLAY_BAND_END_ROW <= OVERLAY_ROW_LIMIT, "the digits or the compass reach below the overlay rows");
_Static_assert(OVERLAY_RUN_MAX < 256u, "an overlay run index is a byte");
_Static_assert(OVERLAY_ROW_LIMIT <= WALL_SPLIT_ROW, "the overlay rows are looked up as one byte of row");
typedef struct {
    uint8_t column[COL_STRIDE * PICTURE_COLUMNS];             /* (top, bottom, shade) a column: FIRST, see below */
    uint8_t overlay_first[OVERLAY_ROW_LIMIT + 1u];       /* the index of each row's first overlay run */
    uint8_t overlay_run[OVERLAY_RUN_MAX * OVERLAY_RUN_BYTES];
} maze_snapshot_t;
TB_LINES_SNAPSHOTS(maze_snapshot_t);
/* the wall kernels take the column description at the snapshot's own address: no offset to add */
#define SNAPSHOT_COLUMN_OFFSET  0
_Static_assert(SNAPSHOT_COLUMN_OFFSET == 0u, "the column description is not the snapshot's first member");

/* the block being built; its column description is col_desc */
static __xdata maze_snapshot_t *__xdata build_snapshot;




/* WHICH ROWS CAN CARRY AN OVERLAY — a bit per row, set once per frame. overlay_runs is 431
 * instructions and was being called for all 199 rows in both passes; fewer than forty rows can
 * ever have anything on them (the digits, the compass, the stars, and the row after each, where
 * they turn off). */
#define OVERLAY_ROW_BYTES  ((PICTURE_LINES + 8u) / 8u)
static __xdata uint8_t overlay_row_bit[OVERLAY_ROW_BYTES];
static __xdata uint8_t orm_i, orm_r;
static void overlay_row_set(uint8_t r){ if(r < PICTURE_LINES) overlay_row_bit[r >> 3] |= (uint8_t)(1u << (r & 7u)); }
static void overlay_rows_mark(void)
{
    for(orm_i = 0; orm_i < OVERLAY_ROW_BYTES; orm_i++) overlay_row_bit[orm_i] = 0u;
    for(orm_r = DIGIT_ROW; orm_r <= DIGIT_ROW + DIGIT_H; orm_r++) overlay_row_set(orm_r);
    for(orm_r = COMPASS_ROW; orm_r <= COMPASS_ROW + COMPASS_H; orm_r++) overlay_row_set(orm_r);
    for(orm_i = 0; orm_i < star_visible; orm_i++){ overlay_row_set(star_vrow[orm_i]); overlay_row_set((uint8_t)(star_vrow[orm_i] + 1u)); }
}
#define overlay_row_possible(r)  (overlay_row_bit[(r) >> 3] & (uint8_t)(1u << ((r) & 7u)))


static __xdata uint8_t build_overlay_count;
static __xdata uint8_t *__xdata build_overlay_run;

static void build_description(void) __reentrant
{
    static __xdata uint8_t c, row;
    static __xdata uint16_t late_before, late_in_build;
    late_before = (uint16_t)(tb_lines_late_lines() + tb_lines_missed_lines());
    build_snapshot = (__xdata maze_snapshot_t *)tb_lines_draw();
    col_desc = build_snapshot->column;
    build_columns();
    build_stars();                      /* after the columns: a star behind a wall is dropped here */

    /* WHAT THE EVENT LIST NEVER DREW is made background here, so the line renderer's one comparison
     * a column agrees with it: a column whose top is below the picture or whose bottom is not below
     * its top had no events at all. */
    for(c = 0; c < PICTURE_COLUMNS; c++){
        if(col_top(c) >= PICTURE_LINES || col_bot(c) <= col_top(c)) col_shade(c) = 0u;
    }

    /* the overlays, row by row, as the event list placed them (event_put's checks kept) */
    overlay_rows_mark();
    build_overlay_count = 0u;
    build_overlay_run = build_snapshot->overlay_run;
    for(row = 0u; row < OVERLAY_ROW_LIMIT; row++){
        build_snapshot->overlay_first[row] = build_overlay_count;
        if(row == 0u || !overlay_row_possible(row)) continue;
        overlay_runs(row);
        for(c = 0; c < ov_count; c++){
            if(ov_last[c] <= ov_first[c] || ov_last[c] > PICTURE_COLUMNS) continue;
            if(build_overlay_count >= OVERLAY_RUN_MAX) continue;    /* the run bound says this cannot happen */
            build_overlay_run[0] = ov_first[c];
            build_overlay_run[1] = ov_last[c];
            build_overlay_run[2] = ov_shade[c];
            build_overlay_run += OVERLAY_RUN_BYTES;
            build_overlay_count++;
        }
    }
    build_snapshot->overlay_first[OVERLAY_ROW_LIMIT] = build_overlay_count;

    tb_lines_present();                                     /* shown from the next field on */

    /* the instruments for the NEXT build's picture: how long this one took, and how many lines
     * the producer missed since the last one */
    /* LATCHED TO THE WORST SEEN, not this build's count. Read per build the number changes every
     * build and is unreadable on the screen; as a peak it stands still and answers the only
     * question worth asking of it — how far behind the producer has ever fallen. */
    late_in_build = (uint16_t)((uint16_t)(tb_lines_late_lines() + tb_lines_missed_lines()) - late_before);
    if(late_in_build > instrument_late_lines) instrument_late_lines = late_in_build;
    /* PICTURES PER SECOND, counted rather than derived. The nominal rate is known from
     * FRAME_FIELDS, but what is worth showing is what the device achieves, which falls below
     * nominal as soon as a build outlasts its slot. Counted here, where a build has just finished,
     * and latched once a second against the field count -- the only clock this program has, and an
     * exact one. The mark advances by a whole second rather than being reset to now, so a late build
     * does not shorten the next window. */
    if(fps_builds < 255u) fps_builds++;
    if((uint16_t)(tv_fields - fps_mark) >= tv_fields_per_second){
        fps_mark = (uint16_t)(fps_mark + tv_fields_per_second);
        instrument_build_fields = fps_builds;
        fps_builds = 0u;
    }
    instrument_update();
}

/* ================================================================== the line renderer
 * tb_lines_render (core/tv_ring.h, "THE LINE RENDERER CONTRACT"): called by the producer for every
 * picture line, in the producer interrupt. It reads the latched snapshot and nothing else of main's,
 * and writes the 160 bytes of the line at tb_lines_out and its scratch below.
 *
 * A LINE IS ITS WALLS, THEN ITS OVERLAY RUNS. The walls are one pass over the 160 columns (above):
 * read the column's top (or bottom), compare it with the line, read its shade, and look the byte up
 * in a table in internal RAM indexed by shade * 2 + the comparison's carry, so a column that is not
 * wall on this line comes out as the background byte with no branch. Every byte goes out with the
 * one-cycle 0xA5 store (MOVX @DPTR1,A and INC DPTR1). Then the line's overlay runs, a few bytes each.
 * The kernels are their own functions, never inlined into C (torusmesh measured why: SDCC keeps C
 * values in registers that inline assembly overwrites).
 *
 * THE BYTE TABLE: [row parity][shade * 2 + 0] is the shade's byte for that parity, [... + 1] the
 * background byte. 52 bytes of internal RAM, filled once at boot. */
#define RENDER_LUT_ENTRIES   (2u * TB_LINES_SHADES)
TB_LINES_SCRATCH __idata uint8_t render_byte_lut[2][RENDER_LUT_ENTRIES];
_Static_assert(2u * RENDER_LUT_ENTRIES < 128u, "the byte table and its index do not fit internal RAM's upper half addressing");
/* what the kernels read directly */
TB_LINES_SCRATCH __data uint8_t render_row, render_lut, render_overlay_count;
TB_LINES_SCRATCH __data uint16_t render_overlay_address;
TB_LINES_SCRATCH const __xdata maze_snapshot_t *__xdata render_snapshot;
TB_LINES_SCRATCH __xdata uint8_t render_overlay_index;
/* the assembler reads these: the columns in groups of four, unrolled, and the overlay run's size */
#define WALL_COLUMNS_PER_GROUP  4
#define WALL_GROUPS             40
_Static_assert(WALL_COLUMNS_PER_GROUP * WALL_GROUPS == PICTURE_COLUMNS, "the wall pass does not cover the line");
_Static_assert(COL_STRIDE == 3u && COL_TOP_OF == 0u && COL_BOT_OF == 1u && COL_SHADE_OF == 2u,
               "the wall kernels step (top, bottom, shade) with three INC DPTRs a column");

/* the shade bytes, folded by the compiler from lines.h's derivation: with a variable shade its
 * nested choices leave branches SDCC proves unreachable, which --Werror refuses */
#define SHADE_BYTES_OF_PARITY(parity) { \
    TB_LINES_SHADE_BYTE(0u, parity), TB_LINES_SHADE_BYTE(1u, parity), TB_LINES_SHADE_BYTE(2u, parity), TB_LINES_SHADE_BYTE(3u, parity), \
    TB_LINES_SHADE_BYTE(4u, parity), TB_LINES_SHADE_BYTE(5u, parity), TB_LINES_SHADE_BYTE(6u, parity), TB_LINES_SHADE_BYTE(7u, parity), \
    TB_LINES_SHADE_BYTE(8u, parity), TB_LINES_SHADE_BYTE(9u, parity), TB_LINES_SHADE_BYTE(10u, parity), TB_LINES_SHADE_BYTE(11u, parity), \
    TB_LINES_SHADE_BYTE(12u, parity) }
static __code const uint8_t shade_byte_of[2][TB_LINES_SHADES] = { SHADE_BYTES_OF_PARITY(0u), SHADE_BYTES_OF_PARITY(1u) };
_Static_assert(TB_LINES_SHADES == 13u, "SHADE_BYTES_OF_PARITY lists thirteen shades");
#define SHADE_BACKGROUND  0u

static void render_lut_fill(void)
{
    static __xdata uint8_t shade, parity;
    for(parity = 0u; parity < 2u; parity++)
        for(shade = 0u; shade < TB_LINES_SHADES; shade++){
            render_byte_lut[parity][2u * shade]      = shade_byte_of[parity][shade];
            render_byte_lut[parity][2u * shade + 1u] = shade_byte_of[parity][SHADE_BACKGROUND];
        }
}

/* ABOVE THE HORIZON a column is wall on this line exactly when its top is at or above it. With R7 =
 * 255 - line, ADD A,R7 on the top carries exactly when top > line: the background half of the table.
 * Per column: MOVX, INC, INC (past the bottom), ADD, MOVX (shade), INC, RLC (shade * 2 + carry), ADD
 * (the parity's table), MOV R0, MOV A,@R0, 0xA5: eleven one-cycle instructions. */
static void render_walls_above(void)
{
    __asm
        mov  dptr, #_tb_lines_snapshot
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  dph, a
        mov  dpl, r2                     ; DPTR0: the snapshot, whose column description is first
        lcall _tb_lines_fill_start       ; the write position: the line (tellyboy/lines.h; A and DPTR0 kept)
        mov  a, #0xFF
        clr  c
        subb a, _render_row
        mov  r7, a                       ; 255 - line
        mov  r5, _render_lut
        mov  r6, #WALL_GROUPS
    00900$:
        movx a, @dptr
        inc  dptr
        inc  dptr
        add  a, r7
        movx a, @dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        inc  dptr
        add  a, r7
        movx a, @dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        inc  dptr
        add  a, r7
        movx a, @dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        inc  dptr
        add  a, r7
        movx a, @dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        djnz r6, 00900$
    __endasm;
}

/* BELOW THE HORIZON a column is wall exactly when its bottom is below the line. With R7 = line + 1,
 * CPL then ADD A,R7 on the bottom carries exactly when bottom <= line: the background half. The
 * pointer starts on column 0's bottom and steps past the next column's top. Twelve cycles a column. */
static void render_walls_below(void)
{
    __asm
        mov  dptr, #_tb_lines_snapshot
        movx a, @dptr
        mov  r2, a
        inc  dptr
        movx a, @dptr
        mov  dph, a
        mov  dpl, r2
        inc  dptr                        ; DPTR0: the bottom row of column 0
        lcall _tb_lines_fill_start       ; the write position: the line (tellyboy/lines.h; A and DPTR0 kept)
        mov  a, _render_row
        inc  a
        mov  r7, a                       ; line + 1 (the line is below 200, so this cannot wrap)
        mov  r5, _render_lut
        mov  r6, #WALL_GROUPS
    00910$:
        movx a, @dptr
        inc  dptr
        cpl  a
        add  a, r7
        movx a, @dptr
        inc  dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        cpl  a
        add  a, r7
        movx a, @dptr
        inc  dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        cpl  a
        add  a, r7
        movx a, @dptr
        inc  dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        movx a, @dptr
        inc  dptr
        cpl  a
        add  a, r7
        movx a, @dptr
        inc  dptr
        inc  dptr
        rlc  a
        add  a, r5
        mov  r0, a
        mov  a, @r0
        .db  TB_LINES_STORE
        djnz r6, 00910$
    __endasm;
}

/* THE LINE'S OVERLAY RUNS: render_overlay_count runs of (first, last, shade) from
 * render_overlay_address, each a fill of last - first bytes (at least one: the builder keeps no
 * other) at the line plus first. */
static void render_overlays(void)
{
    __asm
        mov  dpl, _render_overlay_address
        mov  dph, (_render_overlay_address + 1)
        mov  r6, _render_overlay_count
        mov  r5, _render_lut
    00920$:
        movx a, @dptr                    ; first column
        mov  r2, a
        inc  dptr
        movx a, @dptr                    ; last column, exclusive
        inc  dptr
        clr  c
        subb a, r2
        mov  r4, a                       ; how many bytes
        movx a, @dptr                    ; shade
        inc  dptr
        add  a, acc                      ; shade * 2: the byte for the shade itself
        add  a, r5
        mov  r0, a
        mov  a, @r0
        mov  r1, a
        mov  _tb_lines_fill_column, r2
        lcall _tb_lines_fill_start_at    ; the write position: the line plus first (tellyboy/lines.h; A, C)
        mov  a, r1
    00921$:
        .db  TB_LINES_STORE
        djnz r4, 00921$
        djnz r6, 00920$
    __endasm;
}

void tb_lines_render(void)
{
    render_row = (uint8_t)tb_lines_line;                  /* the picture is 200 lines */
    render_lut = (render_row & 1u) ? (uint8_t)(uint16_t)render_byte_lut[1] : (uint8_t)(uint16_t)render_byte_lut[0];
    if(render_row < WALL_SPLIT_ROW) render_walls_above(); else render_walls_below();
    if(render_row >= OVERLAY_ROW_LIMIT) return;
    render_snapshot = TB_LINES_SNAPSHOT(maze_snapshot_t);
    render_overlay_index = render_snapshot->overlay_first[render_row];
    render_overlay_count = (uint8_t)(render_snapshot->overlay_first[render_row + 1u] - render_overlay_index);
    if(render_overlay_count == 0u) return;
    render_overlay_address = (uint16_t)render_snapshot->overlay_run
                           + (uint16_t)(((uint16_t)render_overlay_index << 1) + render_overlay_index);   /* x3 */
    render_overlays();
}
_Static_assert(PICTURE_LINES <= 256u, "the renderer reads the picture line as one byte");
_Static_assert(OVERLAY_RUN_BYTES == 3u, "the overlay address is the index times three, written as a shift and an add");

/* ================================================================== the video, started */

static __code const tb_lines_config_t lines_config = {
    .rows = PICTURE_LINES, .columns = PICTURE_COLUMNS, .standard = TB_VIDEO_NTSC };
#define MILLIHERTZ_PER_HERTZ  1000ul
/* The field rate, from the clock plan actually in force (the driver derives it) -- not a 50/60 written
 * down twice. Everything paced in wall-clock time divides by this one value, in whole fields. */
static void fields_per_second_update(void)
{
    tv_fields_per_second = (uint16_t)(tb_video_field_milli_hz() / MILLIHERTZ_PER_HERTZ);
}
static void start_standard(uint8_t standard)
{
    (void)tb_video_set_standard(standard);
    fields_per_second_update();
}

/* ================================================================== main */
#define DWELL_SECONDS   120u

int main(void)
{
    __xdata uint8_t standard = TB_VIDEO_NTSC;
    __xdata uint16_t standard_started_field, last_walk_field, last_creature_field, last_frame_field;
    /* the slowdown hold (PACE_SLOWDOWN_*): when the current one began, how many fields it lasts,
     * and the part of a field owed from earlier divisions */
    __xdata uint16_t hold_started_field = 0u, hold_fields = 0u, hold_owed;
    __xdata uint8_t holding = 0u, hold_remainder = 0u;

        generate_maze();
    /* stand the viewer, the creature and the chest on open blocks — with an irregular outline the
     * old fixed coordinates can land inside the wall */
    viewer_x = (int8_t)CELL_BLOCK(MAZE_CELLS / 2u); viewer_y = (int8_t)CELL_BLOCK(MAZE_CELLS / 2u);
    creature_x = viewer_x; creature_y = viewer_y;
    chest_x = viewer_x; chest_y = viewer_y;
    find_sprite_slots();
    choose_manoeuvre();
    render_lut_fill();                  /* the renderer's shade bytes exist from here on */
    (void)tb_lines_begin(&lines_config);
    fields_per_second_update();
    build_description();                /* the first picture, presented: shown from the next field */
    standard_started_field = tv_fields;
    last_walk_field = tv_fields; last_creature_field = tv_fields; last_frame_field = tv_fields;
    update_sprites();

    for(;;){
        /* one action per period, and only once the previous picture has been published — a
         * rebuild into the bank the interrupt still reads would tear */
        /* one action per period, and a new picture only once the last has been taken (tellyboy's
         * optional "wanted" test): one picture a field at most, as the two banks gave */
        if(tb_lines_frame_wanted() && (uint16_t)(tv_fields - last_walk_field) >= FRAME_FIELDS){
            if(!holding){
                /* the frame is due: hold it for a further (N-D)/D of the time it actually took */
                hold_owed = (uint16_t)((uint16_t)(tv_fields - last_walk_field)
                                       * (PACE_SLOWDOWN_NUMERATOR - PACE_SLOWDOWN_DENOMINATOR)
                                       + hold_remainder);
                hold_fields = (uint16_t)(hold_owed / PACE_SLOWDOWN_DENOMINATOR);
                hold_remainder = (uint8_t)(hold_owed % PACE_SLOWDOWN_DENOMINATOR);
                hold_started_field = tv_fields;
                holding = 1u;
            }
            if((uint16_t)(tv_fields - hold_started_field) >= hold_fields){
                holding = 0u;
                last_walk_field = tv_fields;
                if(walker_frame()){ build_description(); update_sprites(); }
            }
        }
        if((uint16_t)(tv_fields - last_creature_field) >= CREATURE_PERIOD_FIELDS){
            last_creature_field = tv_fields;
            creature_step(); update_sprites();
        }
        if((uint16_t)(tv_fields - last_frame_field) >= CREATURE_FRAME_FIELDS){
            last_frame_field = tv_fields;
            creature_frame = (uint8_t)((creature_frame + 1u) % SPRITE_CREATURE_FRAMES);
            update_sprites();
        }
        if((uint16_t)(tv_fields - standard_started_field)
           >= (uint16_t)(tv_fields_per_second * DWELL_SECONDS)){
            standard = (standard == TB_VIDEO_NTSC) ? TB_VIDEO_PAL : TB_VIDEO_NTSC;   /* NTSC and PAL, in turn */
            start_standard(standard);
            standard_started_field = tv_fields;
            last_walk_field = tv_fields;
            holding = 0u;
        }
    }
}
