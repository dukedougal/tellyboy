/*
 * apps/cube — a 3D wireframe cube, turning, drawn a scanline at a time with no picture in memory.
 *
 * THE FOURTH PROGRAM ON core/tv_ring, after textstress, triangle and border. It supplies
 * tv_ring_render() and nothing else; the clock, the sync, the field structure and the slot ring are
 * all the module's.
 *
 * WHY A WIREFRAME IS HARDER THAN THE TRIANGLE, AND WHAT IS DONE ABOUT IT. A filled shape is one
 * span a line, which is a run of identical bytes and costs two instructions a byte. A wireframe is
 * up to twelve SCATTERED marks a line, and a scattered mark is a read, a merge and a write at an
 * address that has to be computed. So the line is built in two passes: the whole width is cleared
 * with the fast run, then each edge that crosses this line puts its mark in. The clear is the bulk
 * of the cost and it is uniform; the marks are the part that varies.
 *
 * AN EDGE IS A SPAN, NOT A DOT. If each edge put down a single pixel per line, an edge that is
 * nearly horizontal would appear as a row of isolated dots, because it crosses many columns in one
 * line. Each edge therefore draws from where it is on this line to where it will be on the next,
 * which is what makes a shallow edge solid. It also makes a shallow edge the expensive case, which
 * is why this app carries the telemetry: tools/cube_read.py prints the late-line count and the
 * worst line's mark count, and those two numbers are the only honest answer to whether it fits.
 *
 * THE POSE IS BUILT IN main(), a new one each field (it was fixed in this program's first version).
 * Every vertex, every edge and every step is computed there, which may multiply and divide freely; tv_ring_render() only adds and stores, because
 * SDCC keeps its arithmetic helpers' arguments in an overlay the main path shares. See
 * SOLVED-PROBLEMS.
 *
 * BUILD: make APP=cube     FLASH: make APP=cube flash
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
#define PIXELS_PER_BYTE  (TV_BITS_PER_BYTE / TV_BITS_PER_PIXEL)   /* 2 */
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)        /* 320 */
#define PICTURE_LINES    200u
#define CENTRE_PIXEL     (PICTURE_PIXELS / 2u)
#define CENTRE_LINE      (PICTURE_LINES / 2u)

#define LEVEL_BACKGROUND_NIBBLE  TV_PIXEL_OFF_NIBBLE   /* 0100, 25 % */
#define LEVEL_LINE_NIBBLE        TV_PIXEL_ON_NIBBLE    /* 1111, 100 % */
#define PAIR(nibble)       ((uint8_t)(((nibble) << 4) | (nibble)))
#define BACKGROUND_BYTE    PAIR(LEVEL_BACKGROUND_NIBBLE)
#define LINE_BYTE          PAIR(LEVEL_LINE_NIBBLE)

/* ---- the model ----
 * A cube of side 2 x CUBE_HALF about the origin. The eight corners are the eight sign combinations
 * and the twelve edges are the pairs that differ in exactly one coordinate. */
#define CUBE_HALF        40
#define CUBE_VERTICES    8u
#define CUBE_EDGES       12u
static __code const int8_t cube_vertex[CUBE_VERTICES][3] = {
    { -CUBE_HALF, -CUBE_HALF, -CUBE_HALF }, {  CUBE_HALF, -CUBE_HALF, -CUBE_HALF },
    {  CUBE_HALF,  CUBE_HALF, -CUBE_HALF }, { -CUBE_HALF,  CUBE_HALF, -CUBE_HALF },
    { -CUBE_HALF, -CUBE_HALF,  CUBE_HALF }, {  CUBE_HALF, -CUBE_HALF,  CUBE_HALF },
    {  CUBE_HALF,  CUBE_HALF,  CUBE_HALF }, { -CUBE_HALF,  CUBE_HALF,  CUBE_HALF } };
static __code const uint8_t cube_edge[CUBE_EDGES][2] = {
    {0,1},{1,2},{2,3},{3,0},   /* the near face  */
    {4,5},{5,6},{6,7},{7,4},   /* the far face   */
    {0,4},{1,5},{2,6},{3,7} }; /* the four struts */

/* THE POSE. Two angles, chosen so that no face is square on and no edge lies near horizontal: a
 * cube viewed straight on is a square, and one with a horizontal edge draws that edge as the single
 * most expensive line in the field. A sixteenth and a ninth of a turn give the three-quarter view
 * that reads as a cube. One turn is TB_SINE_STEPS. */
#define POSE_ANGLE_X     (TB_SINE_STEPS / 9u)    /* 28: where the tumble starts */
#define POSE_ANGLE_Y     (TB_SINE_STEPS / 16u)   /* 16 */
/* HOW FAST IT TURNS. One turn is TB_SINE_STEPS steps and a field is a sixtieth of a second, so at
 * one field a frame these give a turn about the upright in just over a second, with a slower tumble
 * across it so the same face never comes back to the same place. Coprime steps keep the motion from
 * settling into a short repeat. */
#define TURN_PER_FRAME_Y  5u
#define TURN_PER_FRAME_X  3u

/* Perspective. The eye sits EYE_DISTANCE in front of the origin and the screen SCREEN_DISTANCE in
 * front of the eye, both in the same units as the model, so a projected coordinate is
 * value * SCREEN_DISTANCE / (EYE_DISTANCE + z). PIXEL_STRETCH is the extra width a pixel needs
 * because the picture is 320 across and 200 down on a 4:3 screen: 320/200 against 4/3 is 6/5. */
#define EYE_DISTANCE     220
#define SCREEN_DISTANCE  260
#define PIXEL_STRETCH_NUMERATOR   6
#define PIXEL_STRETCH_DENOMINATOR 5

/* ---- fixed point: six fractional bits, for the same reason as apps/triangle. Eight would leave
 * only eight bits of pixel, and this picture is 320 wide, so a position would overflow into the
 * sign and an edge would fold to the far side of the screen. ---- */
#define FIXED_SHIFT      6u
_Static_assert(((int32_t)(PICTURE_PIXELS - 1u) << FIXED_SHIFT) <= 32767,
               "the picture is too wide for this many fractional bits");

/* ---- what main computes and the renderer walks ----
 * TWO BANKS, AND THE SWAP IS ONE BYTE. main() builds the next pose into the bank the renderer is
 * not reading, and at the top of a field the renderer moves its base offset to it. Copying a built
 * pose across instead would be 72 bytes of moves inside one scanline, which is most of that line's
 * budget and would cost a torn row every frame. A field is therefore always drawn from one pose,
 * and the cost of changing pose is an exclusive-or. */
#define EDGE_BANKS  2u
/* THE ROW LIMITS LIVE IN INTERNAL RAM, and that is a timing decision, not tidiness. They are read
 * for all twelve edges on every one of the 200 lines whether the edge is active or not; from XDATA
 * each read is a pointer load and a MOVX, and twelve edges of that came to more of the scanline
 * than the drawing did. Indirectly addressed internal RAM is one instruction. 24 bytes buys it. */
static __idata uint8_t  edge_top[EDGE_BANKS * CUBE_EDGES], edge_bottom[EDGE_BANKS * CUBE_EDGES];
static __xdata int16_t  edge_start[EDGE_BANKS * CUBE_EDGES], edge_step[EDGE_BANKS * CUBE_EDGES];
static __data  uint8_t  draw_base, build_base;     /* 0 or CUBE_EDGES: which bank each side uses */
static __xdata uint8_t  bank_pending;              /* main has finished one; adopt it next field */
static __xdata int16_t  edge_position[CUBE_EDGES];      /* the renderer's accumulator, per edge */

/* ---- writing a line ----
 * The clear is a run through the second data pointer: opcode 0xA5 stores and increments it in one
 * byte and one cycle, so a run costs two instructions a byte and no address arithmetic. The marks
 * cannot use it, because they are scattered, so each one computes its address once. */
static __data uint8_t fill_value, fill_count;
static __data uint8_t mark_base_high, mark_base_low, mark_byte, mark_mask, mark_level;

static void fill_target_set(void)
{
    __asm
        orl  _XBUS_AUX, #0x01            ; DPS: select DPTR1 to load it
        mov  dph, _tv_ring_target_high
        mov  dpl, _tv_ring_target_low
        anl  _XBUS_AUX, #0xFE
    __endasm;
}

/* THE WHOLE-LINE CLEAR, UNROLLED FOUR WAYS. It happens on every line and nothing about it varies,
 * so the loop branch is paid 160 times for 160 stores unless the body does more than one. Four
 * stores per branch turns three cycles a byte into about one and a half. The width must divide by
 * four, which the assertion below fixes in place. */
#define CLEAR_UNROLL  4u
_Static_assert(PICTURE_BYTES % CLEAR_UNROLL == 0u, "the clear is unrolled four ways");
/* The assembler will not take C's integer suffixes, and the macro that reaches it carries them, so
 * the iteration count is written plainly here and held to the derived value by the assertion. It
 * is a named constant with its derivation checked, not a literal nobody can account for. */
#define CLEAR_ITERATIONS_FOR_ASSEMBLER  40
_Static_assert(CLEAR_ITERATIONS_FOR_ASSEMBLER == PICTURE_BYTES / CLEAR_UNROLL,
               "the unrolled clear would not cover the line");
static void fill_clear_line(void)
{
    __asm
        mov  r7, #CLEAR_ITERATIONS_FOR_ASSEMBLER
        mov  a, _fill_value
    00090$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00090$
    __endasm;
}

/* A COUNT OF ZERO IS NOT HARMLESS: DJNZ reads it as 256. The guard is the first instruction. */
static void fill_run(void)
{
    __asm
        mov  a, _fill_count
        jz   00099$
        mov  r7, _fill_count
        mov  a, _fill_value
    00098$:
        .db  OPCODE_MOVX_AT_DPTR1_A_INC_DPTR1
        djnz r7, 00098$
    00099$:
    __endasm;
}

/* point DPTR1 at base + mark_byte, so a run can start anywhere in the line */
static void fill_target_set_at(void)
{
    __asm
        mov  a, _tv_ring_target_low
        add  a, _mark_byte
        mov  r6, a
        mov  a, _tv_ring_target_high
        addc a, #0x00
        mov  r7, a
        orl  _XBUS_AUX, #0x01
        mov  dph, ar7
        mov  dpl, ar6
        anl  _XBUS_AUX, #0xFE
    __endasm;
}

/* one pixel: read the byte, replace the nibble the pixel occupies, write it back */
static void mark_pixel(void)
{
    __asm
        mov  a, _mark_base_low
        add  a, _mark_byte
        mov  dpl, a
        mov  a, _mark_base_high
        addc a, #0x00
        mov  dph, a
        movx a, @dptr
        anl  a, _mark_mask
        orl  a, _mark_level
        movx @dptr, a
    __endasm;
}

/* ---- the renderer's own state. FILE SCOPE, NOT LOCALS. ---- */
static __xdata uint8_t  render_edge, render_left_byte, render_right_byte;
static __data  uint8_t  render_line;
static __xdata int16_t  render_from, render_to, render_swap;
static __xdata uint8_t  render_pixel_count, render_worst_marks;

void tv_ring_render(void)
{
    fill_target_set();
    fill_value = BACKGROUND_BYTE;
    fill_clear_line();
    render_line = (uint8_t)tv_ring_line;     /* one 8-bit copy, then every test below is 8-bit */

    if(tv_ring_line == 0u){
        if(bank_pending){ draw_base ^= CUBE_EDGES; bank_pending = 0u; }
        for(render_edge = 0u; render_edge < CUBE_EDGES; render_edge++)
            edge_position[render_edge] = edge_start[draw_base + render_edge];
    }

    mark_base_high = tv_ring_target_high;
    mark_base_low  = tv_ring_target_low;
    render_pixel_count = 0u;

    for(render_edge = 0u; render_edge < CUBE_EDGES; render_edge++){
        if(render_line < edge_top[draw_base + render_edge]
        || render_line >= edge_bottom[draw_base + render_edge])
            continue;
        /* FROM WHERE IT IS TO WHERE IT WILL BE: an edge that crosses many columns in one line is
         * drawn as the run between the two, which is what keeps a shallow edge solid. */
        render_from = edge_position[render_edge] >> FIXED_SHIFT;
        edge_position[render_edge] += edge_step[draw_base + render_edge];
        render_to   = edge_position[render_edge] >> FIXED_SHIFT;
        if(render_to < render_from){ render_swap = render_from; render_from = render_to; render_to = render_swap; }
        if(render_from < 0) render_from = 0;
        if(render_to > (int16_t)(PICTURE_PIXELS - 1u)) render_to = (int16_t)(PICTURE_PIXELS - 1u);
        /* THE COLUMNS AN EDGE CROSSES IN ONE LINE ARE CONTIGUOUS, SO THEY ARE A RUN. Written a
         * pixel at a time, each one costs a read, a merge and a write at a computed address, and a
         * shallow edge crossing sixty columns then costs more than the whole rest of the line. As
         * whole bytes through the second data pointer it is one store each, and only the two ends,
         * where the run may start or stop on an odd pixel, need the read-and-merge. */
        render_left_byte  = (uint8_t)(render_from >> 1);
        render_right_byte = (uint8_t)(render_to   >> 1);
        if(render_left_byte == render_right_byte){
            mark_byte = render_left_byte;
            mark_mask = (uint8_t)(((render_from & 1) ? 0xF0u : 0x00u)
                                | ((render_to   & 1) ? 0x00u : 0x0Fu));
            mark_level = (uint8_t)((uint8_t)(~mark_mask) & LINE_BYTE);
            mark_pixel();
        } else {
            if(render_from & 1){                      /* a partial byte at the left end */
                mark_byte = render_left_byte; mark_mask = 0xF0u; mark_level = LEVEL_LINE_NIBBLE;
                mark_pixel();
                render_left_byte++;
            }
            if((render_to & 1) == 0){                 /* a partial byte at the right end */
                mark_byte = render_right_byte; mark_mask = 0x0Fu;
                mark_level = (uint8_t)(LEVEL_LINE_NIBBLE << 4);
                mark_pixel();
                if(render_right_byte > 0u) render_right_byte--;
            }
            if(render_right_byte >= render_left_byte){
                mark_byte  = render_left_byte;
                fill_target_set_at();
                fill_value = LINE_BYTE;
                fill_count = (uint8_t)(render_right_byte - render_left_byte + 1u);
                fill_run();
            }
        }
        if(render_pixel_count < 0xFFu) render_pixel_count++;
    }
    if(render_pixel_count > render_worst_marks) render_worst_marks = render_pixel_count;
}

/* ================================================================== the model, once
 * All of this runs in main(): multiply, divide, everything. */
static __xdata int16_t vertex_pixel[CUBE_VERTICES], vertex_line[CUBE_VERTICES];
static __xdata uint8_t build_index;
static __xdata int16_t rotated_x, rotated_y, rotated_z, depth;
static __xdata int16_t from_pixel, from_line, to_pixel, to_line, span_rows;

static __xdata uint8_t pose_angle_x, pose_angle_y;
static __xdata uint16_t build_frames;

static void project_vertices(void)
{
    int16_t sin_x = tb_sine[pose_angle_x], cos_x = tb_sine[(uint8_t)(pose_angle_x + TB_SINE_COS_QUARTER)];
    int16_t sin_y = tb_sine[pose_angle_y], cos_y = tb_sine[(uint8_t)(pose_angle_y + TB_SINE_COS_QUARTER)];
    for(build_index = 0u; build_index < CUBE_VERTICES; build_index++){
        int16_t x = cube_vertex[build_index][0];
        int16_t y = cube_vertex[build_index][1];
        int16_t z = cube_vertex[build_index][2];
        /* turn about X, then about Y; the table's amplitude is undone by the shift */
        rotated_y = (int16_t)(((y * cos_x) - (z * sin_x)) >> TB_SINE_SHIFT);
        rotated_z = (int16_t)(((y * sin_x) + (z * cos_x)) >> TB_SINE_SHIFT);
        rotated_x = (int16_t)(((x * cos_y) + (rotated_z * sin_y)) >> TB_SINE_SHIFT);
        rotated_z = (int16_t)(((rotated_z * cos_y) - (x * sin_y)) >> TB_SINE_SHIFT);
        depth = (int16_t)(EYE_DISTANCE + rotated_z);
        if(depth < 1) depth = 1;                       /* the eye is outside the cube, so this is
                                                        * a guard against a bad pose, not a case */
        vertex_pixel[build_index] = (int16_t)(CENTRE_PIXEL
            + ((int32_t)rotated_x * SCREEN_DISTANCE * PIXEL_STRETCH_NUMERATOR)
              / ((int32_t)depth * PIXEL_STRETCH_DENOMINATOR));
        vertex_line[build_index] = (int16_t)(CENTRE_LINE
            + ((int32_t)rotated_y * SCREEN_DISTANCE) / depth);
    }
}

static void build_edges(void)
{
    for(build_index = 0u; build_index < CUBE_EDGES; build_index++){
        from_pixel = vertex_pixel[cube_edge[build_index][0]];
        from_line  = vertex_line [cube_edge[build_index][0]];
        to_pixel   = vertex_pixel[cube_edge[build_index][1]];
        to_line    = vertex_line [cube_edge[build_index][1]];
        if(to_line < from_line){
            span_rows = from_line; from_line = to_line; to_line = span_rows;
            span_rows = from_pixel; from_pixel = to_pixel; to_pixel = span_rows;
        }
        if(from_line < 0) from_line = 0;
        if(to_line > (int16_t)(PICTURE_LINES - 1u)) to_line = (int16_t)(PICTURE_LINES - 1u);
        edge_top[build_base + build_index]    = (uint8_t)from_line;
        edge_bottom[build_base + build_index] = (uint8_t)to_line;
        edge_start[build_base + build_index]  = (int16_t)(from_pixel << FIXED_SHIFT);
        span_rows = (int16_t)(to_line - from_line);
        /* a perfectly horizontal edge has no rows to spread over; it is drawn on its single line */
        edge_step[build_base + build_index] = (span_rows > 0)
            ? (int16_t)((((int32_t)(to_pixel - from_pixel)) << FIXED_SHIFT) / span_rows)
            : 0;
    }
}

/* ================================================================== telemetry
 * The layout lives here and in tools/cube_read.py and nowhere else. */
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
    report_packet[report_offset++] = render_worst_marks;
    report_put16(tv_ring_picture_lines);
    report_put16(build_frames);            /* poses built since boot: the rate this achieves */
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

    /* the first pose goes into the bank the renderer is already reading, so there is a cube on the
     * screen from the first field rather than a blank one until the loop gets round */
    pose_angle_x = POSE_ANGLE_X; pose_angle_y = POSE_ANGLE_Y;
    draw_base = 0u; build_base = 0u;
    project_vertices();
    build_edges();
    build_base = CUBE_EDGES;

    ch559_telemetry_init();
    for(;;){
        /* BUILD THE NEXT POSE ONLY WHEN THE LAST ONE HAS BEEN TAKEN. The renderer adopts a bank at
         * the top of a field, so this paces itself to the field rate without counting anything. */
        if(!bank_pending){
            pose_angle_y = (uint8_t)(pose_angle_y + TURN_PER_FRAME_Y);
            pose_angle_x = (uint8_t)(pose_angle_x + TURN_PER_FRAME_X);
            project_vertices();
            build_edges();
            build_base ^= CUBE_EDGES;
            bank_pending = 1u;
            build_frames++;
        }
        report_build();
        (void)ch559_telemetry_post(report_packet, REPORT_PACKET_BYTES);
    }
}
