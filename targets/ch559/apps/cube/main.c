/*
 * apps/cube — a 3D wireframe cube, turning, drawn a scanline at a time with no picture in memory.
 *
 * A LINE RENDERER OVER A FROZEN SNAPSHOT (tellyboy/lines.h). main() builds each pose's edges into a
 * snapshot and presents it; tb_lines_render() draws a line from the snapshot the field took. The
 * clock, the sync, the field structure, the slot ring and the hand-over are tellyboy's. Until
 * 2026-12-05 it supplied tv_ring_render() and flipped two banks itself on a bank_pending byte.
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
 * which is what makes a shallow edge solid. It also makes a shallow edge the expensive case:
 * tools/line_capture.py measures the worst line in the emulator, and tb_lines_late_lines() and
 * tb_lines_missed_lines() say on the board whether it fits.
 *
 * THE POSE IS BUILT IN main(), a new one each field (it was fixed in this program's first version).
 * Every vertex, every edge and every step is computed there, which may multiply and divide freely; tb_lines_render() only adds and stores, because
 * SDCC keeps its arithmetic helpers' arguments in an overlay the main path shares. See
 * SOLVED-PROBLEMS.
 *
 * BUILD: make APP=cube     FLASH: make APP=cube flash
 */
#include <stdint.h>
#include <tellyboy/lines.h>
#include <tellyboy/lines_asm.h>   /* the 8051 renderer's store and write position */
#include <tellyboy/video.h>
#include <tellyboy/gfx_math.h>
/* the 8-bit sine (tellyboy/gfx_math.h), in code memory */
static __code const int8_t sine[TB_GFX_SINE8_STEPS] = TB_GFX_SINE8_VALUES;

/* ---- the picture: 320 x 200, 160 bytes of two pixels each ---- */
#define PICTURE_BYTES    160u
#define PIXELS_PER_BYTE  TB_LINES_PIXELS_PER_BYTE                 /* 2 */
#define PICTURE_PIXELS   (PICTURE_BYTES * PIXELS_PER_BYTE)        /* 320 */
#define PICTURE_LINES    200u
#define CENTRE_PIXEL     (PICTURE_PIXELS / 2u)
#define CENTRE_LINE      (PICTURE_LINES / 2u)

#define LEVEL_BACKGROUND_NIBBLE  TB_LINES_PIXEL_CODE(0u)                     /* black */
#define LEVEL_LINE_NIBBLE        TB_LINES_PIXEL_CODE(TB_LINES_LEVELS - 1u)    /* white */
#define BACKGROUND_BYTE    TB_LINES_BLACK
#define LINE_BYTE          TB_LINES_WHITE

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
 * that reads as a cube. One turn is TB_GFX_SINE8_STEPS. */
#define POSE_ANGLE_X     (TB_GFX_SINE8_STEPS / 9u)    /* 28: where the tumble starts */
#define POSE_ANGLE_Y     (TB_GFX_SINE8_STEPS / 16u)   /* 16 */
/* HOW FAST IT TURNS. One turn is TB_GFX_SINE8_STEPS steps and a field is a sixtieth of a second, so at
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

/* ---- what main computes and the renderer walks: THE SNAPSHOT, one pose. tellyboy keeps three (the
 * one being built, the newest complete one, the one on the screen), which replaced this program's two
 * banks and its bank_pending byte. ---- */
typedef struct {
    uint8_t edge_top[CUBE_EDGES], edge_bottom[CUBE_EDGES];
    int16_t edge_start[CUBE_EDGES], edge_step[CUBE_EDGES];
} cube_snapshot_t;
TB_LINES_SNAPSHOTS(cube_snapshot_t);
static __xdata cube_snapshot_t * __xdata build_snapshot;
/* THE ROW LIMITS LIVE IN INTERNAL RAM, and that is a timing decision, not tidiness. They are read
 * for all twelve edges on every one of the 200 lines whether the edge is active or not; from XDATA
 * each read is a pointer load and a MOVX, and twelve edges of that came to more of the scanline
 * than the drawing did. Indirectly addressed internal RAM is one instruction. So the renderer copies
 * the field's 24 bytes of them from the snapshot into its own scratch at line 0 (two banks of them
 * took 48 bytes before). */
TB_LINES_SCRATCH __idata uint8_t  edge_top[CUBE_EDGES], edge_bottom[CUBE_EDGES];
TB_LINES_SCRATCH const __xdata cube_snapshot_t * __xdata draw_snapshot;
TB_LINES_SCRATCH __xdata int16_t  edge_position[CUBE_EDGES];      /* the renderer's accumulator, per edge */

/* ---- writing a line ----
 * The clear is a run through the second data pointer: opcode 0xA5 stores and increments it in one
 * byte and one cycle, so a run costs two instructions a byte and no address arithmetic. The marks
 * cannot use it, because they are scattered, so each one computes its address once. */
static __data uint8_t fill_value, fill_count;
static __data uint8_t mark_base_high, mark_base_low, mark_byte, mark_mask, mark_level;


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
        .db  TB_LINES_STORE
        .db  TB_LINES_STORE
        .db  TB_LINES_STORE
        .db  TB_LINES_STORE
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
        .db  TB_LINES_STORE
        djnz r7, 00098$
    00099$:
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
TB_LINES_SCRATCH __xdata uint8_t  render_edge, render_left_byte, render_right_byte;
TB_LINES_SCRATCH __data  uint8_t  render_line;
TB_LINES_SCRATCH __xdata int16_t  render_from, render_to, render_swap;

void tb_lines_render(void)
{
    tb_lines_fill_start();                 /* the write position: the line (tellyboy/lines.h) */
    fill_value = BACKGROUND_BYTE;
    fill_clear_line();
    render_line = (uint8_t)tb_lines_line;    /* one 8-bit copy, then every test below is 8-bit */

    if(tb_lines_line == 0u){
        /* THE FIELD STARTS FROM THE SNAPSHOT ALONE */
        draw_snapshot = TB_LINES_SNAPSHOT(cube_snapshot_t);
        for(render_edge = 0u; render_edge < CUBE_EDGES; render_edge++){
            edge_position[render_edge] = draw_snapshot->edge_start[render_edge];
            edge_top[render_edge] = draw_snapshot->edge_top[render_edge];
            edge_bottom[render_edge] = draw_snapshot->edge_bottom[render_edge];
        }
    }

    mark_base_high = (uint8_t)((uint16_t)tb_lines_out >> 8);
    mark_base_low  = (uint8_t)(uint16_t)tb_lines_out;

    for(render_edge = 0u; render_edge < CUBE_EDGES; render_edge++){
        if(render_line < edge_top[render_edge]
        || render_line >= edge_bottom[render_edge])
            continue;
        /* FROM WHERE IT IS TO WHERE IT WILL BE: an edge that crosses many columns in one line is
         * drawn as the run between the two, which is what keeps a shallow edge solid. */
        render_from = edge_position[render_edge] >> FIXED_SHIFT;
        edge_position[render_edge] += draw_snapshot->edge_step[render_edge];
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
                tb_lines_fill_column = render_left_byte;
                tb_lines_fill_start_at();      /* the write position: the run's first column (tellyboy/lines.h) */
                fill_value = LINE_BYTE;
                fill_count = (uint8_t)(render_right_byte - render_left_byte + 1u);
                fill_run();
            }
        }
    }
}

/* ================================================================== the model, once
 * All of this runs in main(): multiply, divide, everything. */
static __xdata int16_t vertex_pixel[CUBE_VERTICES], vertex_line[CUBE_VERTICES];
static __xdata uint8_t build_index;
static __xdata int16_t rotated_x, rotated_y, rotated_z, depth;
static __xdata int16_t from_pixel, from_line, to_pixel, to_line, span_rows;

static __xdata uint8_t pose_angle_x, pose_angle_y;

static void project_vertices(void)
{
    int16_t sin_x = sine[pose_angle_x], cos_x = sine[(uint8_t)(pose_angle_x + TB_GFX_SINE8_QUARTER)];
    int16_t sin_y = sine[pose_angle_y], cos_y = sine[(uint8_t)(pose_angle_y + TB_GFX_SINE8_QUARTER)];
    for(build_index = 0u; build_index < CUBE_VERTICES; build_index++){
        int16_t x = cube_vertex[build_index][0];
        int16_t y = cube_vertex[build_index][1];
        int16_t z = cube_vertex[build_index][2];
        /* turn about X, then about Y; the table's amplitude is undone by the shift */
        rotated_y = (int16_t)(((y * cos_x) - (z * sin_x)) >> TB_GFX_SINE8_SHIFT);
        rotated_z = (int16_t)(((y * sin_x) + (z * cos_x)) >> TB_GFX_SINE8_SHIFT);
        rotated_x = (int16_t)(((x * cos_y) + (rotated_z * sin_y)) >> TB_GFX_SINE8_SHIFT);
        rotated_z = (int16_t)(((rotated_z * cos_y) - (x * sin_y)) >> TB_GFX_SINE8_SHIFT);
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
        build_snapshot->edge_top[build_index]    = (uint8_t)from_line;
        build_snapshot->edge_bottom[build_index] = (uint8_t)to_line;
        build_snapshot->edge_start[build_index]  = (int16_t)(from_pixel << FIXED_SHIFT);
        span_rows = (int16_t)(to_line - from_line);
        /* a perfectly horizontal edge has no rows to spread over; it is drawn on its single line */
        build_snapshot->edge_step[build_index] = (span_rows > 0)
            ? (int16_t)((((int32_t)(to_pixel - from_pixel)) << FIXED_SHIFT) / span_rows)
            : 0;
    }
}

/* ================================================================== main */
static __code const tb_lines_config_t lines_config = {
    .rows = PICTURE_LINES, .columns = PICTURE_BYTES, .standard = TB_VIDEO_NTSC };
int main(void)
{
    (void)tb_lines_begin(&lines_config);

    /* the first pose, presented: on the screen from the next field */
    pose_angle_x = POSE_ANGLE_X; pose_angle_y = POSE_ANGLE_Y;
    build_snapshot = (__xdata cube_snapshot_t *)tb_lines_draw();
    project_vertices();
    build_edges();
    tb_lines_present();

    for(;;){
        /* BUILD THE NEXT POSE ONLY WHEN THE LAST ONE HAS BEEN TAKEN (tellyboy/lines.h's optional
         * "wanted" test): one pose a field, as the two banks gave, without counting anything. */
        if(tb_lines_frame_wanted()){
            pose_angle_y = (uint8_t)(pose_angle_y + TURN_PER_FRAME_Y);
            pose_angle_x = (uint8_t)(pose_angle_x + TURN_PER_FRAME_X);
            build_snapshot = (__xdata cube_snapshot_t *)tb_lines_draw();
            project_vertices();
            build_edges();
            tb_lines_present();
        }
    }
}
