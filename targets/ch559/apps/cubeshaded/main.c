/*
 * apps/cubeshaded — a solid cube, shaded, turning, with the faces you cannot see not drawn.
 *
 * THE FIFTH PROGRAM ON core/tv_ring, after textstress, triangle, border and cube. It supplies
 * tv_ring_render() and nothing else.
 *
 * WHY A SHADED SOLID IS CHEAPER THAN THE WIREFRAME, WHICH IS NOT THE OBVIOUS ANSWER. A wireframe
 * puts scattered marks down and has to clear the line first, so it writes the width once and then
 * goes back over it. A convex solid does not need clearing and does not need a depth buffer,
 * because ITS VISIBLE FACES TILE THE SILHOUETTE WITHOUT OVERLAPPING. At most three of a cube's six
 * faces face the eye, they meet edge to edge on the screen, and nothing is ever drawn twice. So a
 * line is built once, left to right, as a handful of runs: background, face, face, face,
 * background. Exactly the width in bytes, in one pass, with no read-modify-write anywhere.
 *
 * HIDING THE FACES YOU CANNOT SEE COSTS SIX SIGNS. A face is turned away from the eye exactly when
 * its projected corners wind the wrong way round, which is the sign of the shoelace area of the
 * projected quad. Six of those in main() per frame, and the three that come out negative are
 * simply not built. For a convex solid that is the whole of hidden-surface removal: no sorting, no
 * painter's algorithm, no depth compare per pixel.
 *
 * SHADING IS ONE DOT PRODUCT PER FACE. A cube's face normals are the six axis directions, so the
 * rotated normal is the rotation applied to a unit axis — the same arithmetic as a vertex. Dotted
 * with a fixed light and mapped onto the four levels this port can make from a 1-bit stream, it
 * gives each visible face its own shade, and the shades change as it turns.
 *
 * THE FOUR LEVELS ARE PURE. Nothing between them is used: a dithered level repeats every eight
 * bits, which is 3.6 MHz at this clock, close enough to the colour subcarrier for a set to read it
 * as colour.
 *
 * WHERE THE WORK IS. main() rotates, projects, decides visibility and shade, and divides to get
 * each edge's step. tv_ring_render() only adds, compares and stores — no multiply, no divide, no
 * locals — because SDCC keeps its arithmetic helpers' arguments in an overlay the main path shares.
 * See SOLVED-PROBLEMS.
 *
 * BUILD: make APP=cubeshaded     FLASH: make APP=cubeshaded flash
 */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"
#include "tv_line_format.h"
#include "tv_ring.h"
#include "ch559_telemetry.h"
#include "sine_table.h"

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)
#define PICTURE_LINES    200u
#define CENTRE_PIXEL     (PICTURE_PIXELS / 2u)
#define CENTRE_LINE      (PICTURE_LINES / 2u)

/* the four pure nibble densities, as used everywhere else on this port */
#define SHADE_COUNT      4u
#define PAIR(nibble)     ((uint8_t)(((nibble) << 4) | (nibble)))
static __code const uint8_t shade_byte[SHADE_COUNT] = {
    PAIR(TV_PIXEL_OFF_NIBBLE),  /* 0100, 25 % — the darkest legal level */
    PAIR(0xCu),                 /* 1100, 50 % */
    PAIR(0xBu),                 /* 1011, 75 % */
    PAIR(TV_PIXEL_ON_NIBBLE) }; /* 1111, 100 % */
#define BACKGROUND_BYTE  shade_byte[0]

/* ---- the model ---- */
#define CUBE_HALF        40
#define CUBE_VERTICES    8u
#define CUBE_FACES       6u
#define FACE_CORNERS     4u
#define VISIBLE_FACES_MAX 3u     /* a convex solid never shows more than half its faces */
static __code const int8_t cube_vertex[CUBE_VERTICES][3] = {
    { -CUBE_HALF, -CUBE_HALF, -CUBE_HALF }, {  CUBE_HALF, -CUBE_HALF, -CUBE_HALF },
    {  CUBE_HALF,  CUBE_HALF, -CUBE_HALF }, { -CUBE_HALF,  CUBE_HALF, -CUBE_HALF },
    { -CUBE_HALF, -CUBE_HALF,  CUBE_HALF }, {  CUBE_HALF, -CUBE_HALF,  CUBE_HALF },
    {  CUBE_HALF,  CUBE_HALF,  CUBE_HALF }, { -CUBE_HALF,  CUBE_HALF,  CUBE_HALF } };
/* Each face's corners, wound the same way round when seen from OUTSIDE the cube. The winding is
 * what makes the sign of the projected area mean "facing the eye", so it is not arbitrary. */
static __code const uint8_t cube_face[CUBE_FACES][FACE_CORNERS] = {
    {0,1,2,3},   /* -z */  {5,4,7,6},   /* +z */
    {4,0,3,7},   /* -x */  {1,5,6,2},   /* +x */
    {4,5,1,0},   /* -y */  {3,2,6,7} }; /* +y */
/* the outward normal of each face, one axis each, at the sine table's amplitude so the dot product
 * below comes back on the same scale as everything else */
static __code const int8_t cube_face_normal[CUBE_FACES][3] = {
    { 0, 0, -TB_SINE_AMPLITUDE }, { 0, 0,  TB_SINE_AMPLITUDE },
    { -TB_SINE_AMPLITUDE, 0, 0 }, {  TB_SINE_AMPLITUDE, 0, 0 },
    { 0, -TB_SINE_AMPLITUDE, 0 }, { 0,  TB_SINE_AMPLITUDE, 0 } };
/* The light, pointing from the scene towards the lamp: over the viewer's left shoulder and down a
 * little, so the three faces of a corner-on cube catch it by clearly different amounts. It is
 * deliberately NOT along an axis — a light down the line of sight lights the face you are looking
 * at and leaves the two sides equal, which is the one arrangement where a cube stops reading as a
 * cube. Each component is at the sine table's amplitude or half it, so the dot product below is a
 * product of two such values and comes back on a known scale. */
#define LIGHT_X   (-TB_SINE_AMPLITUDE)
#define LIGHT_Y   (-TB_SINE_AMPLITUDE / 2)
#define LIGHT_Z   (-TB_SINE_AMPLITUDE / 2)
/* the largest the dot product can be: the light's length times a normal's, both before scaling */
#define LIGHT_DOT_MAX  ((int32_t)TB_SINE_AMPLITUDE * TB_SINE_AMPLITUDE)

#define POSE_ANGLE_X      (TB_SINE_STEPS / 9u)
#define POSE_ANGLE_Y      (TB_SINE_STEPS / 16u)
/* HOW FAST IT TURNS. One turn is TB_SINE_STEPS steps and a frame is a field, a sixtieth of a
 * second, so one step a frame is a turn every four and a bit seconds. Slower than that needs a
 * divider rather than a smaller step, because a step is the finest the table has. The two periods
 * are coprime so the tumble does not settle into a short repeat. */
#define FRAMES_PER_STEP_Y  3u    /* a turn about the upright every ~13 s */
#define FRAMES_PER_STEP_X  11u   /* a much slower roll across it */

#define EYE_DISTANCE     220
#define SCREEN_DISTANCE  260
#define PIXEL_STRETCH_NUMERATOR   6   /* 320 across against 200 down on a 4:3 screen is 6/5 */
#define PIXEL_STRETCH_DENOMINATOR 5

/* six fractional bits, not eight: at 320 wide, eight would overflow a signed 16-bit value and fold
 * an edge to the far side of the screen. apps/triangle carries the same note. */
#define FIXED_SHIFT      6u
_Static_assert(((int32_t)(PICTURE_PIXELS - 1u) << FIXED_SHIFT) <= 32767,
               "the picture is too wide for this many fractional bits");

/* ---- what main builds and the renderer walks ----
 * TWO BANKS. main() writes the next pose into the one the renderer is not reading and the renderer
 * moves its base at the top of a field, so a field is always drawn from one pose and changing pose
 * costs an exclusive-or rather than a block copy inside a scanline. */
#define EDGE_BANKS       2u
#define FACE_SLOTS       (EDGE_BANKS * VISIBLE_FACES_MAX)
#define EDGE_SLOTS       (FACE_SLOTS * FACE_CORNERS)
static __idata uint8_t  edge_top[EDGE_SLOTS], edge_bottom[EDGE_SLOTS];
static __xdata int16_t  edge_start[EDGE_SLOTS], edge_step[EDGE_SLOTS];
/* THE ACCUMULATORS LIVE IN INTERNAL RAM. They are read, shifted, added to and written back for
 * every active edge on every line, which from external memory is a pointer load and a move each
 * way. Twelve of those is more of the scanline than the drawing. 24 bytes buys it back. */
static __idata int16_t  edge_position[VISIBLE_FACES_MAX * FACE_CORNERS];
static __idata uint8_t  face_shade[FACE_SLOTS];
static __idata uint8_t  face_count[EDGE_BANKS];
static __data  uint8_t  draw_face_base, draw_edge_base, build_face_base, build_edge_base, draw_bank;
static __xdata uint8_t  bank_pending;

/* ---- writing a line ----
 * One pass, left to right, as runs through the second data pointer: opcode 0xA5 stores and
 * increments it in one byte and one cycle. The line is written exactly once and the cursor never
 * goes backwards, which is what removes the clear and the read-modify-writes together. */
#define OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1  0xA5
/* THE RUN IS UNROLLED FOUR WAYS. One store and one loop branch a byte is three cycles a byte, and
 * a line is 160 of them: 480 cycles of a 912-cycle scanline spent on the branch as much as the
 * store. Four stores to a branch takes it to about one and a half. The caller splits the count
 * once, in C, because a run that is not a multiple of four is the ordinary case at a face edge. */
#define FILL_UNROLL  4u
static __data uint8_t fill_value, fill_count, fill_groups, fill_singles;

static void fill_target_set(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE
    __endasm;
}

/* A COUNT OF ZERO IS NOT HARMLESS: DJNZ reads it as 256, and a run of no bytes is an ordinary case
 * here — a face whose span starts where the last one ended. The guard is the first instruction. */
static void fill_run(void)
{
    fill_singles = (uint8_t)(fill_count & (FILL_UNROLL - 1u));
    fill_groups  = (uint8_t)(fill_count / FILL_UNROLL);
    __asm
        mov  a, _fill_singles
        jz   00093$
        mov  r7, _fill_singles
        mov  a, _fill_value
    00092$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00092$
    00093$:
        mov  a, _fill_groups
        jz   00099$
        mov  r6, _fill_groups
        mov  a, _fill_value
    00094$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r6, 00094$
    00099$:
    __endasm;
}

/* ---- the renderer's state. FILE SCOPE, NOT LOCALS. ---- */
static __data  uint8_t  render_line, render_cursor, render_faces, render_slot;
static __xdata uint8_t  render_face, render_corner, render_edge;
static __xdata int16_t  render_x, render_min, render_max;
static __data  uint8_t  span_left[VISIBLE_FACES_MAX], span_right[VISIBLE_FACES_MAX];
static __data  uint8_t  span_shade[VISIBLE_FACES_MAX], span_order[VISIBLE_FACES_MAX];
static __data  uint8_t  sort_a, sort_b, sort_swap;
static __xdata uint8_t  render_worst_runs;

void tv_ring_render(void)
{
    render_line = (uint8_t)tv_ring_line;

    if(tv_ring_line == 0u){
        if(bank_pending){
            draw_bank ^= 1u;
            draw_face_base = (uint8_t)(draw_bank * VISIBLE_FACES_MAX);
            draw_edge_base = (uint8_t)(draw_bank * VISIBLE_FACES_MAX * FACE_CORNERS);
            bank_pending = 0u;
        }
        for(render_edge = 0u; render_edge < VISIBLE_FACES_MAX * FACE_CORNERS; render_edge++)
            edge_position[render_edge] = edge_start[draw_edge_base + render_edge];
    }

    /* each visible face's span on this line: the narrowest and widest of its four edges that cross
     * it. A convex quad has exactly two crossing at any line inside it, so this is min and max. */
    render_faces = 0u;
    for(render_face = 0u; render_face < face_count[draw_bank]; render_face++){
        render_min = (int16_t)PICTURE_PIXELS;
        render_max = -1;
        for(render_corner = 0u; render_corner < FACE_CORNERS; render_corner++){
            render_edge = (uint8_t)(render_face * FACE_CORNERS + render_corner);
            if(render_line < edge_top[draw_edge_base + render_edge]
            || render_line >= edge_bottom[draw_edge_base + render_edge]) continue;
            render_x = edge_position[render_edge] >> FIXED_SHIFT;
            edge_position[render_edge] += edge_step[draw_edge_base + render_edge];
            if(render_x < render_min) render_min = render_x;
            if(render_x > render_max) render_max = render_x;
        }
        if(render_max < render_min) continue;               /* the face does not reach this line */
        if(render_min < 0) render_min = 0;
        if(render_max > (int16_t)(PICTURE_PIXELS - 1u)) render_max = (int16_t)(PICTURE_PIXELS - 1u);
        span_left[render_faces]  = (uint8_t)(render_min >> 1);
        span_right[render_faces] = (uint8_t)(render_max >> 1);
        span_shade[render_faces] = face_shade[draw_face_base + render_face];
        span_order[render_faces] = render_faces;
        render_faces++;
    }

    /* left to right. Three items at most, so two passes of exchange IS the sort. */
    for(sort_a = 0u; sort_a + 1u < render_faces; sort_a++)
        for(sort_b = 0u; sort_b + 1u < render_faces; sort_b++)
            if(span_left[span_order[sort_b]] > span_left[span_order[sort_b + 1u]]){
                sort_swap = span_order[sort_b];
                span_order[sort_b] = span_order[sort_b + 1u];
                span_order[sort_b + 1u] = sort_swap;
            }

    fill_target_set();
    render_cursor = 0u;
    for(sort_a = 0u; sort_a < render_faces; sort_a++){
        render_slot = span_order[sort_a];
        /* THE CURSOR NEVER GOES BACKWARDS. Two faces meet on a shared edge and rounding can put
         * the second one a byte behind the first; clamping here is what keeps the line exactly
         * PICTURE_BYTES long, which is what the data pointer walking forward requires. */
        if(span_left[render_slot] > render_cursor){
            fill_value = BACKGROUND_BYTE;
            fill_count = (uint8_t)(span_left[render_slot] - render_cursor);
            fill_run();
            render_cursor = span_left[render_slot];
        }
        if(span_right[render_slot] >= render_cursor){
            fill_value = span_shade[render_slot];
            fill_count = (uint8_t)(span_right[render_slot] - render_cursor + 1u);
            fill_run();
            render_cursor = (uint8_t)(span_right[render_slot] + 1u);
        }
    }
    fill_value = BACKGROUND_BYTE;
    fill_count = (uint8_t)(PICTURE_BYTES - render_cursor);
    fill_run();
    if(render_faces > render_worst_runs) render_worst_runs = render_faces;
}

/* ================================================================== the model, per frame
 * All of it in main(): multiply, divide, everything. */
static __xdata int16_t vertex_pixel[CUBE_VERTICES], vertex_line[CUBE_VERTICES];
static __xdata uint8_t pose_angle_x, pose_angle_y, frames_since_step_x, frames_since_step_y, build_index, build_corner, visible_faces;
static __xdata uint16_t build_frames;
static __xdata int16_t sin_x, cos_x, sin_y, cos_y;
static __xdata int16_t rotated_x, rotated_y, rotated_z, depth, area;
static __xdata int16_t from_pixel, from_line, to_pixel, to_line, span_rows;
static __xdata int16_t normal_x, normal_y, normal_z, lit;
static __xdata uint8_t corner_a, corner_b;

/* turn (x,y,z) about X then about Y, at the current pose. The table's amplitude is undone by the
 * shift, so the result is on the same scale as the input. */
static void rotate_vector(int16_t x, int16_t y, int16_t z)
{
    rotated_y = (int16_t)(((y * cos_x) - (z * sin_x)) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)(((y * sin_x) + (z * cos_x)) >> TB_SINE_SHIFT);
    rotated_x = (int16_t)(((x * cos_y) + (rotated_z * sin_y)) >> TB_SINE_SHIFT);
    rotated_z = (int16_t)(((rotated_z * cos_y) - (x * sin_y)) >> TB_SINE_SHIFT);
}

static void project_vertices(void)
{
    sin_x = tb_sine[pose_angle_x]; cos_x = tb_sine[(uint8_t)(pose_angle_x + TB_SINE_COS_QUARTER)];
    sin_y = tb_sine[pose_angle_y]; cos_y = tb_sine[(uint8_t)(pose_angle_y + TB_SINE_COS_QUARTER)];
    for(build_index = 0u; build_index < CUBE_VERTICES; build_index++){
        rotate_vector(cube_vertex[build_index][0], cube_vertex[build_index][1],
                      cube_vertex[build_index][2]);
        depth = (int16_t)(EYE_DISTANCE + rotated_z);
        if(depth < 1) depth = 1;          /* the eye is outside the cube; this guards a bad pose */
        vertex_pixel[build_index] = (int16_t)(CENTRE_PIXEL
            + ((int32_t)rotated_x * SCREEN_DISTANCE * PIXEL_STRETCH_NUMERATOR)
              / ((int32_t)depth * PIXEL_STRETCH_DENOMINATOR));
        vertex_line[build_index] = (int16_t)(CENTRE_LINE
            + ((int32_t)rotated_y * SCREEN_DISTANCE) / depth);
    }
}

/* one edge of one visible face, as the renderer wants it */
static void build_edge(uint8_t slot, uint8_t vertex_a, uint8_t vertex_b)
{
    from_pixel = vertex_pixel[vertex_a]; from_line = vertex_line[vertex_a];
    to_pixel   = vertex_pixel[vertex_b]; to_line   = vertex_line[vertex_b];
    if(to_line < from_line){
        span_rows = from_line; from_line = to_line; to_line = span_rows;
        span_rows = from_pixel; from_pixel = to_pixel; to_pixel = span_rows;
    }
    if(from_line < 0) from_line = 0;
    if(to_line > (int16_t)(PICTURE_LINES - 1u)) to_line = (int16_t)(PICTURE_LINES - 1u);
    edge_top[build_edge_base + slot]    = (uint8_t)from_line;
    edge_bottom[build_edge_base + slot] = (uint8_t)to_line;
    edge_start[build_edge_base + slot]  = (int16_t)(from_pixel << FIXED_SHIFT);
    span_rows = (int16_t)(to_line - from_line);
    edge_step[build_edge_base + slot] = (span_rows > 0)
        ? (int16_t)((((int32_t)(to_pixel - from_pixel)) << FIXED_SHIFT) / span_rows)
        : 0;
}

static void build_faces(void)
{
    visible_faces = 0u;
    for(build_index = 0u; build_index < CUBE_FACES; build_index++){
        /* FACING, BY THE SIGN OF THE PROJECTED AREA. Twice the shoelace area of the quad: positive
         * one way round, negative the other, and the winding of cube_face[] is what fixes which is
         * which. Zero means edge-on, which is not worth drawing. */
        area = 0;
        for(build_corner = 0u; build_corner < FACE_CORNERS; build_corner++){
            corner_a = cube_face[build_index][build_corner];
            corner_b = cube_face[build_index][(build_corner + 1u) & (FACE_CORNERS - 1u)];
            area = (int16_t)(area
                 + (int16_t)(((int32_t)vertex_pixel[corner_a] * vertex_line[corner_b]
                            - (int32_t)vertex_pixel[corner_b] * vertex_line[corner_a]) >> 6));
        }
        if(area <= 0) continue;                       /* turned away: not built, not drawn */
        if(visible_faces >= VISIBLE_FACES_MAX) continue;

        /* SHADE: the rotated outward normal against the light, mapped onto the four levels. A face
         * turned away from the lamp gets the darkest; one facing it gets the brightest. */
        rotate_vector(cube_face_normal[build_index][0], cube_face_normal[build_index][1],
                      cube_face_normal[build_index][2]);
        normal_x = rotated_x; normal_y = rotated_y; normal_z = rotated_z;
        /* ONE SHIFT, NOT TWO. The first version shifted by TB_SINE_SHIFT twice, and the largest
         * dot product a normal and this light can give is amplitude squared, which is 16 129 — a
         * fourteen-bit shift takes every one of them to zero, so every face came out the same
         * shade and the cube read as a flat silhouette. One shift leaves the value on the sine
         * table's own scale, where it spans the levels properly. */
        lit = (int16_t)(((int32_t)normal_x * LIGHT_X + (int32_t)normal_y * LIGHT_Y
                       + (int32_t)normal_z * LIGHT_Z) >> TB_SINE_SHIFT);
        if(lit < 0) lit = 0;                         /* facing away from the lamp: the dimmest */
        /* spread 0..(amplitude x light length / amplitude) over the levels above the background */
        lit = (int16_t)(((int32_t)lit * (SHADE_COUNT - 1u))
                        / (LIGHT_DOT_MAX / TB_SINE_AMPLITUDE + 1));
        if(lit > (int16_t)(SHADE_COUNT - 2u)) lit = (int16_t)(SHADE_COUNT - 2u);
        face_shade[build_face_base + visible_faces] = shade_byte[1u + (uint8_t)lit];

        for(build_corner = 0u; build_corner < FACE_CORNERS; build_corner++)
            build_edge((uint8_t)(visible_faces * FACE_CORNERS + build_corner),
                       cube_face[build_index][build_corner],
                       cube_face[build_index][(build_corner + 1u) & (FACE_CORNERS - 1u)]);
        visible_faces++;
    }
    face_count[build_face_base / VISIBLE_FACES_MAX] = visible_faces;
}

/* ================================================================== telemetry */
#define REPORT_PACKET_BYTES  CH559_TELEMETRY_ENDPOINT_SIZE
static __xdata uint8_t report_packet[REPORT_PACKET_BYTES];
static __xdata uint8_t report_offset, report_index;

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
    report_packet[report_offset++] = render_worst_runs;
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);
    report_packet[report_offset++] = face_count[draw_bank];
    report_packet[report_offset++] = 0u;
    for(report_index = 0u; report_index < CUBE_VERTICES; report_index++){
        report_put16((uint16_t)vertex_pixel[report_index]);
        report_put16((uint16_t)vertex_line[report_index]);
    }
    while(report_offset < REPORT_PACKET_BYTES) report_packet[report_offset++] = 0u;
}

/* ================================================================== main */
void main(void)
{
    ch559_watchdog_disable();
    tv_ring_configure(PICTURE_LINES, PICTURE_BYTES);
    tv_ring_init();
    tv_ring_start(0u, TV_RING_STANDARD_NTSC);

    pose_angle_x = POSE_ANGLE_X; pose_angle_y = POSE_ANGLE_Y;
    draw_bank = 0u; draw_face_base = 0u; draw_edge_base = 0u;
    build_face_base = 0u; build_edge_base = 0u;
    project_vertices();
    build_faces();                       /* the first pose into the bank already being drawn */
    build_face_base = VISIBLE_FACES_MAX;
    build_edge_base = VISIBLE_FACES_MAX * FACE_CORNERS;

    ch559_telemetry_init();
    for(;;){
        if(!bank_pending){
            if(++frames_since_step_y >= FRAMES_PER_STEP_Y){ frames_since_step_y = 0u; pose_angle_y++; }
            if(++frames_since_step_x >= FRAMES_PER_STEP_X){ frames_since_step_x = 0u; pose_angle_x++; }
            project_vertices();
            build_faces();
            build_face_base ^= VISIBLE_FACES_MAX;
            build_edge_base ^= VISIBLE_FACES_MAX * FACE_CORNERS;
            bank_pending = 1u;
            build_frames++;
        }
        report_build();
        (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
    }
}
