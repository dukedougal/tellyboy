/*
 * apps/maze8bit — a first-person maze, designed for this part and this display. See DESIGN.md.
 *
 * WHAT IT INHERITS: tv_scanout.c, the video display mechanism, and nothing else.
 *
 * THE MODEL, in one paragraph. The viewer stands at a cell centre facing one of four ways and never
 * leaves that lattice, so every wall that can ever be seen lands in one of 46 fixed screen SLOTS
 * whose outlines were computed on the host (gen_geometry.py) and live in flash. Rendering is: which
 * slots are walls? That is a bit per slot, from the map. The picture is then static until the next
 * move, so it is built ONCE per move in the main loop — composited a row at a time from the slot
 * tables and diffed against the previous row into a short list of span EVENTS per row — and the
 * producer interrupt only applies those events, a few bytes a line, into the buffer that already
 * holds the previous line. No projection arithmetic, no per-column work, nothing per frame.
 *
 * BUILD: make APP=maze8bit     FLASH: make APP=maze8bit flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_scanout.h"
#include "colour_clock.h"         /* usb_isr's vector must be visible in this file */
#include "maze8bit_geometry.h"
#include "maze8bit_sprites.h"

_Static_assert(GEOM_ROWS == TV_PICTURE_LINES && GEOM_COLUMNS == TV_COLUMNS,
               "the geometry tables were generated for a different picture");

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
static uint8_t cell_in_shape(int8_t cx, int8_t cy)
{
    __xdata int16_t ax = (int16_t)(cx * 4 - SHAPE_CENTRE_Q2);
    __xdata int16_t ay = (int16_t)(cy * 4 - SHAPE_CENTRE_Q2);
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
static void carve(uint8_t cx, uint8_t cy, uint8_t f)
{
    block_open((uint8_t)(CELL_BLOCK(cx) + FACING_DX[f]), (uint8_t)(CELL_BLOCK(cy) + FACING_DY[f]));
    block_open((uint8_t)(CELL_BLOCK(cx) + 2 * FACING_DX[f]), (uint8_t)(CELL_BLOCK(cy) + 2 * FACING_DY[f]));
}
/* a cell may be carved only if it is on the grid AND inside the shape the maze fills */
static uint8_t cell_in_range(int8_t cx, int8_t cy)
{
    if(cx < 0 || cy < 0 || cx >= (int8_t)MAZE_CELLS || cy >= (int8_t)MAZE_CELLS) return 0u;
    return cell_in_shape(cx, cy);
}

static void generate_maze(void)
{
    __xdata uint8_t x, y, cx, cy, f, tries, found, walls, choice, candidates, candidate[FACING_COUNT];
    __xdata uint8_t rooms_made = 0u;
    __xdata int8_t nx, ny;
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
static uint8_t wall_at(uint8_t depth, int8_t lateral)
{
    __xdata uint8_t right = (uint8_t)((viewer_facing + 1u) & (FACING_COUNT - 1u));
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
#define STAR_SHADE      (TV_SHADE_COUNT - 1u)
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
static __xdata uint8_t col_desc[COL_STRIDE * TV_COLUMNS];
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
    if(s < GEOM_SHADE_MIN) s = GEOM_SHADE_MIN;
    if(s > GEOM_SHADE_MAX) s = GEOM_SHADE_MAX;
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

static void build_columns(void)
{
    __code const geom_quad_t *q;
    __xdata uint16_t i;
    select_family();
    for(i = 0; i < COL_STRIDE * TV_COLUMNS; i += COL_STRIDE){ col_desc[i] = 255u; col_desc[i + COL_SHADE_OF] = 0u; }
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
#define INSTRUMENT_SHADE (TV_SHADE_COUNT - 1u)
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
#define COMPASS_SHADE    (TV_SHADE_COUNT - 1u)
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
/* TWO PACES, AND THEY MEASURE DIFFERENT THINGS.
 *
 * WALKING PACE is the one the maze was designed to be watched at: a cell in WALK_TENTHS_PER_CELL,
 * and a dwell of PAUSE_TENTHS at a corner, long enough to take in what is down the side corridor
 * before deciding whether to go that way. At this pace the frame rate is whatever the pace asks
 * for, and the device is idle between frames.
 *
 * PERFORMANCE PACE runs it flat out to find out what the device can actually do. A cell in two
 * tenths puts FRAME_FIELDS at 1 — a new frame asked for every field, which is the floor, because a
 * picture is published at a field end and so cannot appear sooner than one field after the last —
 * and the corner dwell goes to nothing. The pace then stops deciding the frame rate and the BUILD
 * decides it: the main loop will not start a build while the previous one is still waiting to be
 * published, so the walker advances exactly as fast as build_description finishes and the left
 * instrument reads the rate the device achieves rather than the rate we asked for.
 *
 * THIS IS THE DEFAULT. The app is a demonstration of how fast this part can raycast, so the build
 * that needs no argument is the one that runs flat out. `make APP=maze8bit PACE=watch` gives back
 * the strolling pace with its corner dwell, which is the one to look at rather than measure. */
#ifndef PACE_PERFORMANCE
#define PACE_PERFORMANCE 1
#endif
#if PACE_PERFORMANCE
#define WALK_TENTHS_PER_CELL  2u
#else
#define WALK_TENTHS_PER_CELL  16u
#endif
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
#if PACE_PERFORMANCE
/* ONE TENTH, NOT NONE. At zero the wait condition is unsigned "< 0", permanently false, and the
 * whole pause branch including its early return is removed by the preprocessor — which changes the
 * shape of walker_frame rather than just its timing. A single tenth is imperceptible at this pace
 * and keeps the code path the walking pace uses. */
#define PAUSE_TENTHS          1u
#else
#define PAUSE_TENTHS          18u    /* 1.8 s to consider what is down there */
#endif
/* NO VISIT COUNT. The old walker steered toward the least-visited neighbour and needed a byte per
 * cell for it; this one chooses by chance at corners, so those 256 bytes of XRAM went to the
 * column description instead — which is where the picture now comes from. */
static __xdata uint8_t pausing, last_turn_was_left;
static __xdata uint16_t pause_started_field;

static uint8_t cell_open(int8_t x, int8_t y){ return (uint8_t)!map_wall(x, y); }
static uint8_t open_in(uint8_t facing_dir)
{
    return cell_open((int8_t)(viewer_x + FACING_DX[facing_dir]), (int8_t)(viewer_y + FACING_DY[facing_dir]));
}
/* is direction d open from the cell one step ahead in `from`? */
static uint8_t open_beyond(uint8_t from, uint8_t d)
{
    __xdata int8_t ax = (int8_t)(viewer_x + FACING_DX[from]), ay = (int8_t)(viewer_y + FACING_DY[from]);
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
 * WHAT THE HOOK SEES is a placement record per sprite — where on screen, which image — and nothing
 * else. Main writes the NEXT record; the field-end hook copies it over the live one, so a field is
 * never drawn from a half-updated sprite. */
/* READ BY THE INTERRUPT IN THIS ORDER, byte by byte through one pointer: active, top, height,
 * left, then the address of the image's first row descriptor (low byte first — SDCC's byte order
 * for a 16-bit value, and what the assembly expects). */
typedef struct {
    uint8_t  active, top, height, left;
    uint8_t  desc_lo, desc_hi;
} sprite_place_t;
#define SPRITE_SLOTS      2u             /* [0] is the farther of the two: drawn first */
static __xdata sprite_place_t sprite_next[SPRITE_SLOTS], sprite_live[SPRITE_SLOTS];
static volatile __xdata uint8_t sprite_pending;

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
static uint8_t depth_in_view(int8_t x, int8_t y)
{
    __xdata uint8_t d;
    __xdata int8_t px = viewer_x, py = viewer_y;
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
static void place_sprite(sprite_place_t *place, uint8_t depth, uint8_t image_index)
{
    __code const sprite_image_t *img;
    __code const geom_quad_t *slot;
    __xdata uint8_t idx;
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
    sprite_pending = 1u;
}

/* ================================================================== the description
 * A per-row list of span events, (first column, last column exclusive, shade), in two banks: the
 * main loop fills one while the interrupt draws from the other, and they swap only at a field end.
 * Events are emitted in row order, so a bucket index is just where each row's events begin. */
/* 352, not the 448 this was once set to and not the 400 before that. The measured worst case over
 * every open cell, facing, manoeuvre and frame is 273, so 352 carries a 29 % margin. */
/* 288 IN THIS COLOUR COPY: the 64 events given up (384 bytes over the two banks) are part of what
 * pays for the three colour output lines. The measured worst case above is unchanged at 273, so
 * the margin is 5 %, and events_dropped still reports any list that reaches the ceiling. */
#define EVENT_MAX        288u
#define EVENT_BYTES      3u
#define EVENT_ROWS       (TV_PICTURE_LINES + 1u)
#define BANK_COUNT       2u

#define XRAM_EVENT_FIRST (TV_XRAM_APP_BASE)
#define XRAM_EVENTS      (XRAM_EVENT_FIRST + EVENT_ROWS * 2u * BANK_COUNT)
#define XRAM_ROW0        (XRAM_EVENTS + EVENT_MAX * EVENT_BYTES * BANK_COUNT)
#define XRAM_APP_END     (XRAM_ROW0 + TV_COLUMNS * BANK_COUNT)
/* STATE THAT SURVIVES A RESET. Absolutely placed and outside every segment the C start-up clears,
 * so a watchdog reset does not erase it. Guarded by a signature, because the contents of XRAM after
 * a fresh flash are whatever was there before. clocktest does the same thing for the same reason. */
#define XRAM_SURVIVOR    XRAM_APP_END
#define SURVIVOR_BYTES   6u
#define XRAM_APP_TOP     (XRAM_SURVIVOR + SURVIVOR_BYTES)
_Static_assert((XRAM_EVENT_FIRST & 1u) == 0u, "the event index must start even: event_put_asm steps DPL back by one");
#ifdef CH559_SDCC_XRAM_LOC
_Static_assert(XRAM_APP_TOP <= CH559_SDCC_XRAM_LOC, "the description runs into SDCC's region");
#endif

#define SURVIVOR_SIGNATURE 0x5A7Bu
typedef struct { uint16_t signature; uint16_t hangs; uint16_t boots; } survivor_t;
__xdata __at (XRAM_SURVIVOR) survivor_t survivor;
_Static_assert(sizeof(survivor_t) <= SURVIVOR_BYTES, "the survivor block does not fit its slot");

__xdata __at (XRAM_EVENT_FIRST) uint16_t event_first_bank[BANK_COUNT][EVENT_ROWS];
__xdata __at (XRAM_EVENTS)      uint8_t  event_bank[BANK_COUNT][EVENT_MAX * EVENT_BYTES];
/* the complete image of row 0, per bank: the blanking primes both buffers from it, because there
 * is no previous row for row 0 to be a difference from */
__xdata __at (XRAM_ROW0)        uint8_t  row0_bank[BANK_COUNT][TV_COLUMNS];

/* which bank the interrupt draws from (and so which the main loop may write) */
static volatile __xdata uint8_t draw_bank, build_pending;
static __xdata uint16_t *__xdata draw_first;
static __xdata uint8_t  *__xdata draw_event, *__xdata draw_row0;

/* building: a row image and the previous one, diffed */
/* STACK HIGH-WATER. The stack is what is left of internal RAM above everything else, and nothing
 * on this part faults when it runs off the end — it simply writes over the variables below it and
 * the program carries on wrongly. The area above the stack pointer is painted at boot, before any
 * interrupt is enabled, and the highest byte still carrying the paint says how deep the deepest
 * call chain plus the interrupts that landed on top of it ever got. */
#define STACK_PAINT  0xA5u
static __xdata uint8_t stack_base, stack_peak;
static __xdata uint16_t event_count, events_dropped;
/* DIAGNOSTIC: how many runs the fill rejects as out of range. Each one was a correct event when
 * event_put wrote it, so a non-zero count is the stream being corrupted between build and fill.
 * Saturates at 99 so two digits can show it. */
static __xdata uint8_t fill_rejects;

static void set_draw_pointers(void)
{
    draw_first = event_first_bank[draw_bank];
    draw_event = event_bank[draw_bank];
    draw_row0  = row0_bank[draw_bank];
}

/* ============================ THE EVENTS, BY COUNTING SORT ============================
 * WHAT THIS REPLACED, AND WHY. The old build made a 160-byte image of every row, diffed it against
 * the previous row, and then copied one over the other: three full-width passes per row, 96,000
 * byte operations a frame, to discover that two or three columns had changed. Measured from the
 * generated code it was 82 % of the frame -- and the copy alone, pure bookkeeping, was a third.
 *
 * NOTHING NEEDS TO BE SCANNED. A column's whole life is (top, bottom, shade): it turns on at its
 * top row and off at its bottom row and does nothing in between. So the events ARE the column
 * description, read sideways — and columns with the same top, bottom and shade are one run, which
 * is most of a flat wall face. Walk the columns once to count how many events land on each row,
 * prefix-sum that into the row index, and walk them again to place each one. About 900 operations
 * instead of 96,000.
 *
 * THE CURSOR IS THE INDEX ITSELF. The prefix sum leaves each row's END offset in event_first, and
 * the fill pass DECREMENTS it as it places; when the pass finishes, every entry has walked back to
 * its own row's START. That is the whole counting sort with no second array — which matters here,
 * because the 402 bytes a separate cursor would need are 402 bytes this part has not got.
 * Placing in DESCENDING column order is what makes the decrementing cursor leave each row's runs
 * in ascending column order.
 *
 * OVERLAYS GO IN THE SAME BUCKETS, and each one writes the value that belongs on the row it turns
 * OFF at — black, or the wall behind it — rather than assuming black. That makes every event
 * self-contained, so a star sitting one row above a wall top cannot blank the wall as it leaves.
 */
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

/* what a column shows on `row` from the WALLS alone — what an overlay must restore when it ends */
static uint8_t wall_at_row(uint8_t c, uint8_t row)
{
    return (row >= col_top(c) && row < col_bot(c)) ? col_shade(c) : 0u;
}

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

/* every event this frame will contain, handed one at a time to `sink`. Walking the columns
 * DESCENDING is what the decrementing cursor needs; a run is a maximal group of columns sharing
 * top, bottom and shade. Row 0 has no ON event: the blanking primes both line buffers from it. */
#define EVENT_SINK_COUNT  0u
#define EVENT_SINK_PLACE  1u
static __xdata uint8_t sink_mode, sink_bank, ev_c, ev_run_last, ev_row;
static __xdata uint16_t ev_slot;
static __xdata uint8_t *__xdata sink_base;        /* the bank's byte array, resolved once per pass */
static __xdata uint8_t *__xdata sink_row;         /* and the row cursor, so no index is recomputed */
static __xdata uint16_t *__xdata sink_first;      /* ...and the bank's row index, for the same reason */

/* NO MULTIPLY IN HERE. `slot * EVENT_BYTES` and `event_bank[bank]` were two 16-bit multiplies that
 * SDCC sent to __mulint — eight calls to a library helper, per event, twice a frame, and the helper
 * is one of the non-reentrant ones the interrupt is forbidden to touch. Three is a shift and an
 * add, and the bank's base is resolved once per pass. */
/* IN ASSEMBLY: it runs once per event per pass, ~550 times a frame. The row's 16-bit cursor is
 * read, tested for zero, decremented and written back through one pointer; the slot times three is
 * two shifted adds; the three bytes are written through INC DPTR. The low byte of the cursor sits
 * at an odd address (the index array starts even), so stepping DPL back by one cannot borrow. */
static __data uint8_t ep_row, ep_first, ep_last, ep_shade, ep_base_lo, ep_base_hi, ep_first_lo, ep_first_hi, ep_mode;
static void event_put_asm(void)
{
    __asm__("mov  a,_ep_row\n"
            "clr  c\n"
            "rlc  a\n"                         /* row * 2 with the CARRY KEPT: rows 128..199 have a */
            "mov  r2,a\n"                      /* ninth bit, and an 8-bit doubling threw it away — */
            "clr  a\n"                         /* every event on the lower half of the screen then */
            "rlc  a\n"                         /* worked on the cursor of row - 128, corrupting the */
            "mov  r3,a\n"                      /* index the interrupt trusts for fill addresses */
            "mov  a,r2\n"
            "add  a,_ep_first_lo\n"
            "mov  dpl,a\n"
            "mov  a,r3\n"
            "addc a,_ep_first_hi\n"
            "mov  dph,a\n"
            "mov  a,_ep_mode\n"
            "jnz  41$\n"
            "movx a,@dptr\n"                   /* COUNT: cursor++ */
            "add  a,#1\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "addc a,#0\n"
            "movx @dptr,a\n"
            "sjmp 49$\n"
            "41$:\n"
            "movx a,@dptr\n"                   /* PLACE: read the cursor */
            "mov  r2,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  r3,a\n"
            "orl  a,r2\n"
            "jz   49$\n"                       /* nothing left for this row: dropped */
            "mov  a,r2\n"
            "clr  c\n"
            "subb a,#1\n"                      /* cursor-- */
            "mov  r2,a\n"
            "mov  a,r3\n"
            "subb a,#0\n"
            "mov  r3,a\n"
            "movx @dptr,a\n"                   /* high byte back */
            "dec  dpl\n"
            "mov  a,r2\n"
            "movx @dptr,a\n"                   /* low byte back */
            "mov  a,r2\n"                      /* slot * 3 = slot*2 + slot, 16-bit, into r4:r5 */
            "add  a,r2\n"
            "mov  r4,a\n"
            "mov  a,r3\n"
            "addc a,r3\n"
            "mov  r5,a\n"
            "mov  a,r4\n"
            "add  a,r2\n"
            "mov  r4,a\n"
            "mov  a,r5\n"
            "addc a,r3\n"
            "mov  r5,a\n"
            "mov  a,r4\n"                      /* DPTR = base + slot*3 */
            "add  a,_ep_base_lo\n"
            "mov  dpl,a\n"
            "mov  a,r5\n"
            "addc a,_ep_base_hi\n"
            "mov  dph,a\n"
            "mov  a,_ep_first\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "mov  a,_ep_last\n"
            "movx @dptr,a\n"
            "inc  dptr\n"
            "mov  a,_ep_shade\n"
            "movx @dptr,a\n"
            "49$:\n");
}
/* THE RUN IS VALIDATED HERE, NOT IN THE FILL. The fill is handed a LENGTH, and a length has no
 * self-limit: an inverted or over-wide run becomes a fill of ~250 bytes that walks out of the
 * picture. Rejecting it here costs one comparison per event per frame; rejecting it in the fill
 * cost seven instructions per event per PASS, in the interrupt, and every row is filled twice a
 * frame — once as the catch-up row and once as its own. Both passes of the build see the same
 * arguments, so they still agree about how many events a row has. */
static void event_put(uint8_t row, uint8_t first, uint8_t last, uint8_t shade)
{
    if(row == 0u || row >= TV_PICTURE_LINES) return;
    if(last <= first || last > TV_COLUMNS) return;
    /* THE CEILING BELONGS HERE, WHERE BOTH PASSES SEE IT. Capping the prefix sum instead breaks
     * the invariant the place pass relies on: its cursor walks DOWN from the row's end offset and
     * stops only at absolute zero, because normally the count pass guaranteed it would run out
     * exactly at the row's start. A ceiling applied after counting shrinks the row's span without
     * telling the count, so the row places more events than it owns, the cursor runs on into the
     * rows below and overwrites their events, and the fill reads runs belonging to other rows.
     * Rejecting here means both passes accept the same first EVENT_MAX events, in the same order,
     * and every cursor lands where it should. */
    if(event_count >= EVENT_MAX){ events_dropped++; return; }
    event_count++;
    ep_row = row; ep_first = first; ep_last = last; ep_shade = shade;
    event_put_asm();
}

/* WHICH ROWS CAN CARRY AN OVERLAY — a bit per row, set once per frame. overlay_runs is 431
 * instructions and was being called for all 199 rows in both passes; fewer than forty rows can
 * ever have anything on them (the digits, the compass, the stars, and the row after each, where
 * they turn off). */
#define OVERLAY_ROW_BYTES  ((TV_PICTURE_LINES + 8u) / 8u)
static __xdata uint8_t overlay_row_bit[OVERLAY_ROW_BYTES];
static __xdata uint8_t orm_i, orm_r;
static void overlay_row_set(uint8_t r){ if(r < TV_PICTURE_LINES) overlay_row_bit[r >> 3] |= (uint8_t)(1u << (r & 7u)); }
static void overlay_rows_mark(void)
{
    for(orm_i = 0; orm_i < OVERLAY_ROW_BYTES; orm_i++) overlay_row_bit[orm_i] = 0u;
    for(orm_r = DIGIT_ROW; orm_r <= DIGIT_ROW + DIGIT_H; orm_r++) overlay_row_set(orm_r);
    for(orm_r = COMPASS_ROW; orm_r <= COMPASS_ROW + COMPASS_H; orm_r++) overlay_row_set(orm_r);
    for(orm_i = 0; orm_i < star_visible; orm_i++){ overlay_row_set(star_vrow[orm_i]); overlay_row_set((uint8_t)(star_vrow[orm_i] + 1u)); }
}
#define overlay_row_possible(r)  (overlay_row_bit[(r) >> 3] & (uint8_t)(1u << ((r) & 7u)))

static void walk_events(void)
{
    /* OVERLAYS FIRST. The cursor counts DOWN, so whatever is placed first lands at the highest
     * index in its row and is therefore applied LAST — on top of the walls, which is where a
     * compass and a star belong. */
    for(ev_row = 1u; ev_row < TV_PICTURE_LINES; ev_row++){
        if(!overlay_row_possible(ev_row)) continue;
        overlay_runs(ev_row);
        for(ev_c = 0; ev_c < ov_count; ev_c++)
            event_put(ev_row, ov_first[ev_c], ov_last[ev_c], ov_shade[ev_c]);
        /* and the row each overlay run ENDS on, restoring whatever the walls put there */
        overlay_runs((uint8_t)(ev_row - 1u));
        for(ev_c = 0; ev_c < ov_count; ev_c++)
            event_put(ev_row, ov_first[ev_c], ov_last[ev_c], wall_at_row(ov_first[ev_c], ev_row));
    }
    /* the walls: one pair of events per run of columns sharing top, bottom and shade */
    ev_c = TV_COLUMNS;
    while(ev_c-- > 0u){
        ev_run_last = (uint8_t)(ev_c + 1u);
        while(ev_c > 0u && col_top(ev_c - 1u) == col_top(ev_c)
              && col_bot(ev_c - 1u) == col_bot(ev_c) && col_shade(ev_c - 1u) == col_shade(ev_c)) ev_c--;
        if(col_top(ev_c) < TV_PICTURE_LINES && col_bot(ev_c) > col_top(ev_c)){
            event_put(col_top(ev_c), ev_c, ev_run_last, col_shade(ev_c));
            event_put(col_bot(ev_c), ev_c, ev_run_last, 0u);
        }
        if(ev_c == 0u) break;
    }
}

static void stack_paint(void)
{
    __asm__("mov  a,sp\n"
            "mov  dptr,#_stack_base\n"
            "movx @dptr,a\n"
            "mov  r0,sp\n"
            "inc  r0\n"
            "1$:\n"
            "mov  a,r0\n"
            "jz   2$\n"                       /* wrapped past 0xFF: the top is painted */
            "mov  @r0,#0xA5\n"
            "inc  r0\n"
            "sjmp 1$\n"
            "2$:\n");
}
static void stack_check(void)
{
    __asm__("mov  dptr,#_stack_base\n"
            "movx a,@dptr\n"
            "mov  r1,a\n"                     /* r1 = where the stack started */
            "mov  r0,a\n"
            "inc  r0\n"
            "3$:\n"
            "mov  a,r0\n"
            "jz   4$\n"                       /* reached the top: all of it has been used */
            "mov  a,@r0\n"
            "cjne a,#0xA5,5$\n"               /* overwritten: the stack reached here */
            "sjmp 4$\n"                       /* still painted: this is the high-water mark */
            "5$:\n"
            "inc  r0\n"
            "sjmp 3$\n"
            "4$:\n"
            "mov  a,r0\n"
            "clr  c\n"
            "subb a,r1\n"
            "mov  dptr,#_stack_peak\n"
            "movx @dptr,a\n");
}

static void build_description(void)
{
    __xdata uint8_t bank = (uint8_t)(draw_bank ^ 1u), c;
    __xdata uint16_t row, started = tv_fields, late_before = tv_late_lines, running;
    build_columns();
    build_stars();                      /* after the columns: a star behind a wall is dropped here */
    sink_bank = bank;
    events_dropped = 0;

    /* row 0 is the image the blanking primes both line buffers from, so it is built directly and
     * carries no events. It is the only full-width pass left in the frame. */
    for(c = 0; c < TV_COLUMNS; c++) row0_bank[bank][c] = wall_at_row(c, 0u);

    /* PASS 1: how many events land on each row */
    for(row = 0; row <= TV_PICTURE_LINES; row++) event_first_bank[bank][row] = 0u;
    sink_mode = EVENT_SINK_COUNT; event_count = 0; events_dropped = 0;
    sink_base = event_bank[bank]; sink_first = event_first_bank[bank];
    ep_mode = EVENT_SINK_COUNT;
    ep_base_lo = (uint8_t)(uint16_t)sink_base; ep_base_hi = (uint8_t)((uint16_t)sink_base >> 8);
    ep_first_lo = (uint8_t)(uint16_t)sink_first; ep_first_hi = (uint8_t)((uint16_t)sink_first >> 8);
    overlay_rows_mark();
    walk_events();

    /* PREFIX SUM to each row's END offset, which the fill pass then walks back down to its start */
    running = 0;
    for(row = 0; row < TV_PICTURE_LINES; row++){
        running = (uint16_t)(running + event_first_bank[bank][row]);
        if(running > EVENT_MAX) running = EVENT_MAX;          /* the ceiling, not a silent overrun */
        event_first_bank[bank][row] = running;
    }
    event_first_bank[bank][TV_PICTURE_LINES] = running;

    /* PASS 2: place them. Each row's cursor decrements to its own start. */
    sink_mode = EVENT_SINK_PLACE; ep_mode = EVENT_SINK_PLACE;
    sink_base = event_bank[bank]; sink_first = event_first_bank[bank];
    event_count = 0;                      /* the same ceiling, reached at the same event */
    walk_events();
    event_first_bank[bank][TV_PICTURE_LINES] = running;

    build_pending = 1u;                                     /* published at the next field end */

    /* the instruments for the NEXT build's picture: how long this one took, and how many lines
     * the producer missed since the last one */
    /* LATCHED TO THE WORST SEEN, not this build's count. Read per build the number changes every
     * build and is unreadable on the screen; as a peak it stands still and answers the only
     * question worth asking of it — how far behind the producer has ever fallen. */
    late_before = (uint16_t)(tv_late_lines - late_before);
    (void)late_before;
    /* DIAGNOSTIC: the right instrument shows events dropped this build, not the peak late line.
     * A non-zero reading means EVENT_MAX was reached and the tail of the list was refused —
     * which is what missing segments and flickering digits look like. */
    stack_check();
    instrument_late_lines = stack_peak;   /* DIAGNOSTIC: deepest stack use, in bytes */
    /* PICTURES PER SECOND, counted rather than derived. The nominal rate is known from
     * FRAME_FIELDS, but what is worth showing is what the device achieves, which falls below
     * nominal as soon as a build outlasts its slot. Counted here, where a build has just finished,
     * and latched once a second against tv_fields — the only clock this program has, and an exact
     * one. The mark advances by a whole second rather than being reset to now, so a late build
     * does not shorten the next window. */
    if(fps_builds < 255u) fps_builds++;
    if((uint16_t)(tv_fields - fps_mark) >= tv_fields_per_second){
        fps_mark = (uint16_t)(fps_mark + tv_fields_per_second);
        instrument_build_fields = survivor.hangs;   /* DIAGNOSTIC: was pictures per second */
        fps_builds = 0u;
    }
    instrument_update();
}

/* ================================================================== the hooks
 * All three run in the producer interrupt: no multiply, divide or modulo, no locals in the call
 * tree (SDCC overlays them across the interrupt), and one scanline of budget.
 *
 * EVERYTHING THE HOOK TOUCHES PER BYTE IS __data, NOT __xdata. The first version kept its scratch
 * in external RAM, so every variable use was a MOV DPTR plus a MOVX — and its event indexing was a
 * 16-bit multiply by three that SDCC turned into a call to __mulint, a library helper that is not
 * reentrant and that the main loop was using at the same time. The picture tore continuously.
 * Internal RAM is direct-addressed at two clocks; the fills below are assembly. */
#define PRIME_COLUMNS_PER_LINE   16u
/* ONLY WHAT THE ASSEMBLY READS PER EVENT OR PER PIXEL IS DIRECT. Direct internal RAM is 128
 * bytes and every one of them is spoken for; anything touched once per call sits in XRAM (a MOVX
 * each, immaterial) or in idata, which the assembly loads through R0 at entry. */
static __xdata uint8_t hook_end, hook_column, hook_shade;
static __data uint8_t hook_parity, hook_same_parity;
/* IN XRAM, NOT INTERNAL RAM. Internal RAM is 128 direct bytes and it is full; what has to stay
 * there is what the assembly below addresses directly (the blit_* pair of pointers and the count)
 * and the shade table it indexes through R0. These are touched once per call, not once per pixel,
 * so an extra MOVX each costs nothing worth measuring. */
static __xdata uint16_t hook_index, hook_stop, hook_row;
static __xdata uint8_t *__xdata hook_buffer;
static __xdata uint8_t *__xdata hook_even, *__xdata hook_odd;
/* THE SHADOW: the static picture's current row, kept alongside the buffer so a sprite's trailing
 * edge can be restored to what is really behind it. Advanced only on the "current row" call — the
 * one whose row parity matches the buffer's — so that both buffers see it at the row they are
 * asking about: at line r buffer (r & 1) asks for rows r-1 and r; the shadow is at r-1 from the
 * previous line, and moves to r during the second call. */
static __xdata uint8_t shadow_row[TV_COLUMNS];

/* THE FILL, in assembly: `fill_count` bytes of `fill_byte` from the XRAM address in fill_lo/hi.
 * Only A and DPTR are used — both saved by every SDCC interrupt prologue — and the counter is a
 * direct byte so no register bank is touched. Per byte: MOVX 1 + INC DPTR 1 + DJNZ direct. */


static __xdata sprite_place_t *__data sp;
/* NO PARAMETERS ON ANYTHING BELOW tv_picture_row. SDCC overlays a leaf function's parameters and
 * locals with those of other leaf functions, and it does not know the interrupt exists: a leaf
 * called from here would share storage with whatever leaf main() was inside when the interrupt
 * fired. So the hook's helpers take their inputs from these file-scope variables instead. */
static __xdata uint8_t restore_first, restore_last;
static __xdata uint8_t sprite_column;
/* THE ROW'S SHADE BYTES, IN INTERNAL RAM. The sprite loop looked each pixel's shade up in
 * tv_shade_byte, which is XRAM: a MOVX and an address computation per pixel, thirty-odd pixels a
 * row, four calls a line. Internal RAM is addressed directly, so the same lookup is one move.
 * Thirteen bytes, refilled once per line rather than per pixel. */
static __idata uint8_t shade_lut[2u * TV_SHADE_COUNT];    /* [parity][shade]: filled ONCE at boot */
static __idata uint8_t lut_base;                            /* &shade_lut[parity * TV_SHADE_COUNT] */
static void shade_lut_fill(void)
{
    __xdata uint8_t i;
    for(i = 0; i < TV_SHADE_COUNT; i++){
        shade_lut[i] = tv_shade_byte[i][0];
        shade_lut[TV_SHADE_COUNT + i] = tv_shade_byte[i][1];
    }
}

/* THE ONE-BYTE WRITE, AND HOW THE SECOND POINTER IS SELECTED. Opcode 0xA5 is "MOVX @DPTR1,A then
 * INC DPTR1" in one clock (WCH's CH55X instruction document), and core/tv.c has used it for the
 * DMA ring copy since long before this app. What does NOT work is selecting DPTR1 with INC/DEC on
 * XBUS_AUX, as WCH's own example does: three of that register's bits are read-only status, and
 * with INC/DEC the selection never took — every picture write, 0xA5 or plain MOVX, went to the
 * wrong pointer and the screen stayed black with sync intact, row 0 primed grey or not. Measured
 * on the television, two builds. core/tv.c's idiom, ORL to set DPS and ANL to clear it, is what
 * every toggle here uses now — written as #0x01 / #0xFE because the string form of inline
 * assembly is not preprocessed, so the C name DPS (core/CH559.h, XBUS_AUX bit 0) cannot be used
 * inside it. The long-form write stays behind the switch for re-testing. */
#ifndef USE_A5_WRITE
#define USE_A5_WRITE 1
#endif
#if USE_A5_WRITE
#define WRITE_DPTR1 ".db  0xa5\n"
#else
#define WRITE_DPTR1 "orl  _XBUS_AUX,#0x01\nmovx @dptr,a\ninc  dptr\nanl  _XBUS_AUX,#0xFE\n"
#endif

/* ============================== THE BLITTERS, IN ASSEMBLY ==============================
 * THE PIXEL LOOP WAS 49 INSTRUCTIONS AND MOST OF THEM WERE ADDRESS ARITHMETIC. SDCC rebuilt the
 * 16-bit destination from hook_buffer + tv_picture_start_byte + run_start + column on EVERY pixel:
 * four adds with carry, before it had fetched anything. At about thirty pixels a row and four
 * calls a line that came to roughly six thousand clocks against a PAL line's three thousand six
 * hundred, so the producer could not finish before the DMA wanted the next line — which is what
 * was making the picture jump.
 *
 * WHAT THE HARDWARE OFFERS, AND WHY BOTH POINTERS ARE NEEDED. Each pixel reads a source byte and
 * writes a destination byte, in different address spaces or at least different places, so a single
 * DPTR has to be reloaded twice per pixel. The CH559 has TWO data pointers, selected by DPS
 * (XBUS_AUX bit 0), and one undocumented instruction — opcode 0xA5, which the datasheet mentions
 * only as an "XRAM data fast copy instruction" and WCH's instruction table defines as
 * MOVX @DPTR1,A followed by INC DPTR1, in ONE clock. So DPTR0 walks the source and is advanced by
 * INC DPTR, and DPTR1 walks the destination and is advanced by the write itself. Neither pointer
 * is ever reloaded inside the loop, and the assembler has no mnemonic for 0xA5, so it is emitted
 * as a byte.
 *
 * THE SHADE TABLE IS IN INTERNAL RAM for the same reason: a shade index becomes a byte in one MOV
 * through R0, rather than an indexed read of XRAM.
 *
 * ON INTERRUPTS AND DPS: the scanout interrupt may fire inside these loops, and SDCC saves and
 * restores DPL/DPH around it — which saves whichever pointer DPS currently selects, and restores
 * the same one. The save is therefore symmetric whatever DPS holds, and DPS is left at 0 for the
 * whole loop in any case.
 */
static __idata uint8_t blit_count, blit_src[2], blit_dst[2];   /* [0] low byte, [1] high byte */

/* flash -> shade table -> line buffer: the sprite pixels */
static void blit_code_run(void)
{
    __asm__("mov  r0,#_blit_count\n"
            "mov  a,@r0\n"
            "jz   2$\n"
            "mov  r7,a\n"
            "orl  _XBUS_AUX,#0x01\n"                 /* DPS = 1: point the second pointer at the buffer */
            "mov  r0,#_blit_dst\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "anl  _XBUS_AUX,#0xFE\n"                 /* DPS = 0: the first pointer walks the sprite */
            "mov  r0,#_blit_src\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "mov  r0,#_lut_base\n"
            "mov  a,@r0\n"
            "mov  r1,a\n"                      /* R1 = this parity's shade table */
            "1$:\n"
            "clr  a\n"
            "movc a,@a+dptr\n"                 /* the shade index, from flash */
            "inc  dptr\n"
            "add  a,r1\n"
            "mov  r0,a\n"
            "mov  a,@r0\n"                     /* its byte for this row's parity, internal RAM */
            WRITE_DPTR1                      /* MOVX @DPTR1,A and INC DPTR1, one clock */
            "djnz r7,1$\n"
            "2$:\n");
}

/* XRAM -> shade table -> line buffer: restoring what a sprite uncovered */
static void blit_shadow_run(void)
{
    __asm__("mov  r0,#_blit_count\n"
            "mov  a,@r0\n"
            "jz   4$\n"
            "mov  r7,a\n"
            "orl  _XBUS_AUX,#0x01\n"
            "mov  r0,#_blit_dst\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  r0,#_blit_src\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "mov  r0,#_lut_base\n"
            "mov  a,@r0\n"
            "mov  r1,a\n"
            "3$:\n"
            "movx a,@dptr\n"                   /* the shade index, from the shadow row */
            "inc  dptr\n"
            "add  a,r1\n"
            "mov  r0,a\n"
            "mov  a,@r0\n"
            WRITE_DPTR1
            "djnz r7,3$\n"
            "4$:\n");
}

/* restore columns [restore_first, restore_last) of the buffer from the shadow */
static __xdata uint16_t blit_addr;
static void restore_from_shadow(void)
{
    if(restore_last <= restore_first) return;
    blit_count  = (uint8_t)(restore_last - restore_first);
    blit_addr   = (uint16_t)shadow_row + restore_first;
    blit_src[0] = (uint8_t)blit_addr; blit_src[1] = (uint8_t)(blit_addr >> 8);
    blit_addr   = (uint16_t)hook_buffer + tv_picture_start_byte + restore_first;
    blit_dst[0] = (uint8_t)blit_addr; blit_dst[1] = (uint8_t)(blit_addr >> 8);
    blit_shadow_run();
}

/* ============================== THE SPRITE OVERLAY, IN ASSEMBLY ==============================
 * The C version was 411 instructions per call, four calls a line on a sprite row: two 16-bit table
 * lookups in flash to find the row, two more for the run, all of it re-deriving addresses. Now the
 * placement is read once through a pointer, the row's descriptor — start, length, and the ADDRESS
 * of its shade bytes, resolved by the linker — is four MOVCs at desc + rel * 4, and the run is
 * blitted with the same DPTR0/DPTR1/0xA5 loop as before. What remains in C is the interval logic
 * for restoring the previous row's overhang, which runs at most twice and is only compares.
 *
 * Outputs, in idata: ov_state 0 = nothing on this row; 1 = handled. cur_first/cur_len describe
 * this row's run (len 0 below the last row); prev_first/prev_len the previous row's (len 0 on the
 * first). */
static __idata uint8_t ov_row, ov_state, cur_first, cur_len, prev_first, prev_len, ov_desc[2], ov_left;

static void overlay_fetch_and_blit(void)
{
    __asm__("mov  r0,#_ov_state\n"
            "mov  @r0,#0\n"
            "mov  dpl,_sp\n"                   /* the placement, through its pointer */
            "mov  dph,(_sp + 1)\n"
            "movx a,@dptr\n"                   /* active? */
            "jz   59$\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  r2,a\n"                      /* r2 = top */
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  r3,a\n"                      /* r3 = height */
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  r4,a\n"                      /* r4 = left */
            "mov  r0,#_ov_left\n"
            "mov  @r0,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"
            "mov  r0,#_ov_desc\n"
            "mov  @r0,a\n"                     /* the descriptor address, low then high */
            "inc  dptr\n"
            "movx a,@dptr\n"
            "inc  r0\n"
            "mov  @r0,a\n"
            /* rel = row - top; below the top, or more than one row past the bottom: nothing */
            "mov  r0,#_ov_row\n"
            "mov  a,@r0\n"
            "clr  c\n"
            "subb a,r2\n"
            "jc   59$\n"
            "mov  r5,a\n"                      /* r5 = rel */
            "mov  a,r3\n"
            "clr  c\n"
            "subb a,r5\n"                      /* height - rel: borrow means rel > height */
            "jc   59$\n"
            "sjmp 60$\n"
            "59$:\n"                           /* a trampoline: the exit is out of short-branch reach */
            "ljmp 69$\n"
            "60$:\n"
            "mov  r0,#_ov_state\n"
            "mov  @r0,#1\n"
            "mov  r0,#_cur_len\n"              /* default: no run on this row (rel == height) */
            "mov  @r0,#0\n"
            "mov  r0,#_prev_len\n"
            "mov  @r0,#0\n"
            "jz   62$\n"                       /* a == 0: rel == height, the row after the last */
            /* THIS ROW'S RUN: DPTR = desc + rel * 4 */
            "mov  a,r5\n"
            "mov  b,#4\n"
            "mul  ab\n"
            "mov  r0,#_ov_desc\n"
            "add  a,@r0\n"
            "mov  dpl,a\n"
            "inc  r0\n"
            "mov  a,b\n"
            "addc a,@r0\n"
            "mov  dph,a\n"
            "clr  a\n"
            "movc a,@a+dptr\n"                 /* start within the image */
            "add  a,r4\n"                      /* + left = first column on screen */
            "mov  r6,a\n"
            "mov  r0,#_cur_first\n"
            "mov  @r0,a\n"
            "inc  dptr\n"
            "clr  a\n"
            "movc a,@a+dptr\n"                 /* length */
            "mov  r7,a\n"
            "mov  r0,#_cur_len\n"
            "mov  @r0,a\n"
            "inc  dptr\n"
            "clr  a\n"
            "movc a,@a+dptr\n"                 /* source address, low */
            "push acc\n"
            "inc  dptr\n"
            "clr  a\n"
            "movc a,@a+dptr\n"                 /* source address, high */
            "mov  b,a\n"
            /* DPTR1 = buffer + first */
            "orl  _XBUS_AUX,#0x01\n"
            "mov  r0,#_dst_ptr\n"
            "mov  a,r6\n"
            "add  a,@r0\n"
            "mov  dpl,a\n"
            "inc  r0\n"
            "clr  a\n"
            "addc a,@r0\n"
            "mov  dph,a\n"
            "anl  _XBUS_AUX,#0xFE\n"
            /* DPTR0 = the shade bytes; R1 = the shade table */
            "mov  dph,b\n"
            "pop  dpl\n"
            "mov  r0,#_lut_base\n"
            "mov  a,@r0\n"
            "mov  r1,a\n"
            "mov  a,r7\n"
            "jz   62$\n"
            "61$:\n"
            "clr  a\n"
            "movc a,@a+dptr\n"
            "inc  dptr\n"
            "add  a,r1\n"
            "mov  r0,a\n"
            "mov  a,@r0\n"
            WRITE_DPTR1
            "djnz r7,61$\n"
            "62$:\n"
            /* THE PREVIOUS ROW'S RUN, for the restore: descriptor at desc + (rel - 1) * 4 */
            "mov  a,r5\n"
            "jz   69$\n"                       /* the first row has no previous */
            "dec  a\n"
            "mov  b,#4\n"
            "mul  ab\n"
            "mov  r0,#_ov_desc\n"
            "add  a,@r0\n"
            "mov  dpl,a\n"
            "inc  r0\n"
            "mov  a,b\n"
            "addc a,@r0\n"
            "mov  dph,a\n"
            "clr  a\n"
            "movc a,@a+dptr\n"
            "add  a,r4\n"
            "mov  r0,#_prev_first\n"
            "mov  @r0,a\n"
            "inc  dptr\n"
            "clr  a\n"
            "movc a,@a+dptr\n"
            "mov  r0,#_prev_len\n"
            "mov  @r0,a\n"
            "69$:\n");
}

/* the restore: whatever the previous row's run covered that this row's does not, put back from
 * the shadow. Compares only; the byte loop is blit_shadow_run. */
static __xdata uint8_t prev_end, cur_end;
static void overlay_sprite(void)
{
    overlay_fetch_and_blit();
    if(!ov_state || prev_len == 0u) return;
    prev_end = (uint8_t)(prev_first + prev_len);
    if(cur_len == 0u){
        restore_first = prev_first; restore_last = prev_end;
        restore_from_shadow();
        return;
    }
    cur_end = (uint8_t)(cur_first + cur_len);
    if(prev_first < cur_first){                              /* the previous run stuck out on the left */
        restore_first = prev_first;
        restore_last = cur_first < prev_end ? cur_first : prev_end;
        restore_from_shadow();
    }
    if(prev_end > cur_end){                                  /* ...or on the right */
        restore_first = cur_end > prev_first ? cur_end : prev_first;
        restore_last = prev_end;
        restore_from_shadow();
    }
}

/* ============================== PRIMING ROW 0, IN ASSEMBLY ==============================
 * Row 0 goes into three places — the shadow, the even buffer and the odd buffer — from draw_row0.
 * Three short passes, each one source pointer (DPTR0) and one destination (DPTR1 by 0xA5); the two
 * buffer passes translate through their parity's shade table. The C version recomputed three
 * 16-bit addresses per column. */
static __idata uint8_t prime_n, prime_src[2], prime_dst[2], prime_lut;
static __xdata uint16_t hook_addr;

static void prime_copy_raw(void)             /* draw_row0 -> shadow_row */
{
    __asm__("orl  _XBUS_AUX,#0x01\n"
            "mov  r0,#_prime_dst\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  r0,#_prime_src\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "mov  r0,#_prime_n\n"
            "mov  a,@r0\n"
            "mov  r7,a\n"
            "21$:\n"
            "movx a,@dptr\n"
            "inc  dptr\n"
            WRITE_DPTR1
            "djnz r7,21$\n");
}
static void prime_copy_shaded(void)          /* draw_row0 -> a buffer, through one parity's table */
{
    __asm__("orl  _XBUS_AUX,#0x01\n"
            "mov  r0,#_prime_dst\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  r0,#_prime_src\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"
            "mov  r0,#_prime_lut\n"
            "mov  a,@r0\n"
            "mov  r1,a\n"
            "mov  r0,#_prime_n\n"
            "mov  a,@r0\n"
            "mov  r7,a\n"
            "22$:\n"
            "movx a,@dptr\n"
            "inc  dptr\n"
            "add  a,r1\n"
            "mov  r0,a\n"
            "mov  a,@r0\n"
            WRITE_DPTR1
            "djnz r7,22$\n");
}

void tv_picture_prime(void)
{
    hook_end = (uint8_t)(tv_prime_column + PRIME_COLUMNS_PER_LINE);
    if(hook_end > TV_COLUMNS) hook_end = TV_COLUMNS;
    prime_n = (uint8_t)(hook_end - tv_prime_column);
    if(prime_n == 0u) return;
    hook_addr = (uint16_t)draw_row0 + tv_prime_column;
    prime_src[0] = (uint8_t)hook_addr; prime_src[1] = (uint8_t)(hook_addr >> 8);
    hook_addr = (uint16_t)shadow_row + tv_prime_column;
    prime_dst[0] = (uint8_t)hook_addr; prime_dst[1] = (uint8_t)(hook_addr >> 8);
    prime_copy_raw();
    hook_addr = (uint16_t)tv_picture_buffer(0u) + tv_picture_start_byte + tv_prime_column;
    prime_dst[0] = (uint8_t)hook_addr; prime_dst[1] = (uint8_t)(hook_addr >> 8);
    prime_lut = (uint8_t)(uint16_t)shade_lut;
    prime_copy_shaded();
    hook_addr = (uint16_t)tv_picture_buffer(1u) + tv_picture_start_byte + tv_prime_column;
    prime_dst[0] = (uint8_t)hook_addr; prime_dst[1] = (uint8_t)(hook_addr >> 8);
    prime_lut = (uint8_t)((uint16_t)shade_lut + TV_SHADE_COUNT);
    prime_copy_shaded();
    tv_prime_column = hook_end;
}

/* ============================== THE EVENT LOOP, IN ASSEMBLY ==============================
 * Per event: read first, last and shade from the event stream through DPTR0 (INC DPTR between
 * bytes, never a reload), point DPTR1 at buffer + first, translate the shade through the
 * internal-RAM table, and write count bytes with 0xA5 — the write advances DPTR1 by itself. On the
 * current-row call the same run is written again into the shadow row, as the raw shade index.
 *
 * The fill is unrolled four deep with a remainder loop: DJNZ on a register is 4-6 clocks taken,
 * against 1 for the write, so paying it once per four bytes matters on the wide runs (a wall top is
 * up to 160 bytes). The fill byte is kept in R1 and moved into A before each run, because 0xA5
 * writes A and A is needed for the address arithmetic in between.
 *
 * Registers R0-R7 are bank 0 and free here: the producer interrupt calls functions, so SDCC's
 * prologue saves the whole bank. */
_Static_assert(TV_COLUMNS == 160u, "the fill's range check spells TV_COLUMNS + 1 as the literal 161");
static __idata uint8_t ev_count, ev_ptr[2], dst_ptr[2];

static void hook_apply_events(void)
{
    __asm__("mov  r0,#_ev_count\n"
            "mov  a,@r0\n"
            "jnz  27$\n"                       /* the exit is past the reject block now, out of
                                                * conditional-branch range, so invert and LJMP */
            "ljmp 19$\n"
            "27$:\n"
            "mov  r6,a\n"
            "mov  r0,#_ev_ptr\n"
            "mov  dpl,@r0\n"
            "inc  r0\n"
            "mov  dph,@r0\n"                   /* DPTR0: the event stream */
            "mov  r0,#_lut_base\n"
            "mov  a,@r0\n"
            "mov  r5,a\n"                      /* R5 = this parity's shade table */
            "10$:\n"
            "movx a,@dptr\n"                   /* first column */
            "mov  r2,a\n"
            "inc  dptr\n"
            "movx a,@dptr\n"                   /* last column, exclusive */
            "inc  dptr\n"
            "clr  c\n"
            "subb a,r2\n"
            "mov  r4,a\n"                      /* r4 = count */
            "movx a,@dptr\n"                   /* shade index */
            "inc  dptr\n"
            "mov  r3,a\n"
            /* THE RANGE CHECK STAYS HERE, even though event_put now rejects the same runs before
             * they reach the stream. The two protect against different things: event_put protects
             * against bad DATA, this protects against a bad READ — an event stream that was
             * correct when written and is not what the fill is reading. Removing it turned a torn
             * picture into no picture at all, which is the measure of how load-bearing it is.
             * It comes out when the stream is proven clean, not before.
             *
             * The zero test guards the loop counter rather than the picture: DJNZ reads 0 as 256,
             * so a zero-length run would write 256 bytes, not none. */
            "jc   21$\n"                       /* last < first: the carry from the subtract above,
                                                * which MOVX, INC DPTR and MOV all leave alone */
            "mov  a,r4\n"
            "jz   18$\n"                       /* an empty run is normal, not a reject */
            "mov  a,r2\n"
            "add  a,r4\n"                      /* = last, as the event meant it */
            "jc   21$\n"                       /* wrapped past 255 */
            "clr  c\n"
            "subb a,#161\n"                     /* TV_COLUMNS + 1, asserted below: string-form
                                                * asm is not preprocessed, so the name cannot
                                                * appear here */
            "jnc  21$\n"                       /* last > TV_COLUMNS */
            "sjmp 22$\n"
            "21$:\n"                           /* a trampoline: the counting block is past the
                                                * function's exit, out of SJMP range */
            "ljmp 25$\n"
            "22$:\n"
            /* R1 = the byte for this shade on this parity */
            "mov  a,r3\n"
            "add  a,r5\n"
            "mov  r0,a\n"
            "mov  a,@r0\n"
            "mov  r1,a\n"
            /* A PURE RUN OF WRITES: DPS is raised only to LOAD DPTR1 (buffer + first), then
             * dropped, and every byte goes out with the 0xA5 opcode — which writes through DPTR1
             * and advances it by itself, with DPTR0 (the event stream) untouched. One clock a
             * byte. This is the only form WCH documents and the one core/tv.c has always used:
             * plain MOVX and INC DPTR under DPS=1 are NOT documented to follow DPS, and a build
             * that used them lost the picture (sync intact, black) while the 0xA5 priming beside
             * it worked. */
            "orl  _XBUS_AUX,#0x01\n"
            "mov  r0,#_dst_ptr\n"
            "mov  a,r2\n"
            "add  a,@r0\n"
            "mov  dpl,a\n"
            "inc  r0\n"
            "clr  a\n"
            "addc a,@r0\n"
            "mov  dph,a\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  a,r4\n"
            "cjne a,#1,16$\n"                  /* ONE BYTE: the whole of a star, and most of a
                                                * digit column. CJNE leaves A alone, so the long
                                                * path below still has the count in A. Straight
                                                * line: no split, no loop, no DJNZ. */
            "mov  a,r1\n"
            WRITE_DPTR1
            "sjmp 14$\n"
            "16$:\n"
            "anl  a,#0x03\n"                   /* remainder (count & 3), then groups of four */
            "jz   12$\n"
            "mov  r7,a\n"
            "mov  a,r1\n"
            "11$:\n"
            WRITE_DPTR1
            "djnz r7,11$\n"
            "12$:\n"
            "mov  a,r4\n"
            "rr   a\n"
            "rr   a\n"
            "anl  a,#0x3f\n"
            "jz   14$\n"
            "mov  r7,a\n"
            "mov  a,r1\n"
            "13$:\n"
            WRITE_DPTR1
            WRITE_DPTR1
            WRITE_DPTR1
            WRITE_DPTR1
            "djnz r7,13$\n"
            "14$:\n"
            /* the shadow, on the current-row call only: the raw index, same columns; DPTR1 is
             * repointed the same way */
            "mov  a,_hook_same_parity\n"
            "jz   18$\n"
            "orl  _XBUS_AUX,#0x01\n"
            "mov  a,r2\n"
            "add  a,#_shadow_row\n"
            "mov  dpl,a\n"
            "clr  a\n"
            "addc a,#(_shadow_row >> 8)\n"
            "mov  dph,a\n"
            "anl  _XBUS_AUX,#0xFE\n"
            "mov  a,r4\n"
            "cjne a,#1,20$\n"                  /* the one-byte case again, on the shadow row */
            "mov  a,r3\n"
            WRITE_DPTR1
            "sjmp 18$\n"
            "20$:\n"
            "mov  r7,a\n"
            "mov  a,r3\n"
            "15$:\n"
            WRITE_DPTR1
            "djnz r7,15$\n"
            "18$:\n"
            "djnz r6,10$\n"
            "19$:\n"
            "sjmp 26$\n"
            "25$:\n"                           /* COUNT THE REJECT. DPTR0 is the event stream and
                                                * must survive, so it goes on the stack for the few
                                                * instructions this takes. */
            "push dpl\n"
            "push dph\n"
            "mov  dptr,#_fill_rejects\n"
            "movx a,@dptr\n"
            "cjne a,#99,23$\n"
            "sjmp 24$\n"
            "23$:\n"
            "inc  a\n"
            "movx @dptr,a\n"
            "24$:\n"
            "pop  dph\n"
            "pop  dpl\n"
            "ljmp 18$\n"
            "26$:\n");
}

void tv_picture_row(uint16_t row, __xdata uint8_t *buffer, uint8_t parity)
{
    hook_buffer = buffer; hook_row = row; hook_parity = parity;
    lut_base = (uint8_t)((uint8_t)(uint16_t)shade_lut + (parity ? TV_SHADE_COUNT : 0u));
    hook_same_parity = (uint8_t)(((uint8_t)row & 1u) == parity);   /* the current-row call */
    hook_index = draw_first[row];
    hook_stop  = draw_first[row + 1u];
    ev_count = (uint8_t)(hook_stop - hook_index);
    hook_addr = (uint16_t)draw_event + (hook_index << 1) + hook_index;   /* x3: no multiply */
    ev_ptr[0] = (uint8_t)hook_addr; ev_ptr[1] = (uint8_t)(hook_addr >> 8);
    hook_addr = (uint16_t)buffer + tv_picture_start_byte;
    dst_ptr[0] = (uint8_t)hook_addr; dst_ptr[1] = (uint8_t)(hook_addr >> 8);
    hook_apply_events();
    /* SPRITES OFF while the maze is stabilised: nothing overlays the picture. */
    ov_row = (uint8_t)row;
}

void tv_field_ended(void)
{
    if(build_pending){
        draw_bank ^= 1u;
        set_draw_pointers();
        build_pending = 0u;
    }
    if(sprite_pending){                                       /* a few bytes: assignments only */
        sprite_live[0] = sprite_next[0];
        sprite_live[1] = sprite_next[1];
        sprite_pending = 0u;
    }
}

/* ================================================================== main */
#define DWELL_SECONDS   120u
/* 0 IN THIS COLOUR COPY: the colour path is NTSC only (no PAL V-switch, no PAL burst), so the
 * program stays on the standard it starts in. */
#ifndef STANDARD_CYCLING_ENABLED
#define STANDARD_CYCLING_ENABLED  0
#endif
#define WATCHDOG_RELOAD 0x00u   /* the full 256 ticks: the longest the counter offers */

void main(void)
{
    __xdata uint8_t standard = TV_STANDARD_NTSC;
    __xdata uint16_t standard_started_field, last_walk_field, last_creature_field, last_frame_field;
    /* the slowdown hold (PACE_SLOWDOWN_*): when the current one began, how many fields it lasts,
     * and the part of a field owed from earlier divisions */
    __xdata uint16_t hold_started_field = 0u, hold_fields = 0u, hold_owed;
    __xdata uint8_t holding = 0u, hold_remainder = 0u;
    __xdata uint8_t reset_cause;

    /* WHY DID WE COME BACK? PCON's reset flags are the hardware's own answer and must be read
     * before anything else touches them. A power-on is a fresh start; anything else means the
     * watchdog (or the reset pin) brought us back, which for this app means we hung. */
    reset_cause = (uint8_t)(PCON & MASK_RST_FLAG);
    ch559_watchdog_disable();           /* nothing feeds it until the main loop, so keep it off
                                         * through the slow set-up or one hang becomes a loop */
    stack_paint();                      /* before any interrupt is enabled */
    if(reset_cause == RST_FLAG_POR || survivor.signature != SURVIVOR_SIGNATURE){
        survivor.signature = SURVIVOR_SIGNATURE; survivor.hangs = 0u; survivor.boots = 0u;
    } else if(survivor.hangs < 99u) survivor.hangs++;
    survivor.boots++;
    generate_maze();
    /* stand the viewer, the creature and the chest on open blocks — with an irregular outline the
     * old fixed coordinates can land inside the wall */
    viewer_x = (int8_t)CELL_BLOCK(MAZE_CELLS / 2u); viewer_y = (int8_t)CELL_BLOCK(MAZE_CELLS / 2u);
    creature_x = viewer_x; creature_y = viewer_y;
    chest_x = viewer_x; chest_y = viewer_y;
    find_sprite_slots();
    choose_manoeuvre();
    /* build the first picture into bank 0 and draw from it before any video runs */
    draw_bank = 1u; build_description(); draw_bank = 0u; build_pending = 0u; set_draw_pointers();

    tv_scanout_init();
    shade_lut_fill();                   /* the display's shade bytes exist from here on */
    tv_scanout_start_standard(standard);
    colour_clock_init();                /* the USB frame is the only frequency reference there is */
    standard_started_field = tv_fields;
    last_walk_field = tv_fields; last_creature_field = tv_fields; last_frame_field = tv_fields;
    update_sprites();

    /* ARMED ONLY NOW, with everything set up and the loop about to start feeding it. A full
     * reload is 256 ticks of Fsys/262144 — about 1.2 s at 57.6 MHz — which is far longer than any
     * build, so only a genuine hang trips it. The chip comes back at its 12 MHz default and sets
     * itself up again from scratch. */
    ch559_watchdog_enable(WATCHDOG_RELOAD);

    for(;;){
        ch559_watchdog_feed(WATCHDOG_RELOAD);
        colour_clock_task();            /* measure the clock, re-aim the subcarrier, report */
        /* one action per period, and only once the previous picture has been published — a
         * rebuild into the bank the interrupt still reads would tear */
        if(!build_pending && (uint16_t)(tv_fields - last_walk_field) >= FRAME_FIELDS){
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
#if STANDARD_CYCLING_ENABLED
        if((uint16_t)(tv_fields - standard_started_field)
           >= (uint16_t)(tv_fields_per_second * DWELL_SECONDS)){
            standard = (uint8_t)((standard + 1u) % TV_STANDARD_COUNT);
            tv_scanout_start_standard(standard);
            standard_started_field = tv_fields;
            last_walk_field = tv_fields;
            holding = 0u;
        }
#endif
    }
}
