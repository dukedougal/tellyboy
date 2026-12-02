/*
 * apps/torusmesh — a wireframe torus, turning, with the standard on the screen (NTSC or PAL) named
 * in its top left corner. (It began as apps/solids, a shaded cube and then a shaded torus; the
 * account below of the two solids is that program's, kept for its reasoning. What this file draws
 * now is the wire mesh described at "A WIRE MESH", and the cube is gone.)
 *
 * THE SIXTH PROGRAM ON core/tv_ring. It supplies tv_ring_render() and nothing else; the clock, the
 * sync, the field structure and the slot ring are the module's.
 *
 * TWO SOLIDS, TWO REASONS THEY ARE HARD IN DIFFERENT WAYS.
 *
 * A CUBE IS CONVEX, so its visible faces tile the silhouette without overlapping: at most three of
 * six face the eye, they meet edge to edge on the screen, and nothing is drawn twice. A line is
 * built once, left to right — background, face, face, face, background — with no clear and no
 * depth test. Hiding the faces you cannot see is the sign of each projected quad's area.
 *
 * A TORUS IS NOT CONVEX. Turning away the back faces is still most of the work, but what is left
 * can still overlap itself: the near side of the tube crosses the far side. That is the ONLY way a
 * torus overlaps itself once back faces are gone, and ring order resolves exactly it — so the
 * quads are emitted far ring segment first and painted in that order, which is a painter's
 * algorithm with the sort done analytically, once, rather than per pixel. The line therefore IS
 * cleared first and spans do overwrite, which is the cost of the shape rather than of the method.
 *
 * THE MESH IS THE TWO CIRCLES IT IS MADE OF, which is what lets an 8-bit part do this at all:
 *
 *     position(phi, theta) = along(theta) * U(phi)  +  up(theta) * K
 *
 * Rotation is linear, so a frame rotates the twelve U vectors and K — thirteen vectors — and then
 * combines them with coefficients that were baked at build time. Not seventy-two vertices. The
 * projection is a table of FOCAL * 256 / (EYE + z), so perspective is a multiply and a shift and
 * never a divide. Both come from gen_torus.py beside this file; torus_mesh.h is its output.
 *
 * WHERE THE WORK IS, and it is not a preference. main() rotates, projects, culls, shades and
 * divides to get every edge's step. tv_ring_render() adds, compares and stores: no multiply, no
 * divide, no locals. SDCC keeps a non-reentrant function's parameters and its arithmetic helpers'
 * arguments in one shared overlay that the main path is also in, so a divide in the renderer and a
 * divide in main() would quietly corrupt each other. See SOLVED-PROBLEMS.
 *
 * BUILD: make APP=solids     FLASH: make APP=solids flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_telemetry.h"
#include "sine_table.h"
#include "torus_mesh.h"


/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)
#define PICTURE_LINES    200u
#define CENTRE_PIXEL     (PICTURE_PIXELS / 2u)
#define CENTRE_LINE      (PICTURE_LINES / 2u)

/* the four pure nibble densities. Nothing between them: a dithered level repeats every eight bits,
 * which is 3.6 MHz at this clock and close enough to the colour subcarrier for a set to read it as
 * colour. */
#define SHADE_COUNT      4u
#define PAIR(nibble)     ((uint8_t)(((nibble) << 4) | (nibble)))
static __code const uint8_t shade_byte[SHADE_COUNT] = {
    PAIR(TV_PIXEL_OFF_NIBBLE), PAIR(0xCu), PAIR(0xBu), PAIR(TV_PIXEL_ON_NIBBLE) };
#define BACKGROUND_BYTE  shade_byte[0]
#define WIRE_BYTE        shade_byte[SHADE_COUNT - 1u]   /* the wires are white */

/* six fractional bits, not eight: at 320 wide, eight leaves only eight bits of pixel and an edge
 * position overflows into the sign, folding the edge to the far side of the screen. */
#define FIXED_SHIFT      6u
_Static_assert(((int32_t)(PICTURE_PIXELS - 1u) << FIXED_SHIFT) <= 32767,
               "the picture is too wide for this many fractional bits");
/* WHAT THE MESH GENERATOR PROVES, AND WHAT IT BUYS. A rotated vertex is at most the mesh's extent
 * from its centre, so the nearest it can come to the eye is fixed, and so is the largest the
 * projection can be. Those bounds come out of gen_torus.py as TORUS_SCREEN_REACH and
 * TORUS_DELTA_MAX, and the assertions below turn them into a licence: with them holding, the torus
 * can never leave the picture, its depth index can never leave the table, and no intermediate can
 * leave a signed 16-bit value. Every clip, clamp and 32-bit cast in the torus path is therefore
 * unreachable code, and is gone. Change the mesh and one of these fails the build rather than the
 * television. */
_Static_assert(TORUS_SCREEN_REACH < PICTURE_PIXELS / 2u, "the torus would run off the side");
_Static_assert(TORUS_SCREEN_REACH * 5u / 6u < PICTURE_LINES / 2u, "the torus would run off the top");
_Static_assert(2u * TORUS_EXTENT < TORUS_DEPTH_ENTRIES, "the depth table is too short for the mesh");
_Static_assert((int32_t)TORUS_DELTA_MAX * 64 * 2 < 32767, "an edge step would overflow sixteen bits");


/* ---- the pose ----
 * The turn rates came across from the reel this program was split out of, so the torus keeps the
 * motion it had. A rate is in 256ths of a sine step per field, so a turn need not be a whole step. */
#define TURN_RATE_Y  192u    /* 0.75 steps a frame: a turn about the upright in about 5.7 s */
#define TURN_RATE_X   55u    /* 0.215 steps a frame: a much slower roll across it */

/* ---- NTSC AND PAL, AND WHY THE TURN RATE IS NOT THE SAME NUMBER IN BOTH ----
 *
 * The picture does not change: 320 x 200 sits inside NTSC's 240-line, 189-byte window and PAL's
 * 288-line, 186-byte one alike, and tv_ring centres it in whichever is running. Nothing in this
 * program's geometry, its clear window or its wire tables knows which standard it is being drawn
 * in. On a set that locks to both, the two look identical -- which is the point, and also why a
 * reel that switches between them looks like it is doing nothing.
 *
 * What does change is the field rate, and a turn rate is per FIELD. At 192 a field the torus turns
 * once in 341 fields: 5.7 seconds at NTSC's 59.94 and 6.8 at PAL's 50. Scaling the rate by the
 * ratio of the two makes the motion identical in WALL CLOCK time on either set, which is what a
 * viewer compares. The scaling is done here, at compile time, so nothing is divided at run time. */
#define NTSC_FIELD_MILLIHZ  59940u
#define PAL_FIELD_MILLIHZ   50000u
#define PAL_TURN_RATE(rate) ((uint16_t)(((uint32_t)(rate) * NTSC_FIELD_MILLIHZ) / PAL_FIELD_MILLIHZ))
_Static_assert(PAL_TURN_RATE(TURN_RATE_Y) < 65536u, "the scaled turn rate does not fit");

/* TORUS_STANDARD pins one standard; unset, the program shows each in turn so one board proves
 * itself on whichever set is in front of it. */
#define STANDARD_SECONDS  10u

/* ---- BACK-FACE CULLING, AS A BUILD OPTION ----
 * On, a quad turned away from the eye is not built, which removes the wires on the far side and is
 * what makes the mesh read as a torus rather than a tangle. It also halves the work, so it is the
 * difference between fitting a scanline and not.
 *
 * Off is worth having and is not the same picture: it shows every wire the mesh has, which is what
 * you want when you are asking whether the culling is throwing away things it should keep, or when
 * the shape looks wrong and you need to see the whole cage. Expect it to tear, because it roughly
 * doubles the wires on a line and the active set will clip.
 *   make APP=solids TORUS_CULL=0
 */
/* the wire paint, which TORUS_PAINT=0 removes so the edges can be blamed or cleared */
#ifndef TORUS_PAINT
#define TORUS_PAINT 1
#endif
#ifndef TORUS_CULL
#define TORUS_CULL  1
#endif


/* TWO BANKS. A pose is built into one while the other is drawn, so a field is never taken from a
 * description that is halfway through being written. */
#define EDGE_BANKS       2u

/* ================================================================== the torus
 * ONE TRAPEZIUM PER QUAD, FROM THE TWO EDGES THAT RUN ALONG THE RING. A quad's corners are
 * (phi,theta), (phi+1,theta), (phi+1,theta+1), (phi,theta+1); the first and last pair of those are
 * the two edges running along phi, and the quad next to it round the tube shares one of them
 * exactly. Taking those two as the left and right of a trapezium therefore TILES: neighbours meet
 * on a shared edge with no seam and no overlap, which two independently fitted edges would not do.
 * Two accumulators an active quad, advanced by addition, and no divide anywhere on the line. */
/* a closed surface shows half its faces, so half the quads plus margin, and each visible quad
 * becomes at most three bands. The telemetry reports what was actually built, so these are checked
 * rather than assumed. */
#define TORUS_POLY_MAX   30u
#define TORUS_BANDS_MAX  (TORUS_POLY_MAX * 3u)
/* A WIRE MESH, WHICH IS A DIFFERENT AND CHEAPER PROBLEM THAN A SOLID.
 *
 * A shaded solid needs its faces ordered back to front, needs two boundaries a band, and needs the
 * line cleared and then overpainted. A wire mesh needs none of that: an edge is an edge whichever
 * face it belongs to, so there is no painter's order, no band splitting, and ONE accumulator a wire
 * instead of two. That is what buys the resolution — at the same cost a solid torus could not
 * afford sixty quads, this can afford a hundred and twenty-eight.
 *
 * WHICH WIRES ARE DRAWN. Every edge of the mesh is the first or the fourth edge of exactly one
 * quad, so emitting those two per quad covers the mesh once with nothing drawn twice. Quads turned
 * away from the eye are skipped, which removes the wires on the far side and is what makes the
 * shape read as a torus rather than a tangle.
 *
 * AN EDGE IS A RUN, NOT A DOT. A wire that is nearly horizontal crosses many columns in one line;
 * drawn as a single pixel a line it would appear as a row of dots. Each wire therefore draws from
 * where it is on this line to where it will be on the next, which is a contiguous run of bytes and
 * costs about what one byte would if it were done a pixel at a time. */
#define WIRES_PER_QUAD   2u
/* A CLOSED SURFACE SHOWS HALF ITS FACES, so half the quads times two wires each, plus margin — and
 * the count is held in a byte, so it must stay under 256 whatever the mesh. The telemetry reports
 * how many were actually built, which is how this is checked rather than assumed. */
/* AN EDGE SURVIVES IF EITHER OF THE TWO QUADS SHARING IT FACES THE EYE, so the count is no longer
 * "two per visible quad": it is every edge of the mesh with at least one visible side. Exhaustively
 * over all 65,536 poses that peaks at 134, against 116 for the owner-only rule this replaced.
 *
 * 136 rather than 128, and 128 was never a memory limit — it made a bank base a single high bit so
 * a slot index fitted in a byte. Only the OFFSET has to widen for that: the wire count, the
 * admission index and the values in the row order are all still bytes, because 136 is far from 256,
 * and the widened arithmetic happens once per wire built and once per admission, never on the
 * per-wire-per-line path. */
#if TORUS_CULL
#define TORUS_WIRE_MAX   140u
#else
#define TORUS_WIRE_MAX   192u
#endif
_Static_assert(TORUS_WIRE_MAX < 256u, "the wire count is a byte");
_Static_assert(TORUS_WIRE_MAX >= TORUS_QUADS * WIRES_PER_QUAD / 2u,
               "half the quads' wires will not fit");
#define WIRE_SLOTS       (EDGE_BANKS * TORUS_WIRE_MAX)
/* WIRES CROSSING ONE LINE, AND THIS NUMBER IS THE PICTURE.
 *
 * Exhaustively, over all 65,536 poses of the two 8-bit angles, the worst line carries TWENTY-THREE
 * wires. 56 poses reach it, 488 reach 22, 1,325 reach 21. Of the 5,295,392 drawn rows in that
 * sweep, the share that would lose a wire runs 0.539% at a cap of 18, 0.049% at 20, 0.012% at 21,
 * 0.001% at 22 and NOTHING at 23. A dropped wire is not a slightly sparse mesh: the admit loop has
 * already advanced its cursor when it finds the table full, so the wire is gone for the rest of the
 * field and reappears when the pose next needs one fewer. That is the popping.
 *
 * THIS WAS WRONG AT 20, AND THE INSTRUMENT IS WHY IT LOOKED RIGHT. A sampled sweep of 1,024 poses
 * said 22, and render_worst_active was taken AFTER the cap had already refused wires, so it could
 * never read above the cap whatever the mesh asked for. It reported 20, which was read as "20 was
 * enough" when it only ever meant "the ceiling was reached". It now reports admissions plus
 * refusals, and render_dropped counts the refusals outright.
 *
 * WHAT IT COSTS. Each record is five bytes of the 256 the part has inside, shared with the register
 * banks, every directly-addressed variable and the stack. Twenty-three records is 115 bytes and
 * leaves 50 bytes of stack. That was afforded by taking eight bytes back from elsewhere: the five
 * the generic line-fill kept for a fill whose value and length never change, one for a redundant
 * copy of the active count, and two for build-side state that is not on the scanline at all.
 *
 * WHERE THE STACK FLOOR IS, MEASURED: a build with 39 bytes hung inside a second — the picture kept
 * running, so the failure was in main(), which holds the deepest call chain. Builds with 42 and
 * with 59 ran. So 50 is eight to eleven bytes above the observed cliff, and anything added to
 * internal RAM from here spends that. */
#define TORUS_ACTIVE_MAX 30u

/* ---- THE WINDOW: WHAT IS CLEARED, AND WHAT THE PAINT IS ALLOWED TO TOUCH ----
 *
 * These are ONE pair of numbers used twice, and that is the whole point. Clearing a window while
 * letting the paint write outside it is what turned a single bad wire into permanent bright bands
 * at the edges of the screen, because the app owns 160 bytes of a 230-byte ring line and the strips
 * either side belong to no scene: a byte written there is never rewritten by anything. So the
 * renderer clears exactly this span and the paint refuses to write outside exactly this span. A
 * wire that would fall outside draws nothing at all, and every byte that IS drawn is taken back on
 * the next field. There is no gap between the two for damage to live in.
 *
 * The span comes from TORUS_SCREEN_REACH, which gen_torus.py derives in closed form — the furthest
 * a vertex can project from the axis is FOCAL*extent/sqrt(EYE^2-extent^2), not the cruder
 * FOCAL*extent/(EYE-extent) — and is then rounded outward to whole groups of eight bytes so the
 * clear is a run of unrolled stores with no remainder. 80 bytes of 160. */
#define CLEAR_GROUP_BYTES  8u
#define TORUS_WINDOW_FIRST ((CENTRE_PIXEL - TORUS_SCREEN_REACH) / PIXELS_PER_BYTE)
#define TORUS_WINDOW_LAST  ((CENTRE_PIXEL + TORUS_SCREEN_REACH) / PIXELS_PER_BYTE + 1u)
/* THE SPAN STARTS AT NOTHING BECAUSE THE LABEL DOES, and one span has to cover everything any line
 * writes. Clearing the torus window on most lines and the whole line on the few the label sits on
 * looked like a saving and was a bug: the ring has four slots and reuses them, so the label's bytes
 * — left of the window, never cleared again — survived into every later line that landed in the
 * same slot, and the word smeared all the way down the picture. The span is one pair of numbers,
 * the clear writes it and nothing writes outside it. That is the whole of the rule. */
#define TORUS_CLEAR_FIRST  0u
#define TORUS_CLEAR_END    ((TORUS_WINDOW_LAST + CLEAR_GROUP_BYTES) & ~(CLEAR_GROUP_BYTES - 1u))
#define TORUS_CLEAR_BYTES  (TORUS_CLEAR_END - TORUS_CLEAR_FIRST)
/* WHERE A WIRE MAY GO is narrower than what gets cleared, and deliberately so: the mesh cannot
 * reach the left of the picture but the label lives there, so the clear covers both while the wire
 * check stays tight around the mesh. A tight check is worth keeping — it is what would catch a
 * projection or a step that has gone wrong — and the assertion below is what guarantees the two
 * agree, so a wire that passes it is inside the span that will be taken back next field. */
#define TORUS_WIRE_FIRST   (TORUS_WINDOW_FIRST & ~(CLEAR_GROUP_BYTES - 1u))
#define TORUS_WIRE_END     TORUS_CLEAR_END
_Static_assert(TORUS_WIRE_FIRST >= TORUS_CLEAR_FIRST, "a wire may start before the clear does");
_Static_assert(TORUS_WIRE_END <= TORUS_CLEAR_END, "a wire may run past the end of the clear");
_Static_assert(TORUS_SCREEN_REACH < CENTRE_PIXEL, "the torus reaches past the side of the picture");
_Static_assert(TORUS_CLEAR_END <= PICTURE_BYTES, "the clear window runs off the end of the line");
_Static_assert(TORUS_CLEAR_BYTES % CLEAR_GROUP_BYTES == 0u, "the clear does not divide into groups");
_Static_assert(TORUS_CLEAR_BYTES < PICTURE_BYTES, "the window is no smaller than the whole line");

/* ---- WHY THE LINE WAS CLEARED IN FULL FOR A WHILE ----
 *
 * The torus cannot reach the ends of the line: no vertex projects further than TORUS_SCREEN_REACH
 * pixels from the axis, so bytes 45..113 are all it ever writes and clearing the other 91 is work
 * for nothing. It was worth 1.66 late lines a field, and it is not coming back.
 *
 * The reason is what a narrower clear cannot do rather than what it costs. The app owns 160 bytes
 * of a 230-byte ring line, so the strips either side of the picture belong to no scene and are
 * written once, at boot, by tv_ring_start. A byte that lands there stays until the board is reset.
 * When a defect put a wire outside the picture, a full-width clear took the damage back on the next
 * field and a windowed one made it permanent — bright bands at the edges that the cube could not
 * erase either, because they were never inside the cube's 160 bytes to begin with. That turned a
 * one-field glitch into a picture that got worse the longer it ran, and it hid the cause for a day.
 *
 * Clearing the whole line is the thing that makes every scanline self-correcting, and with the
 * torus now at zero late lines a field there is nothing to buy with giving that up. */
_Static_assert(TORUS_SCREEN_REACH < CENTRE_PIXEL, "the torus reaches past the side of the picture");
static __xdata uint8_t wire_row_top[WIRE_SLOTS], wire_row_bottom[WIRE_SLOTS];
/* the start and the step, already in byte columns and two-hundred-and-fifty-sixths of one, so the
 * renderer never converts anything */
static __xdata uint8_t wire_start_column[WIRE_SLOTS], wire_start_error[WIRE_SLOTS];
static __xdata uint8_t wire_step_whole[WIRE_SLOTS], wire_step_fraction[WIRE_SLOTS];
static __xdata uint8_t torus_wire_count[EDGE_BANKS];
/* the wires in row order, so admission is a walk rather than a search */
static __xdata uint8_t torus_row_order[WIRE_SLOTS];
/* ONE RECORD AN ACTIVE WIRE, IN INTERNAL RAM, LAID OUT FOR THE ASSEMBLY THAT WALKS IT.
 * Position, step and bottom row together, five bytes, so a single pointer register reads all three
 * with an increment between and never computes an address. Held apart in separate arrays, the C
 * compiler recomputed a base and an index for each field on every wire on every line, and that
 * addressing — not the arithmetic — was most of the cost. */
/* THE POSITION IS TRACKED IN BYTE COLUMNS WITH AN EIGHT-BIT ERROR, WHICH IS BRESENHAM RATHER THAN
 * A FIXED-POINT DDA, AND THAT IS THE WHOLE OF THE SPEED.
 *
 * Holding a wire as a sixteen-bit position in sixty-fourths of a pixel meant three things had to be
 * redone on every line: a sixteen-bit add, a shift to get the byte column out of it, and a saved
 * and restored base address because this part cannot decrement a data pointer. Holding the byte
 * COLUMN and a separate eight-bit error instead makes the update `error += fraction` and
 * `column += whole + carry`, which on this part is ADD A,@R0 and ADDC A,@R1 — no sixteen-bit
 * arithmetic anywhere, and the column is already the answer rather than something to derive.
 *
 * A BYTE IS TWO PIXELS, SO THE FRACTION OF A BYTE IS THE PIXEL WITHIN IT. Bit 7 of the error says
 * which of the two the wire is on. That was a separate mask and test before; now it is free.
 *
 * WHAT CHANGES AND WHAT DOES NOT. The error and the column change every line, so they live in
 * internal RAM where the pointer registers reach them in one cycle. The step and the bottom row
 * never change once a wire is admitted, so they sit outside and are read, not written. Which end
 * of the pair is the left one is fixed by the sign of the step, so that is decided once at
 * admission and not re-derived two hundred times. */
/* THE STEP MOVES INSIDE WITH THE POSITION, AND THAT IS WHAT REMOVES THE POINTER SWITCH. With the
 * records in external memory and the line also in external memory, the loop had to switch the
 * data pointer over and back for every wire: twenty instructions a wire, a quarter of the whole
 * line, to add one byte offset to a base that never changed. Put the four bytes a wire needs in
 * internal RAM and the pointer stays on the line for the entire loop, set once. Only the bottom
 * row moves inside with them, for the reason below. */
/* THE BOTTOM ROW BELONGS INSIDE TOO, AND THAT WAS THE LAST EXPENSIVE THING ON THE LINE. It is read
 * once per active wire per line to ask whether the wire has finished, which is the one question
 * asked about every wire whether it draws anything or not. Held outside, that question cost a data
 * pointer load, an external read and two index additions — about eighteen instructions — against
 * the six it costs as MOV A,@R0 on a pointer that is already walking the record. At eighteen wires
 * that is most of a scanline spent deciding that nothing has changed. */
/* THE ORDER IS CHOSEN SO THE WRITE-BACK NEEDS NO SECOND POINTER. The two bytes that change each
 * line — the error and the column — come LAST, so the walking pointer is resting on each of them at
 * the moment its new value is ready and the store is MOV @R0,A. With them first, a second pointer
 * had to trail two bytes behind: three instructions a wire spent on navigation. */
#define ACTIVE_STEP_FRACTION 0u    /* the step, in two-hundred-and-fifty-sixths of a byte */
#define ACTIVE_STEP_WHOLE    1u
#define ACTIVE_ERROR   2u          /* fraction of a byte; bit 7 is the pixel within it */
#define ACTIVE_COLUMN  3u          /* byte column */
#define ACTIVE_STATE_BYTES   4u
/* the assembler will not take C integer suffixes, so the stride is written plainly and held to the
 * value above by an assertion */
#define ACTIVE_STATE_BYTES_FOR_ASSEMBLER  4
_Static_assert(ACTIVE_STATE_BYTES_FOR_ASSEMBLER == ACTIVE_STATE_BYTES, "state stride");
_Static_assert(TORUS_ACTIVE_MAX * ACTIVE_STATE_BYTES < 256u, "the record table outgrew internal RAM");
static __idata uint8_t active_state[TORUS_ACTIVE_MAX * ACTIVE_STATE_BYTES];
/* THE BOTTOM ROW MOVES OUTSIDE, AND THAT BUYS MORE WIRES THAN IT COSTS. It is read once per active
 * wire per line by the retire pass and never by the drawing loop, so the pass walks it with a data
 * pointer while the drawing loop keeps the internal record it actually works on — which gets one
 * instruction SHORTER per wire, because four bytes need one INC to reach the next record where five
 * needed two. Twenty-eight four-byte records are 112 bytes of internal RAM against 115 for the
 * twenty-three five-byte ones they replace: more than the mesh can ever ask for, for three bytes
 * less. */
static __xdata uint8_t active_bottom[TORUS_ACTIVE_MAX];
/* the slot the retire pass pulls from when it fills a gap */
static __data  uint8_t retire_last;
/* the assembler will not take a C integer suffix, so the width is written plainly here */
/* THE ADMISSION BOOKKEEPING IS OUTSIDE, because it is read once per wire ADMITTED, not once per
 * wire per line: about 130 times a field against 26 times on every one of 200 lines. Internal RAM
 * buys far more as active-wire records than as a byte the admit loop reads. The bank offsets are
 * sixteen bits because a bank is 140 slots and the far bank starts past 255; everything indexed BY
 * them is still a byte. */
static __xdata uint16_t draw_wire_base;
/* THE BUILD SIDE IS NOT ON THE SCANLINE, so it does not need directly-addressable RAM.
 * These two are touched once a pose by main(); the draw-side pair above are read for every
 * wire on every line. Internal RAM is worth more as active-wire records than as a byte the
 * builder reads sixty times a second. */
static __xdata uint16_t build_wire_base;

static __xdata uint8_t draw_bank;
static __xdata uint8_t build_bank;
static __xdata uint8_t bank_pending;
#define DRAW_FACE_BASE  ((uint8_t)(draw_bank * VISIBLE_FACES_MAX))
#define DRAW_EDGE_BASE  ((uint8_t)(draw_bank * VISIBLE_FACES_MAX * FACE_CORNERS))

/* ================================================================== writing a line
 * THE WHOLE PICTURE, CLEARED IN ONE SHAPE, WITH NO STATE IN INTERNAL RAM.
 *
 * This program does exactly one fill: the background, the full width, on every line. The general
 * mechanism it used to share with the other apps carried five directly-addressed bytes —
 * fill_value, fill_count, fill_groups, fill_singles, fill_at — and computed a group count and a
 * remainder on every scanline to serve a pair of values that never change. It also carried a
 * second entry point for starting a run partway along the line, which nothing here calls.
 *
 * Internal RAM is the scarcest thing on this part and those five bytes are one active wire record,
 * so the fill is specialised: DPTR1 is loaded once and twenty groups of eight one-cycle A5 stores
 * cover the 160 bytes. The accumulator is set once — MOVX @DPTR1,A does not disturb it, and nor
 * does DJNZ.
 *
 * Opcode 0xA5 is MOVX @DPTR1,A followed by INC DPTR1: one byte, one cycle, and it addresses the
 * second data pointer implicitly whatever DPS holds. */
/* the assembler will not take C integer suffixes, so the shape of the run is written plainly and
 * held to the picture width by an assertion */
#define CLEAR_UNROLL_FOR_ASSEMBLER   8
#define CLEAR_GROUPS_FOR_ASSEMBLER  15
#define CLEAR_FIRST_FOR_ASSEMBLER    0
#define BACKGROUND_BYTE_FOR_ASSEMBLER  0x44
_Static_assert(CLEAR_UNROLL_FOR_ASSEMBLER == CLEAR_GROUP_BYTES, "the clear group is written twice");
_Static_assert(CLEAR_UNROLL_FOR_ASSEMBLER * CLEAR_GROUPS_FOR_ASSEMBLER == TORUS_CLEAR_BYTES,
               "the clear does not cover the window");
#define CLEAR_LAST_FOR_ASSEMBLER   119

_Static_assert(CLEAR_FIRST_FOR_ASSEMBLER == TORUS_CLEAR_FIRST, "the clear starts somewhere else");
_Static_assert(CLEAR_LAST_FOR_ASSEMBLER == TORUS_CLEAR_END - 1u, "the clear ends somewhere else");
_Static_assert(BACKGROUND_BYTE_FOR_ASSEMBLER == TV_LEVEL_BLANK,
               "the fixed clear writes something other than the blanking level");
_Static_assert(BACKGROUND_BYTE_FOR_ASSEMBLER == ((TV_PIXEL_OFF_NIBBLE << 4) | TV_PIXEL_OFF_NIBBLE),
               "the fixed clear writes something other than the background shade");

static void clear_picture_line(void)
{
    __asm
        mov  a, _tv_ring_target_low      ; the window starts partway along the line
        add  a, #CLEAR_FIRST_FOR_ASSEMBLER
        mov  r7, a
        mov  a, _tv_ring_target_high
        addc a, #0x00
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load it
        mov  dph, a
        mov  dpl, ar7
        anl  _XBUS_AUX, #0xFE
        mov  r6, #CLEAR_GROUPS_FOR_ASSEMBLER
        mov  a, #BACKGROUND_BYTE_FOR_ASSEMBLER
    00950$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r6, 00950$
    __endasm;
}

/* ================================================================== the renderer
 * FILE SCOPE, NOT LOCALS, throughout: the producer interrupt calls this. */
static __data  uint8_t  render_line;
static __xdata uint8_t  render_worst_active, render_demand;
/* wires the cap turned away: on this line, and since the last telemetry read */
static __xdata uint8_t  render_dropped_line;
static __xdata uint16_t render_dropped;
/* wires still active on the last line of the picture, which must be none */
static __xdata uint8_t  render_active_at_foot;
/* last field's peaks, held still while the packet is built */
/* active_count is read and written by the retire pass in assembly, so it is directly addressed */
static __data  uint8_t  active_count;
static __xdata uint8_t  next_row_entry, admit_index;
static __data  uint8_t  state_last;

/* which standard is on the screen, and the pose rates that keep the motion the same speed in it */
static __xdata uint8_t  shown_standard, standard_seconds;
static __xdata uint16_t standard_tick_mark, turn_rate_y, turn_rate_x;

/* ---------------------------------------------------------------- the standard, spelled out
 *
 * WHY THERE IS ROOM FOR IT. A vertex cannot project further than TORUS_SCREEN_REACH from the axis
 * and the vertical is five sixths of that, so the mesh only ever occupies the middle of the picture
 * — rows 42 to 158 of 200 at this size. The band above it is blank on every field and the clear
 * already covers it, so a label there costs nothing but the pixels it sets.
 *
 * WHY IT IS WORTH DRAWING. NTSC and PAL produce the same 320 x 200 picture, centred by the ring in
 * each standard's own window, so on a set that locks to both they are indistinguishable. Without a
 * label the only way to know which is running is to read the telemetry.
 *
 * The bitmaps are five by five in the top bits of each byte, MSB leftmost, with the shape drawn
 * beside each one so the next reader can check it without decoding hex. Each glyph pixel becomes
 * two bytes across and four lines down — four screen pixels by four — which reads from across a
 * room and costs a handful of stores on twenty of the two hundred lines. */
#define LABEL_GLYPH_ROWS    5u
#define LABEL_GLYPH_WIDTH   5u
/* ONE SCREEN PIXEL PER GLYPH PIXEL, which is as small as this picture goes: a letter is five by
 * five and the whole label is twenty-four pixels wide. A pixel is half a byte, so setting one is a
 * read, an OR of the nibble and a write, rather than the whole-byte store a wire uses. */
#define LABEL_CELL_PIXELS   (LABEL_GLYPH_WIDTH + 1u)    /* the letter, and a gap after it */
#define LABEL_TOP           2u
#define LABEL_HEIGHT        LABEL_GLYPH_ROWS
#define LABEL_LEFT_PIXEL    0u                          /* hard against the left of the picture */
#define LABEL_LETTERS_MAX   4u
static __code const uint8_t label_glyph[7][LABEL_GLYPH_ROWS] = {
    { 0x88, 0xC8, 0xA8, 0x98, 0x88 },   /* N   #...#  ##..#  #.#.#  #..##  #...#  */
    { 0xF8, 0x20, 0x20, 0x20, 0x20 },   /* T   #####  ..#..  ..#..  ..#..  ..#..  */
    { 0x78, 0x80, 0x70, 0x08, 0xF0 },   /* S   .####  #....  .###.  ....#  ####.  */
    { 0x70, 0x88, 0x80, 0x88, 0x70 },   /* C   .###.  #...#  #....  #...#  .###.  */
    { 0xF0, 0x88, 0xF0, 0x80, 0x80 },   /* P   ####.  #...#  ####.  #....  #....  */
    { 0x70, 0x88, 0xF8, 0x88, 0x88 },   /* A   .###.  #...#  #####  #...#  #...#  */
    { 0x80, 0x80, 0x80, 0x80, 0xF8 },   /* L   #....  #....  #....  #....  #####  */
};
static __code const uint8_t label_ntsc[LABEL_LETTERS_MAX] = { 0u, 1u, 2u, 3u };   /* N T S C */
static __code const uint8_t label_pal[LABEL_LETTERS_MAX]  = { 4u, 5u, 6u, 0u };   /* P A L    */
#define LABEL_PIXELS (LABEL_LETTERS_MAX * LABEL_CELL_PIXELS)
_Static_assert(LABEL_PIXELS <= PICTURE_PIXELS, "the label is wider than the picture");
_Static_assert(LABEL_LEFT_PIXEL / PIXELS_PER_BYTE >= TORUS_CLEAR_FIRST,
               "the label starts before the span the renderer clears");
_Static_assert((LABEL_LEFT_PIXEL + LABEL_PIXELS) / PIXELS_PER_BYTE < TORUS_CLEAR_END,
               "the label runs past the span the renderer clears");
_Static_assert(LABEL_TOP + LABEL_HEIGHT < (CENTRE_LINE - (TORUS_SCREEN_REACH * 5u) / 6u),
               "the label overlaps the rows the mesh can reach");

/* OUTSIDE, ALL OF IT. The label is drawn on twenty lines of two hundred and never by the wire loop,
 * so a byte spent on it in internal RAM would be a byte taken from the active-wire records or the
 * stack — the two things that decide whether the picture is complete and whether it runs at all. */
static __xdata uint8_t label_row, label_letter, label_bits, label_bit, label_column,
                       label_letters, label_pixel;
static __xdata uint8_t * __xdata label_target;

static void render_standard_label(void)
{
    /* the line the ring handed the renderer, as a pointer this can index */
    label_target = (__xdata uint8_t *)((((uint16_t)tv_ring_target_high) << 8) | tv_ring_target_low);
    label_row = (uint8_t)(render_line - LABEL_TOP);
    label_pixel = LABEL_LEFT_PIXEL;
    for(label_letter = 0u; label_letter < label_letters; label_letter++){
        label_bits = (shown_standard == TV_RING_STANDARD_PAL)
                   ? label_glyph[label_pal[label_letter]][label_row]
                   : label_glyph[label_ntsc[label_letter]][label_row];
        for(label_bit = 0u; label_bit < LABEL_GLYPH_WIDTH; label_bit++){
            if(label_bits & (uint8_t)(0x80u >> label_bit)){
                label_column = (uint8_t)(label_pixel >> 1);
                /* the even pixel of a byte is the high nibble: see the picture format */
                label_target[label_column] |= (label_pixel & 1u)
                                            ? (uint8_t)TV_PIXEL_ON_NIBBLE
                                            : (uint8_t)(TV_PIXEL_ON_NIBBLE << 4);
            }
            label_pixel++;
        }
        label_pixel++;                                  /* the gap after the letter */
    }
}

/* ---------------------------------------------------------------- the wire loop, in assembly
 * THIS IS THE HOT PATH AND IT IS HAND-WRITTEN, because at 320 by 200 with a fine mesh it is the
 * whole line. Per wire it advances the accumulator, works out which two pixels the wire covers on
 * this line, and paints them — single pixel wide, which means the byte at each end is a read, a
 * merge and a write, because a byte is two pixels and only one of them belongs to the wire.
 *
 * WHY IT IS FASTER THAN THE C IT REPLACES, and it is not because assembly is magic. Three things:
 *   - ONE POINTER WALKS THE RECORDS. R0 reads position, step and bottom with an increment between,
 *     and R1 trails to write the position back. The C version recomputed a base and an index for
 *     every field of every wire on every line.
 *   - THE SHIFT IS TWO INSTRUCTIONS. A wire's byte column is its accumulator shifted right seven —
 *     six fractional bits and one for two pixels to a byte — which falls out as a rotate of the low
 *     byte into carry and a rotate of the high byte through it. The compiler emitted a loop.
 *   - NOTHING IS SAVED OR RESTORED. The function body is one assembly block with no C locals, so
 *     SDCC holds nothing live across it.
 *
 * REGISTERS: R0 reads, R1 writes back, R7 counts wires, R2:R3 the old position, R4:R5 the new,
 * and the byte and nibble of each end go to directly-addressed scratch, which is a one-cycle
 * access on this part and leaves the register file for the arithmetic. */
/* the scratch these replaced is gone: the two columns and two errors live in registers now, which
 * is idea three of the list and was worth eight instructions a wire */


static void torus_draw_wires(void)
{
    /* the labels are numbered from 00980 up: SDCC numbers its own from 00100 in the same
     * function, and a collision is a multiple-definition error rather than a warning.
     *
     * REGISTERS CARRY THE WIRE, NOT SCRATCH MEMORY. R4 and R5 hold the left and right byte column,
     * R2 and R3 the error at each end, whose bit 7 is the pixel within the byte. Writing those four
     * out to directly-addressed bytes and reading them back in the drawing code cost eight
     * instructions a wire for nothing: they are live for twenty instructions and the register file
     * has room.
     *
     * WHICH END IS THE LEFT ONE IS THE SIGN OF THE STEP, and the step does not change while a wire
     * is active. Comparing the two columns and conditionally swapping four values, on every line,
     * asked a question whose answer was fixed when the wire was admitted. A single test of the sign
     * bit replaces it, and costs nothing at all when the wire runs left to right. */
    __asm
        mov  a, _active_count
        jnz  00991$
        ljmp 00990$
    00991$:
        mov  r7, a                      ; THE COUNT IS A REGISTER. It was a directly-addressed byte,
                                        ; which cost a DEC, a MOV and a JZ at the foot of every
                                        ; wire; DJNZ does all three in one instruction.
        mov  r0, #_active_state         ; every byte a wire needs, in internal RAM
        ; ---- THE LINE IS ON THE SECOND DATA POINTER FOR THE WHOLE LOOP, SELECTED ONCE. It used to
        ;      be selected and deselected for every wire, because the records were outside and the
        ;      line is outside, and they cannot both be reached at once. With the records inside,
        ;      nothing competes for it. ----
        orl  _XBUS_AUX, #0x01
    00992$:
        ; ---- advance: error += fraction, column += whole + carry.
        ;      ONE POINTER, WALKING FORWARD, AND IT IS RESTING ON EACH BYTE IT HAS TO WRITE. The
        ;      record is ordered step-fraction, step-whole, error, column for exactly that reason:
        ;      the two that change come last, so each store is MOV @R0,A with no navigation at all.
        ;      A trailing second pointer cost three instructions a wire to do the same job. ----
        mov  a, @r0                     ; the step, in fractions of a byte
        mov  r1, a
        inc  r0
        mov  a, @r0
        mov  r6, a                      ; the whole part; its sign says which end is the left one
        inc  r0
        mov  a, @r0
        mov  r2, a                      ; the error before this line
        add  a, r1
        mov  r3, a                      ; the error after
        mov  @r0, a
        inc  r0
        mov  a, @r0
        mov  r4, a                      ; the column before
        addc a, r6
        mov  r5, a                      ; the column after
        mov  @r0, a
        inc  r0                         ; -> the next wire

        ; ---- a wire running right to left has its two ends the other way round ----
        mov  a, r6
        jnb  acc.7, 00994$
        mov  a, r4
        xch  a, r5
        mov  r4, a
        mov  a, r2
        xch  a, r3
        mov  r2, a
    00994$:
        ; ---- the address of the left byte: one add to a base that never moves ----
        mov  a, _tv_ring_target_low
        add  a, r4
        mov  dpl, a
        mov  a, _tv_ring_target_high
        addc a, #0x00
        mov  dph, a

        mov  a, r5
        clr  c
        subb a, r4
        ; A RIGHT END LEFT OF THE LEFT END IS A RUN OF 200-ODD BYTES, not a run of none. The count
        ; is unsigned, so a borrow here would send the fill the length of the line and out of the
        ; picture. This is the one test the builder cannot make for us: it bounds where a wire goes,
        ; not the order the two ends come out in on a given line. Two bytes, once per wire.
        jc   00986$
        jnz  00997$

        ; ---- both ends in one byte ----
        mov  a, r2
        jb   acc.7, 00996$
        mov  a, r3
        jb   acc.7, 00995$
        movx a, @dptr                   ; the even pixel alone: ORL sets it, so no ANL is needed
        orl  a, #0xF0
        movx @dptr, a
        ljmp 00983$
    00995$:
        mov  a, #0xFF                   ; the even pixel through to the odd: the whole byte
        movx @dptr, a
        ljmp 00983$
    00996$:
        movx a, @dptr                   ; the odd pixel alone
        orl  a, #0x0F
        movx @dptr, a
        ljmp 00983$

        ; ---- the run spans more than one byte ----
    00997$:
        mov  r1, a                      ; how many bytes from the left end to the right
        mov  a, r2
        jnb  acc.7, 00998$
        movx a, @dptr                   ; the left end starts on the odd pixel
        orl  a, #0x0F
        movx @dptr, a
        inc  dptr
        sjmp 00999$
    00998$:
        mov  a, #0xFF
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
    00999$:
        ; ---- the bytes strictly between the two ends: store and step in one instruction ----
        dec  r1
        mov  a, r1
        jz   00981$
        mov  a, #0xFF
    00980$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r1, 00980$
    00981$:
        mov  a, r3
        jb   acc.7, 00982$
        movx a, @dptr                   ; the right end stops on the even pixel
        orl  a, #0xF0
        movx @dptr, a
        sjmp 00983$
    00982$:
        mov  a, #0xFF
        movx @dptr, a
    00986$:                             ; the ends came out reversed: paint nothing, keep advancing
    00983$:
        ; DJNZ reaches 127 bytes and the top of the loop is further than that, so it jumps to a
        ; trampoline three bytes away that does the long jump. Two instructions a wire, not four.
        djnz r7, 00984$
        sjmp 00990$
    00984$:
        ljmp 00992$
    00990$:
        anl  _XBUS_AUX, #0xFE           ; the line pointer goes back once, at the end
    __endasm;
}

/* ---------------------------------------------------------------- retiring, in assembly
 * ONE QUESTION PER ACTIVE WIRE PER LINE: has this one finished? Everything else about a wire is
 * asked only when it is admitted or when it draws, but this is asked two hundred times a field for
 * every wire on the screen, so it is the cheapest loop in the program and it is written out.
 *
 * A wire that has finished is replaced by the LAST one rather than closing the gap, because
 * nothing here depends on the order — the drawing loop paints them in whatever order they sit in,
 * and admission appends. So a retirement is one five-byte move, and the record moved into the gap
 * is examined next, which is why the pointer does not advance on that path.
 *
 * THE COUNTER COUNTS BOTH OUTCOMES. Surviving advances the cursor and retiring shrinks the table,
 * and each reduces "records left to look at" by exactly one, so a single DJNZ closes both paths.
 *
 * MUL AB IS A HARDWARE INSTRUCTION AND IS ALLOWED HERE. What the producer interrupt must not call
 * is SDCC's __mulint, whose arguments live in the overlay the main path is using. */
static void torus_retire_wires(void)
{
    __asm
        mov  a, _active_count
        jz   00979$
        mov  r7, a                      ; records left to look at
        dec  a
        mov  _retire_last, a            ; ... and the index of the last one
        mov  b, #ACTIVE_STATE_BYTES_FOR_ASSEMBLER
        mul  ab                         ; times the stride is the offset of the last record
        add  a, #_active_state
        mov  r1, a                      ; the source when a gap has to be filled
        mov  r0, #_active_state         ; the record being examined
        mov  dptr, #_active_bottom      ; and its bottom row, outside, walked in step
    00970$:
        movx a, @dptr
        clr  c
        subb a, _render_line            ; bottom - line: zero or borrow means the wire has finished
        jz   00972$
        jc   00972$
        mov  a, r0                      ; it survives: step over the record
        add  a, #ACTIVE_STATE_BYTES_FOR_ASSEMBLER
        mov  r0, a
        inc  dptr
        djnz r7, 00970$
        sjmp 00979$
    00972$:
        ; ---- THE BOTTOM ROW FIRST, through the second data pointer. The first one is resting on
        ;      this slot and must stay there, so the bottom row of the last record is addressed
        ;      with DPTR1 and written back through DPTR0, and neither is reloaded. ----
        orl  _XBUS_AUX, #0x01
        mov  dptr, #_active_bottom
        mov  a, _retire_last
        add  a, dpl
        mov  dpl, a
        clr  a
        addc a, dph
        mov  dph, a
        movx a, @dptr                   ; active_bottom[last]
        anl  _XBUS_AUX, #0xFE
        movx @dptr, a                   ; -> active_bottom[this]
        dec  _retire_last
        ; ---- then the four bytes inside, copied forward and the pointers walked back ----
        mov  a, @r1
        mov  @r0, a
        inc  r0
        inc  r1
        mov  a, @r1
        mov  @r0, a
        inc  r0
        inc  r1
        mov  a, @r1
        mov  @r0, a
        inc  r0
        inc  r1
        mov  a, @r1
        mov  @r0, a
        mov  a, r0                      ; R0 back to the slot, which now holds the moved record
        add  a, #(0 - (ACTIVE_STATE_BYTES_FOR_ASSEMBLER - 1))
        mov  r0, a
        mov  a, r1                      ; R1 back one whole record: the new last
        add  a, #(0 - (ACTIVE_STATE_BYTES_FOR_ASSEMBLER + ACTIVE_STATE_BYTES_FOR_ASSEMBLER - 1))
        mov  r1, a
        dec  _active_count
        djnz r7, 00970$
    00979$:
    __endasm;
}

static void render_torus_line(void)
{
    if(tv_ring_line == 0u){
        active_count = 0u; next_row_entry = 0u;
        draw_wire_base = draw_bank ? TORUS_WIRE_MAX : 0u;
    }

    /* BYTES 0 TO TORUS_CLEAR_END - 1 (120 of the line's 160), which is the label's corner and the
     * mesh's window in one span; the bytes to its right are never written, so they stay the blank
     * level the slot was built with. The account below is of why the span was widened from the
     * window alone. Clearing only TORUS_CLEAR_FIRST_BYTE..TORUS_CLEAR_LAST_BYTE is
     * sound on the geometry — the projection was checked against 4,472 poses and never leaves
     * pixels 91..227, which is bytes 45..113 — and it is worth 1.66 late lines a field. But the
     * screen grew solid bright bands at exactly the window edges, which means something IS writing
     * outside it, and a clear that only covers the window can never take that back. Full width
     * until the counter below says what. */
    clear_picture_line();

    if(render_line >= LABEL_TOP && render_line < (LABEL_TOP + LABEL_HEIGHT))
        render_standard_label();

    torus_retire_wires();
    /* EVERY WIRE MUST BE GONE BY THE FOOT OF THE PICTURE. A projected row is at most 80 lines from
     * the centre, so no wire can still be active on the last line; if this is not zero, wires are
     * failing to retire, and a wire that never retires keeps advancing its column every line and
     * marches off the side of the picture — which is exactly what a bright band at the edge is. */
    if(render_line == (PICTURE_LINES - 1u)) render_active_at_foot = active_count;
    /* the admission cursor picks up where the survivors end, and nothing below multiplies */
    state_last = (uint8_t)(active_count * ACTIVE_STATE_BYTES);

    while(next_row_entry < torus_wire_count[draw_bank]
       && wire_row_top[draw_wire_base + torus_row_order[draw_wire_base + next_row_entry]]
          <= render_line){
        admit_index = torus_row_order[draw_wire_base + next_row_entry];
        next_row_entry++;
        if(render_line >= wire_row_bottom[draw_wire_base + admit_index]) continue;
        if(active_count >= TORUS_ACTIVE_MAX){ render_dropped_line++; render_dropped++; continue; }
        /* the build has already put the start and the step in byte-column form, so admission is a
         * copy and nothing is converted here */
        active_state[state_last + ACTIVE_ERROR]  = wire_start_error[draw_wire_base + admit_index];
        active_state[state_last + ACTIVE_COLUMN] = wire_start_column[draw_wire_base + admit_index];
        active_state[state_last + ACTIVE_STEP_FRACTION] =
            wire_step_fraction[draw_wire_base + admit_index];
        active_state[state_last + ACTIVE_STEP_WHOLE] = wire_step_whole[draw_wire_base + admit_index];
        active_bottom[active_count] = wire_row_bottom[draw_wire_base + admit_index];
        state_last = (uint8_t)(state_last + ACTIVE_STATE_BYTES);
        active_count++;
    }
    /* THE PEAK IS WHAT THE LINE ASKED FOR, NOT WHAT IT GOT. Taking this after the cap had already
     * turned wires away, it could never read higher than TORUS_ACTIVE_MAX — so it reported the
     * ceiling and called it the requirement, and a cap that was three short of what the mesh needs
     * looked like a cap that fitted. Counting the refusals is what makes the number mean something,
     * and render_dropped over a whole rotation is the test that the cap is now high enough. */
    render_demand = (uint8_t)(active_count + render_dropped_line);
    if(render_demand > render_worst_active) render_worst_active = render_demand;
    render_dropped_line = 0u;

    /* A BISECTION, NOT A FEATURE. Build with TORUS_PAINT=0 and the torus scene advances its wires
     * and draws nothing at all. The bands at the edges either follow the paint or they do not, and
     * that is one flash rather than another day of reading the listing. */
#if TORUS_PAINT
    torus_draw_wires();
#endif
}

void tv_ring_render(void)
{
    render_line = (uint8_t)tv_ring_line;
    if(tv_ring_line == 0u && bank_pending){ draw_bank ^= 1u; bank_pending = 0u; }
    render_torus_line();
}

/* ================================================================== the model, in main()
 * Multiply, divide, everything: this is not in an interrupt. */
static __xdata uint8_t pose_angle_x, pose_angle_y;
/* the fractional part of each angle, so a turn rate need not be a whole step per frame */
static __xdata uint16_t angle_fraction_x, angle_fraction_y;
static __xdata uint8_t build_index;
static __xdata uint16_t build_frames;
static __xdata int16_t sin_x, cos_x, sin_y, cos_y;
static __xdata int16_t rotated_x, rotated_y, rotated_z, depth, area;
static __xdata uint8_t project_scale;
static __xdata int16_t from_pixel, from_line, to_pixel, to_line, span_rows;


static void pose_sines(void)
{
    sin_x = tb_sine[pose_angle_x]; cos_x = tb_sine[(uint8_t)(pose_angle_x + TB_SINE_COS_QUARTER)];
    sin_y = tb_sine[pose_angle_y]; cos_y = tb_sine[(uint8_t)(pose_angle_y + TB_SINE_COS_QUARTER)];
}

/* ---- the torus ---- */
static __xdata uint8_t torus_count, ring_index, tube_index;
/* the first vertex of this ring and of the next one, carried round rather than multiplied out */
static __xdata uint8_t ring_base, ring_next_base;
/* ONE BIT PER QUAD, EIGHT TO A RING. An edge has to ask about the quad on the other side of
 * it, so visibility is settled for the whole mesh before any wire is built. Twelve bytes. */
static __xdata uint8_t ring_visible[TORUS_RING_SEGMENTS];
static __xdata uint8_t ring_previous, quad_bit, visible_now;

/* ONE BYTE EACH. The generator proves a vertex cannot project further than TORUS_SCREEN_REACH from
 * the axis, so both coordinates sit inside a byte with room to spare. Sixteen bits halved the
 * scratch space and doubled the external memory traffic for every coordinate the build touches. */
static __xdata uint8_t torus_pixel[TORUS_VERTICES], torus_row[TORUS_VERTICES];

/* K ROTATED, TIMES THE TWO MULTIPLES THE TUBE EVER ASKS FOR. K does not change round the mesh, so
 * these are six products for the whole pose. */
static __xdata int16_t up_radius_x, up_radius_y, up_radius_z;
static __xdata int16_t up_diagonal_x, up_diagonal_y, up_diagonal_z;
/* the same three multiples of THIS ring direction: nine products, once per ring */
static __xdata int16_t ring_centre_x, ring_centre_y, ring_centre_z;
static __xdata int16_t ring_radius_x, ring_radius_y, ring_radius_z;
static __xdata int16_t ring_diagonal_x, ring_diagonal_y, ring_diagonal_z;

/* ROTATION, SPECIALISED TO THE TWO VECTORS THIS SHAPE ACTUALLY ROTATES. The general routine does
 * eight multiplies because it must assume all three components are non-zero. A ring direction lies
 * in the plane, so its z is zero and two of the eight are multiplications by nothing; K is the z
 * axis, so four of them are. Thirteen vectors a pose went from 104 multiplies to 76. */
static void rotate_ring_direction(int16_t x, int16_t y)   /* ... of a vector whose z is zero */
{
    rotated_y = (int16_t)((y * cos_x) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)((y * sin_x) >> TB_SINE_SHIFT);
    rotated_x = (int16_t)(((x * cos_y) + (rotated_z * sin_y)) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)(((rotated_z * cos_y) - (x * sin_y)) >> TB_SINE_SHIFT);
}

static void rotate_up_axis(void)                          /* ... of (0, 0, TORUS_Q7) */
{
    rotated_y = (int16_t)((-(int16_t)TORUS_Q7 * sin_x) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)(((int16_t)TORUS_Q7 * cos_x) >> TB_SINE_SHIFT);
    rotated_x = (int16_t)((rotated_z * sin_y) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)((rotated_z * cos_y) >> TB_SINE_SHIFT);
}

/* ONE VERTEX: the rotated position is already in rotated_x/y/z, so this is the projection alone.
 * It is a call rather than eight copies of itself because the eight tube segments below differ
 * only in which multiples they add. */
static void torus_place_vertex(void)
{
    /* THE DEPTH INDEX CANNOT LEAVE THE TABLE: it is the rotated depth offset by the mesh's own
     * extent, and the table is that long by construction. Both clamps were unreachable. */
    depth = (int16_t)(rotated_z + TORUS_EXTENT);
    project_scale = torus_project[depth];      /* fetched once, used for both axes */
    torus_pixel[build_index] = (uint8_t)(CENTRE_PIXEL
        + (int16_t)((rotated_x * project_scale) >> TORUS_PROJECT_SHIFT));
    /* the vertical squash is a table, not a division: see gen_torus.py */
    torus_row[build_index] = (uint8_t)(CENTRE_LINE
        + torus_vertical[(int16_t)((rotated_y * project_scale) >> TORUS_PROJECT_SHIFT)
                         + TORUS_SCREEN_REACH]);
    build_index++;
}

/* the tube is walked by hand, so the shape of the walk is fixed by the segment count */
_Static_assert(TORUS_TUBE_SEGMENTS == 8u,
               "the unrolled tube below is written for eight segments; see gen_torus.py");

/* THIRTEEN VECTORS, NOT NINETY-SIX, AND THEN ADDITION RATHER THAN MULTIPLICATION.
 *
 * Rotation is linear, so rotating a vertex is the same as rotating the ring direction U and the
 * axis K and combining them with the coefficients baked for its tube angle. Over eight tube
 * segments those coefficients are only ever R, R +/- r, R +/- d against U and 0, +/- r, +/- d
 * against K, so a ring needs nine products and the pose needs six, and every one of the ninety-six
 * vertices is then three additions. The generator checks that this reproduces the eight coefficient
 * pairs it replaced exactly, so the picture is unchanged.
 *
 * THE RING IS PROJECTED AS IT IS ROTATED. Holding all twelve rotated directions first cost three
 * arrays of twelve sixteen-bit values and an external read of each of them for every vertex; a ring
 * is finished with before the next one starts, so nothing needs to be kept. */
static void torus_project_vertices(void)
{
    pose_sines();
    rotate_up_axis();
    up_radius_x   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_x);
    up_radius_y   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_y);
    up_radius_z   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_z);
    up_diagonal_x = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_x);
    up_diagonal_y = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_y);
    up_diagonal_z = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_z);

    /* THE VERTEX INDEX IS A COUNT, NOT A PRODUCT. It was ring * TUBE_SEGMENTS + tube, recomputed
     * ninety-six times a pose for a value that goes up by one each time round. */
    build_index = 0u;
    for(ring_index = 0u; ring_index < TORUS_RING_SEGMENTS; ring_index++){
        rotate_ring_direction(torus_ring[ring_index].x, torus_ring[ring_index].y);
        ring_centre_x   = (int16_t)(TORUS_RING_RADIUS   * rotated_x);
        ring_centre_y   = (int16_t)(TORUS_RING_RADIUS   * rotated_y);
        ring_centre_z   = (int16_t)(TORUS_RING_RADIUS   * rotated_z);
        ring_radius_x   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_x);
        ring_radius_y   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_y);
        ring_radius_z   = (int16_t)(TORUS_TUBE_RADIUS   * rotated_z);
        ring_diagonal_x = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_x);
        ring_diagonal_y = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_y);
        ring_diagonal_z = (int16_t)(TORUS_TUBE_DIAGONAL * rotated_z);

        /* theta 0: the outside of the tube, level with the ring */
        rotated_x = (int16_t)((ring_centre_x + ring_radius_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y + ring_radius_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z + ring_radius_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 1: forty-five degrees up and out */
        rotated_x = (int16_t)((ring_centre_x + ring_diagonal_x + up_diagonal_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y + ring_diagonal_y + up_diagonal_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z + ring_diagonal_z + up_diagonal_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 2: the top of the tube, directly above the ring */
        rotated_x = (int16_t)((ring_centre_x + up_radius_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y + up_radius_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z + up_radius_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 3: forty-five degrees up and in */
        rotated_x = (int16_t)((ring_centre_x - ring_diagonal_x + up_diagonal_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y - ring_diagonal_y + up_diagonal_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z - ring_diagonal_z + up_diagonal_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 4: the inside of the tube, level with the ring */
        rotated_x = (int16_t)((ring_centre_x - ring_radius_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y - ring_radius_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z - ring_radius_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 5: forty-five degrees down and in */
        rotated_x = (int16_t)((ring_centre_x - ring_diagonal_x - up_diagonal_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y - ring_diagonal_y - up_diagonal_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z - ring_diagonal_z - up_diagonal_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 6: the bottom of the tube */
        rotated_x = (int16_t)((ring_centre_x - up_radius_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y - up_radius_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z - up_radius_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
        /* theta 7: forty-five degrees down and out */
        rotated_x = (int16_t)((ring_centre_x + ring_diagonal_x - up_diagonal_x) >> TORUS_Q7_SHIFT);
        rotated_y = (int16_t)((ring_centre_y + ring_diagonal_y - up_diagonal_y) >> TORUS_Q7_SHIFT);
        rotated_z = (int16_t)((ring_centre_z + ring_diagonal_z - up_diagonal_z) >> TORUS_Q7_SHIFT);
        torus_place_vertex();
    }
}
static __xdata uint8_t vertex_a0, vertex_a1, vertex_b0, sort_i;
/* the quad's three corners, read once each */
static __xdata uint8_t corner_pixel_a0, corner_row_a0, corner_pixel_a1, corner_row_a1;
static __xdata uint8_t corner_pixel_b0, corner_row_b0;
static __xdata uint8_t row_key, row_temp;
/* one counter per picture row for the counting sort: the keys are screen rows, so the range is the
 * picture height and nothing larger */
#define TORUS_ROW_BUCKETS  PICTURE_LINES
static __xdata uint8_t row_bucket[TORUS_ROW_BUCKETS];
/* the edge under construction; only the step and the start survive the call now that nothing
 * clips, so the row range goes straight into the wire table */
static __xdata int16_t edge_out_start, edge_out_step;
/* the horizontal span of the edge, kept signed and divided as a magnitude: see torus_wire */
static __xdata int16_t edge_delta;
/* wires the builder refused because an end fell outside the cleared window; must stay zero */
static __xdata uint16_t build_outside;
static __xdata uint16_t byte_position;
static __xdata int16_t byte_step;

/* ---- the cull's multiply, which is the one the 8051 has an instruction for ----
 *
 * MUL AB is an 8-by-8 hardware multiply, and the cross product that decides whether a quad faces
 * the eye is made of differences between neighbouring corners of ONE quad — never of absolute
 * screen positions. gen_torus.py derives how far apart two adjacent vertices can land
 * (TORUS_ADJACENT_MAX, from the mesh chord, the focal length and the eye distance) and the
 * assertion below is what licenses eight bits: if the mesh ever grows past it the build stops.
 *
 * MUL AB is unsigned, so the signs come off the operands and go back on the product. That is about
 * fifteen instructions against SDCC's __mulint, a 16-by-16 library routine, for a product whose
 * inputs never needed sixteen bits. */
_Static_assert(TORUS_ADJACENT_MAX <= 127,
               "a quad edge can cross more pixels than an eight-bit multiply can take");
static __data int8_t  cross_a, cross_b;
static __data int16_t cross_out;
static void cross_multiply(void)
{
    __asm
        mov  r7, #0x00                  ; counts how many operands were negative
        mov  a, _cross_a
        jnb  acc.7, 00961$
        cpl  a
        inc  a
        inc  r7
    00961$:
        mov  r6, a                      ; the magnitude of the first
        mov  a, _cross_b
        jnb  acc.7, 00962$
        cpl  a
        inc  a
        inc  r7
    00962$:
        mov  b, ar6
        mul  ab                         ; B:A = the two magnitudes multiplied
        mov  r5, b                      ; the high half
        xch  a, r7                      ; A = how many were negative, R7 = the low half
        jnb  acc.0, 00963$              ; one of them, and only one, means a negative product
        mov  a, r7
        cpl  a
        add  a, #0x01
        mov  _cross_out, a
        mov  a, r5
        cpl  a
        addc a, #0x00
        mov  (_cross_out + 1), a
        sjmp 00964$
    00963$:
        mov  _cross_out, ar7
        mov  (_cross_out + 1), ar5
    00964$:
    __endasm;
}

/* THE QUAD'S CORNERS ARE READ ONCE, IN THE BUILD LOOP, AND HANDED HERE IN THESE. They used to be
 * fetched by index — once for the cull and again inside this function for each of the two wires —
 * which read the same external byte three times over. */
static __xdata uint8_t wire_from_pixel, wire_from_row, wire_to_pixel, wire_to_row;

static void torus_wire(void)
{
    if(torus_count >= TORUS_WIRE_MAX) return;
    from_pixel = wire_from_pixel; from_line = wire_from_row;
    to_pixel   = wire_to_pixel;   to_line   = wire_to_row;
    if(to_line < from_line){
        span_rows = from_line; from_line = to_line; to_line = span_rows;
        span_rows = from_pixel; from_pixel = to_pixel; to_pixel = span_rows;
    }
    span_rows = (int16_t)(to_line - from_line);
    /* A FLAT EDGE IS STILL AN EDGE, AND THIS USED TO THROW IT AWAY. An edge whose two ends land on
     * the same screen row spans no rows, and the guard that followed — to_line <= from_line, return
     * — dropped it entirely. Exhaustively that is 6 edges a pose on average and 32 at worst, and
     * because an edge passes THROUGH horizontal as the mesh turns, each one winks out and back:
     * the last of the popping. Giving it a single row of its own draws it as the horizontal run it
     * is, from one end to the other, which is exactly what the step over one row already computes.
     * A row is at most 180 here, so the extra row cannot leave the picture. */
    if(span_rows == 0){
        span_rows = 1;
        to_line = (int16_t)(from_line + 1);
    }
    /* SIXTEEN BITS, NOT THIRTY-TWO. The widest an edge can be is TORUS_DELTA_MAX, so the numerator
     * is at most that shifted by six, which the assertion at the head of this file holds inside a
     * signed sixteen-bit value. The 32-bit form cost a library division about a hundred times a
     * frame for a quantity that was never close to needing it.
     *
     * AND THE SIGN IS TAKEN OFF BY HAND, BECAUSE SDCC DIVIDED IT UNSIGNED. Written as one signed
     * expression — every operand an int16_t — the compiler emitted `lcall __divuint`. A wire
     * running leftward has a negative numerator, so -8704 went in as 56832, and 56832/3 is 18944
     * where -2901 was wanted: a step of -11 byte columns came out as -108, or +120, or 127. The
     * wire then marched off the side of the picture and painted the one part of the line no scene
     * ever rewrites, so a single bad wire left a permanent bright band at the edge.
     *
     * Dividing magnitudes and re-applying the sign is correct whichever helper the compiler
     * reaches for, which is the point: this does not depend on getting SDCC to agree. */
    if(span_rows > 0){
        edge_delta = (int16_t)(to_pixel - from_pixel);
        if(edge_delta < 0)
            edge_out_step = (int16_t)-(int16_t)(((uint16_t)(-edge_delta) << FIXED_SHIFT)
                                                / (uint16_t)span_rows);
        else
            edge_out_step = (int16_t)(((uint16_t)edge_delta << FIXED_SHIFT)
                                      / (uint16_t)span_rows);
    } else {
        edge_out_step = 0;
    }
    /* NO CLIPPING. The torus cannot leave the picture — the assertions say so — so an edge always
     * begins exactly on its own integer pixel and ends on its own row. */
    edge_out_start = (int16_t)(from_pixel << FIXED_SHIFT);
    /* BOTH ENDS INSIDE THE WINDOW THE CLEAR TAKES BACK, SETTLED ONCE HERE. A wire moves
     * monotonically between its two ends, and the run it paints on a line goes from where it is to
     * where it will be on the next — so bounding the ends bounds every byte it can ever touch. The
     * paint loop used to test this for every wire on every line: about six thousand tests a field
     * to settle something that can be settled a hundred and thirty-six times a field, here, in the
     * builder that has time to spare.
     *
     * It is not decoration. The app owns 160 bytes of a 230-byte ring line, and a byte written
     * outside the cleared window is never rewritten by anything, so one bad wire leaves a permanent
     * bright band — which is exactly what an unsigned divide once did here. gen_torus.py derives
     * that a vertex cannot project further than TORUS_SCREEN_REACH from the axis, so this can only
     * fire if that derivation is wrong, and the counter is how we would learn that rather than by
     * looking at the screen a day later. */
    if((uint8_t)(from_pixel >> 1) < TORUS_WIRE_FIRST
    || (uint8_t)(from_pixel >> 1) >= TORUS_WIRE_END
    || (uint8_t)(to_pixel   >> 1) < TORUS_WIRE_FIRST
    || (uint8_t)(to_pixel   >> 1) >= TORUS_WIRE_END){
        build_outside++;
        return;
    }
    wire_row_top[build_wire_base + torus_count]    = (uint8_t)from_line;
    wire_row_bottom[build_wire_base + torus_count] = (uint8_t)to_line;
    /* CONVERT ONCE, HERE, NOT TWO HUNDRED TIMES IN THE RENDERER. The edge arrives in sixty-fourths
     * of a pixel; the renderer wants byte columns, and a byte is two pixels, so a byte is a hundred
     * and twenty-eight of those units. Doubling puts the column in the high byte and the fraction
     * in the low one, which is exactly the form the per-line add needs.
     *
     * The whole part of the step is a signed byte, so a wire crossing more than 127 byte columns in
     * one row is clamped. That is a wire within half a degree of horizontal; it still draws 254
     * pixels of run, and the alternative is a step that wraps and throws the wire across the
     * screen. */
    byte_position = (uint16_t)((uint16_t)edge_out_start << 1);
    wire_start_column[build_wire_base + torus_count] = (uint8_t)(byte_position >> 8);
    wire_start_error[build_wire_base + torus_count]  = (uint8_t)byte_position;
    /* no clamp: the assertion at the head of this file proves this cannot overflow */
    byte_step = (int16_t)(edge_out_step << 1);
    wire_step_whole[build_wire_base + torus_count]    = (uint8_t)(byte_step >> 8);
    wire_step_fraction[build_wire_base + torus_count] = (uint8_t)byte_step;
    torus_count++;
}

static void torus_build(void)
{
    torus_project_vertices();

    /* WHICH QUADS FACE THE EYE, SETTLED FIRST, because an edge belongs to two of them.
     *
     * Emitting an edge only from the quad that owns it drops it whenever that quad turns away —
     * even though the quad on the other side is still facing you and the edge is on the silhouette
     * of what you can see. Over all 65,536 poses that loses 17.8 edges on average and 22 at worst,
     * about a sixth of the mesh, and they wink in and out as quads cross the back-face test. That
     * is what the popping was, once the active-wire cap had been fixed. */
    ring_base = 0u;
    ring_next_base = TORUS_TUBE_SEGMENTS;
    for(ring_index = 0u; ring_index < TORUS_RING_SEGMENTS; ring_index++){
        visible_now = 0u;
        quad_bit = 1u;
        for(tube_index = 0u; tube_index < TORUS_TUBE_SEGMENTS; tube_index++){
            vertex_a0 = (uint8_t)(ring_base + tube_index);
            vertex_a1 = (uint8_t)(ring_next_base + tube_index);
            vertex_b0 = (uint8_t)(ring_base + ((tube_index + 1u) & TORUS_TUBE_WRAP));
            corner_pixel_a0 = torus_pixel[vertex_a0]; corner_row_a0 = torus_row[vertex_a0];
            corner_pixel_a1 = torus_pixel[vertex_a1]; corner_row_a1 = torus_row[vertex_a1];
            corner_pixel_b0 = torus_pixel[vertex_b0]; corner_row_b0 = torus_row[vertex_b0];
            /* TURNED AWAY? The cross product of two edges leaving one corner. It asks the same
             * question as the shoelace over all four but from DIFFERENCES, which are small and
             * exact; multiplying absolute screen coordinates passes a signed 16-bit value at this
             * size, and shifting them down first throws away the very difference the sign rests on. */
            cross_a = (int8_t)(corner_pixel_a1 - corner_pixel_a0);
            cross_b = (int8_t)(corner_row_b0   - corner_row_a0);
            cross_multiply();
            area = cross_out;
            cross_a = (int8_t)(corner_pixel_b0 - corner_pixel_a0);
            cross_b = (int8_t)(corner_row_a1   - corner_row_a0);
            cross_multiply();
            area = (int16_t)(area - cross_out);
            if(area > 0) visible_now |= quad_bit;
            quad_bit = (uint8_t)(quad_bit << 1);
        }
#if !TORUS_CULL
        visible_now = 0xFFu;             /* the switch keeps every quad, and so every edge */
#endif
        ring_visible[ring_index] = visible_now;
        ring_base = ring_next_base;
        ring_next_base = (uint8_t)(ring_next_base + TORUS_TUBE_SEGMENTS);
        if(ring_next_base >= TORUS_VERTICES) ring_next_base = 0u;
    }

    torus_count = 0u;
    ring_previous = ring_visible[TORUS_RING_SEGMENTS - 1u];   /* ring 0's tube edges border ring 11 */
    /* THE FOUR CORNERS OF A QUAD ARE ARITHMETIC, NOT A TABLE. A quad is the patch between ring phi
     * and phi+1 and tube theta and theta+1, and a vertex index is ring base plus tube offset, so
     * the corners are two bases and two offsets — see gen_torus.py, which no longer emits a quad
     * table at all. The ring base is carried and wrapped once a ring; the tube offset wraps with a
     * mask because the tube count is a power of two. */
    ring_base = 0u;
    ring_next_base = TORUS_TUBE_SEGMENTS;
    for(ring_index = 0u; ring_index < TORUS_RING_SEGMENTS; ring_index++){
        for(tube_index = 0u; tube_index < TORUS_TUBE_SEGMENTS; tube_index++){
            vertex_a0 = (uint8_t)(ring_base + tube_index);                            /* (phi,   theta)   */
            vertex_a1 = (uint8_t)(ring_next_base + tube_index);                        /* (phi+1, theta)   */
            vertex_b0 = (uint8_t)(ring_base + ((tube_index + 1u) & TORUS_TUBE_WRAP));  /* (phi,   theta+1) */
            /* SIX EXTERNAL READS FOR THE WHOLE QUAD, and everything below works from them */
            corner_pixel_a0 = torus_pixel[vertex_a0]; corner_row_a0 = torus_row[vertex_a0];
            corner_pixel_a1 = torus_pixel[vertex_a1]; corner_row_a1 = torus_row[vertex_a1];
            corner_pixel_b0 = torus_pixel[vertex_b0]; corner_row_b0 = torus_row[vertex_b0];

            /* EACH EDGE IS STILL EMITTED EXACTLY ONCE, from the quad whose (ring, tube) names it,
             * so the mesh is covered and never doubled. What has changed is the test: the edge
             * survives if EITHER of the two quads sharing it faces the eye.
             *
             * The ring-direction edge from (r,t) to (r+1,t) is shared with the quad at (r, t-1) —
             * the tube neighbour on the same ring. The tube-direction edge from (r,t) to (r,t+1) is
             * shared with the quad at (r-1, t) — the same tube position on the ring before. Both
             * wrap, the tube with a mask because its count is a power of two, the ring with a
             * compare because twelve is not. */
            quad_bit = (uint8_t)(1u << tube_index);
            visible_now = (uint8_t)(ring_visible[ring_index] & quad_bit);

            if(visible_now
            || (ring_visible[ring_index] & (uint8_t)(1u << ((tube_index + TORUS_TUBE_WRAP)
                                                            & TORUS_TUBE_WRAP)))){
                wire_from_pixel = corner_pixel_a0; wire_from_row = corner_row_a0;
                wire_to_pixel   = corner_pixel_a1; wire_to_row   = corner_row_a1;
                torus_wire();
            }
            if(visible_now || (ring_previous & quad_bit)){
                wire_from_pixel = corner_pixel_a0; wire_from_row = corner_row_a0;
                wire_to_pixel   = corner_pixel_b0; wire_to_row   = corner_row_b0;
                torus_wire();
            }
        }
        ring_previous = ring_visible[ring_index];
        ring_base = ring_next_base;
        ring_next_base = (uint8_t)(ring_next_base + TORUS_TUBE_SEGMENTS);
        if(ring_next_base >= TORUS_VERTICES) ring_next_base = 0u;   /* the last ring closes on the first */
    }
    torus_wire_count[build_bank] = torus_count;

    /* IN ROW ORDER, BY COUNTING RATHER THAN BY COMPARING. The insertion sort here cost about two
     * and a half thousand comparisons and as many shifts per pose, nearly all of them reads and
     * writes of external memory, to order a hundred items whose key is a screen row. A counting
     * sort touches each wire twice and each row once.
     *
     * IT IS STABLE, AND THAT MATTERS. The insertion sort shifted only on a strict greater-than, so
     * wires sharing a row kept their build order, which is far-to-near. Walking the wires backwards
     * on the output pass preserves exactly that, so the picture does not change. */
    for(sort_i = 0u; sort_i < TORUS_ROW_BUCKETS; sort_i++) row_bucket[sort_i] = 0u;
    for(sort_i = 0u; sort_i < torus_count; sort_i++)
        row_bucket[wire_row_top[build_wire_base + sort_i]]++;
    row_key = 0u;
    for(sort_i = 0u; sort_i < TORUS_ROW_BUCKETS; sort_i++){
        row_key = (uint8_t)(row_key + row_bucket[sort_i]);
        row_bucket[sort_i] = row_key;              /* now the end of each row's run */
    }
    sort_i = torus_count;
    while(sort_i != 0u){
        sort_i--;
        row_temp = wire_row_top[build_wire_base + sort_i];
        row_bucket[row_temp]--;
        torus_row_order[build_wire_base + row_bucket[row_temp]] = sort_i;
    }
}
/* ================================================================== telemetry */
#define REPORT_PACKET_BYTES  CH559_TELEMETRY_ENDPOINT_SIZE
static __xdata uint8_t report_packet[REPORT_PACKET_BYTES];
static __xdata uint8_t report_offset;
static __xdata uint16_t last_report_field;

static void report_put16(uint16_t value)
{
    report_packet[report_offset++] = (uint8_t)value;
    report_packet[report_offset++] = (uint8_t)(value >> 8);
}

static void report_build(void)
{
    report_offset = 0u;
    report_put16(tv_ring_late_lines);
    report_put16(tv_ring_fields);
    report_packet[report_offset++] = tv_ring_picture_bytes;
    report_packet[report_offset++] = render_worst_active;
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);
    report_packet[report_offset++] = torus_wire_count[draw_bank];
    report_packet[report_offset++] = shown_standard;
    report_packet[report_offset++] = render_active_at_foot;
    report_put16(render_dropped);
    report_put16(build_outside);
    report_packet[report_offset++] = active_count;
    while(report_offset < REPORT_PACKET_BYTES) report_packet[report_offset++] = 0u;
}

/* ================================================================== main */
/* THE WHOLE OF THE VIDEO IS THIS CALL: the module programs the clock, rebuilds the templates and
 * the slots, centres the picture in the standard's window and restarts the scan. This program only
 * says how big a picture it wants and which standard to show it in. */
static void apply_standard(void)
{
    tv_ring_start(0u, shown_standard);
    if(shown_standard == TV_RING_STANDARD_PAL){
        label_letters = 3u;                            /* P A L */
        turn_rate_y = PAL_TURN_RATE(TURN_RATE_Y);
        turn_rate_x = PAL_TURN_RATE(TURN_RATE_X);
    } else {
        label_letters = LABEL_LETTERS_MAX;             /* N T S C */
        turn_rate_y = TURN_RATE_Y;
        turn_rate_x = TURN_RATE_X;
    }
}

void main(void)
{
    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();
#ifdef TORUS_STANDARD
    shown_standard = TORUS_STANDARD;
#else
    shown_standard = TV_RING_STANDARD_NTSC;
#endif
    apply_standard();

    pose_angle_x = TB_SINE_STEPS / 9u; pose_angle_y = TB_SINE_STEPS / 16u;
    draw_bank = 0u; build_bank = 0u;
    /* THE BASE MUST FOLLOW THE BANK FROM THE FIRST BUILD, and the loop only sets it after the
     * flip, so the first pose needs it set here or it writes its wires into one bank and records
     * their count against the other. */
    build_wire_base = 0u;
    torus_build();                      /* the first pose into the bank already being drawn */
    build_bank = 1u;
    build_wire_base = TORUS_WIRE_MAX;

    ch559_telemetry_init();
    standard_tick_mark = tv_ring_ticks;
    for(;;){
#ifndef TORUS_STANDARD
        /* THE STANDARD CLOCK COUNTS SECONDS ONE AT A TIME. The ring's tick counter is sixteen bits
         * at 18 750 a second, so it wraps every three and a half seconds and a ten-second interval
         * cannot be measured as one difference. */
        if((uint16_t)(tv_ring_ticks - standard_tick_mark) >= tv_ring_ticks_per_second){
            standard_tick_mark = (uint16_t)(standard_tick_mark + tv_ring_ticks_per_second);
            if(++standard_seconds >= STANDARD_SECONDS){
                standard_seconds = 0u;
                shown_standard = (uint8_t)(shown_standard ^ 1u);
                apply_standard();
                standard_tick_mark = tv_ring_ticks;
            }
        }
#endif
        if(!bank_pending){
            angle_fraction_y = (uint16_t)(angle_fraction_y + turn_rate_y);
            pose_angle_y = (uint8_t)(pose_angle_y + (uint8_t)(angle_fraction_y >> 8));
            angle_fraction_y &= 0x00FFu;
            angle_fraction_x = (uint16_t)(angle_fraction_x + turn_rate_x);
            pose_angle_x = (uint8_t)(pose_angle_x + (uint8_t)(angle_fraction_x >> 8));
            angle_fraction_x &= 0x00FFu;
            torus_build();
            build_bank ^= 1u;
            build_wire_base = build_bank ? TORUS_WIRE_MAX : 0u;
            bank_pending = 1u;
            build_frames++;
        }
        /* ONE PACKET A FIELD, NOT AS FAST AS THE LOOP CAN GO. Posting flat out asks the USB
         * interrupt to run thousands of times a second, and it shares the low interrupt level with
         * the producer — which in this program is drawing a torus and wants most of every line. The
         * USB interrupt was being starved, the host gave up, and the telemetry stopped inside a
         * second while the picture carried on perfectly. A field is sixty times a second, which is
         * more than enough to watch a counter and a small fraction of the interrupt load. */
        if(tv_ring_fields != last_report_field){
            last_report_field = tv_ring_fields;
            report_build();
            (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
        }
    }
}
