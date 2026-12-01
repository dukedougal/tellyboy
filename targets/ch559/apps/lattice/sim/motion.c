/* motion.c -- does the field MOVE well, which a still picture cannot answer.
 *
 * The sweep in lattice_sim.c picked expressions on their structure in one frame. A demo is not one
 * frame, and the two ways animation fails are not visible in a still: a field can translate
 * rigidly, which looks like a photograph being slid about and is dull however good the photograph,
 * or it can change so completely between fields that it reads as noise -- the same failure that
 * made apps/alien pixel noise before its scroll was fixed.
 *
 * So each candidate is rendered as a filmstrip of frames spaced as they would be a fifth of a
 * second apart, and measured two ways:
 *
 *   churn   the fraction of pixels that differ from the frame before. Near 0 is a frozen picture;
 *           near 0.75 is unrelated frames, which is noise.
 *   rigid   the best churn obtainable by SHIFTING the previous frame by up to eight pixels in
 *           either direction. If shifting the last frame reproduces this one, the field is merely
 *           sliding, and however high its churn there is nothing happening in it.
 *
 * A field worth watching has middling churn AND a rigid score much worse than its churn -- that
 * gap is the part of the motion that is not just translation.
 *
 * FOUR WAYS THE FRAME CAN ENTER, all of which cost either nothing or one instruction a pixel:
 *   translate   x and y are offset. Free: x starts at an offset, y is a per-line constant.
 *   sweep       the frame is added to the value before the table lookup. One ADD a pixel, and it
 *               moves the SHADE BANDS through the structure rather than moving the structure.
 *   shear       the product term's per-pixel step becomes y+frame. Free: it is a line constant.
 *   both        sweep and shear together.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PICTURE_WIDTH   320u
#define PICTURE_LINES   200u
#define STATE_COUNT       4u
#define STRIP_FRAMES      4u
#define FRAME_STEP       12u     /* about a fifth of a second at 60 fields, to show real motion  */
#define SHIFT_SEARCH      8u

static const uint8_t density_for_state[STATE_COUNT] = { 0x4u, 0xCu, 0xBu, 0xFu };

typedef enum { TERM_SUM, TERM_PRODUCT, TERM_XOR, TERM_AND, TERM_OR, TERM_DIFF } term_t;
static const char *term_name[] = { "x+y", "x*y", "x^y", "x&y", "x|y", "x-y" };
typedef enum { MOVE_TRANSLATE, MOVE_SWEEP, MOVE_SHEAR, MOVE_BOTH, MOVE_COUNT } move_t;
static const char *move_name[MOVE_COUNT] = { "translate", "sweep", "shear", "sweep+shear" };
/* THE PERSONALITIES ARE REDUCTIONS, NOT EXPRESSIONS, and that is a deliberate choice about cost.
 * Changing the expression means a different inner loop, so several expressions means several loops
 * and a branch to pick one. Changing the REDUCTION means rewriting a 256-byte table, which happens
 * on the cold path between fields and costs the inner loop nothing at all -- the loop still does
 * one MOVX. So the demo keeps one expression and swaps the table, and every personality runs at
 * exactly the same speed. */
typedef enum { REDUCE_HIGH_PAIR, REDUCE_POPCOUNT, REDUCE_LOW_ZEROS, REDUCE_BITS_3_4,
               REDUCE_THRESHOLDS, REDUCE_GRAY, REDUCE_BITS_4_5, REDUCE_COUNT } reduce_t;
static const char *reduce_name[REDUCE_COUNT] =
    { "high-pair", "popcount", "low-zeros", "bits-3-4", "thresholds", "gray", "bits-4-5" };

static uint8_t term_value(term_t t, uint8_t x, uint8_t y)
{
    switch (t) {
    case TERM_SUM:     return (uint8_t)(x + y);
    case TERM_PRODUCT: return (uint8_t)(x * y);
    case TERM_XOR:     return (uint8_t)(x ^ y);
    case TERM_AND:     return (uint8_t)(x & y);
    case TERM_OR:      return (uint8_t)(x | y);
    default:           return (uint8_t)(x - y);
    }
}
static uint8_t reduce_value(reduce_t r, uint8_t v)
{
    switch (r) {
    case REDUCE_HIGH_PAIR:  return (uint8_t)(v >> 6);                    /* four broad bands    */
    case REDUCE_POPCOUNT:   { uint8_t bits = 0u, w = v; while (w) { bits = (uint8_t)(bits + (w & 1u)); w >>= 1; } return (uint8_t)(bits & 3u); }
    case REDUCE_LOW_ZEROS:  { uint8_t n = 0u; if (!v) return 3u; while (!(v & 1u)) { v >>= 1; n++; } return (uint8_t)(n > 3u ? 3u : n); }
    case REDUCE_BITS_3_4:   return (uint8_t)((v >> 3) & 3u);              /* a middling scale    */
    case REDUCE_THRESHOLDS: return (uint8_t)(v < 64u ? 0u : v < 112u ? 1u : v < 176u ? 2u : 3u);
    case REDUCE_GRAY:       return (uint8_t)(((v ^ (v >> 1)) >> 6) & 3u); /* Gray code: bands    */
                                                                          /* that never jump two */
    default:                return (uint8_t)((v >> 4) & 3u);              /* twice as many bands */
    }
}

typedef struct { term_t term_a, term_b; reduce_t reduce; move_t move; } candidate_t;

static uint8_t shade_at(const candidate_t *c, unsigned px, unsigned py, uint8_t frame)
{
    uint8_t x = (uint8_t)px, y = (uint8_t)py;
    uint8_t xa = x, ya = y;
    if (c->move == MOVE_TRANSLATE) { xa = (uint8_t)(x + frame); ya = (uint8_t)(y - frame); }
    if (c->move == MOVE_SHEAR || c->move == MOVE_BOTH) ya = (uint8_t)(y + (frame >> 1));
    uint8_t value = (uint8_t)(term_value(c->term_a, xa, ya) + term_value(c->term_b, xa, ya));
    if (c->move == MOVE_SWEEP || c->move == MOVE_BOTH) value = (uint8_t)(value + frame);
    return reduce_value(c->reduce, value);
}

static uint8_t grey_for_state(uint8_t s)
{
    static const uint8_t ones[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
    return (uint8_t)(ones[density_for_state[s & 3u] & 0xFu] * 255u / 4u);
}

static void write_bmp(const char *path, const uint8_t *grey, unsigned width, unsigned height)
{
    unsigned row_bytes = (width * 3u + 3u) & ~3u;
    unsigned file_bytes = 54u + row_bytes * height;
    unsigned char header[54] = {0}, pad[3] = {0,0,0};
    header[0]='B'; header[1]='M';
    header[2]=(unsigned char)file_bytes; header[3]=(unsigned char)(file_bytes>>8);
    header[4]=(unsigned char)(file_bytes>>16); header[5]=(unsigned char)(file_bytes>>24);
    header[10]=54; header[14]=40;
    header[18]=(unsigned char)width;  header[19]=(unsigned char)(width>>8);
    header[20]=(unsigned char)(width>>16);
    header[22]=(unsigned char)height; header[23]=(unsigned char)(height>>8);
    header[26]=1; header[28]=24;
    FILE *f = fopen(path,"wb"); if(!f){perror(path);return;}
    fwrite(header,1,sizeof header,f);
    for (unsigned y = height; y-- > 0;) {
        for (unsigned x = 0u; x < width; x++) {
            unsigned char v = grey[y*width+x];
            fwrite(&v,1,1,f); fwrite(&v,1,1,f); fwrite(&v,1,1,f);
        }
        fwrite(pad,1,row_bytes-width*3u,f);
    }
    fclose(f);
}

#define STRIP_SHRINK 2u
#define CELL_W (PICTURE_WIDTH / STRIP_SHRINK)
#define CELL_H (PICTURE_LINES / STRIP_SHRINK)
#define STRIP_GAP 4u
#define STRIP_W (STRIP_FRAMES * (CELL_W + STRIP_GAP) + STRIP_GAP)

static uint8_t frame_shades[STRIP_FRAMES][PICTURE_LINES * PICTURE_WIDTH];

int main(void)
{
    /* The four best-scoring expressions from lattice_sim.c, each tried with all four ways of
     * moving. The expressions are not being re-chosen here -- only the motion is. */
    /* ONE expression, chosen by lattice_sim.c, with every reduction tried against it. */
    static const struct { term_t a, b; reduce_t r; } SHAPES[] = {
        { TERM_SUM, TERM_AND, REDUCE_HIGH_PAIR  },
        { TERM_SUM, TERM_AND, REDUCE_POPCOUNT   },
        { TERM_SUM, TERM_AND, REDUCE_LOW_ZEROS  },
        { TERM_SUM, TERM_AND, REDUCE_BITS_3_4   },
        { TERM_SUM, TERM_AND, REDUCE_THRESHOLDS },
        { TERM_SUM, TERM_AND, REDUCE_GRAY       },
        { TERM_SUM, TERM_AND, REDUCE_BITS_4_5   },
    };
    static uint8_t strip[CELL_H * STRIP_W];

    printf("%-28s %-12s %7s %7s %7s\n", "field", "motion", "churn", "rigid", "gap");
    for (unsigned s = 0u; s < sizeof SHAPES / sizeof SHAPES[0]; s++)
    for (unsigned m = MOVE_BOTH; m < MOVE_COUNT; m++) {
        candidate_t c = { SHAPES[s].a, SHAPES[s].b, SHAPES[s].r, (move_t)m };
        for (unsigned f = 0u; f < STRIP_FRAMES; f++)
            for (unsigned y = 0u; y < PICTURE_LINES; y++)
                for (unsigned x = 0u; x < PICTURE_WIDTH; x++)
                    frame_shades[f][y*PICTURE_WIDTH+x] =
                        shade_at(&c, x, y, (uint8_t)(f * FRAME_STEP));

        /* churn between consecutive frames, and the best any pure shift could do */
        unsigned differ = 0u, counted = 0u;
        for (unsigned y = 0u; y < PICTURE_LINES; y++)
            for (unsigned x = 0u; x < PICTURE_WIDTH; x++, counted++)
                if (frame_shades[1][y*PICTURE_WIDTH+x] != frame_shades[0][y*PICTURE_WIDTH+x]) differ++;
        double churn = (double)differ / counted;

        double rigid = 1.0;
        for (int dx = -(int)SHIFT_SEARCH; dx <= (int)SHIFT_SEARCH; dx++)
        for (int dy = -(int)SHIFT_SEARCH; dy <= (int)SHIFT_SEARCH; dy++) {
            unsigned bad = 0u, seen = 0u;
            for (unsigned y = SHIFT_SEARCH; y < PICTURE_LINES - SHIFT_SEARCH; y++)
                for (unsigned x = SHIFT_SEARCH; x < PICTURE_WIDTH - SHIFT_SEARCH; x++, seen++)
                    if (frame_shades[1][y*PICTURE_WIDTH+x] !=
                        frame_shades[0][(unsigned)((int)y+dy)*PICTURE_WIDTH + (unsigned)((int)x+dx)]) bad++;
            double here = (double)bad / seen;
            if (here < rigid) rigid = here;
        }
        char label[64];
        snprintf(label, sizeof label, "(%s)+(%s) -> %s",
                 term_name[c.term_a], term_name[c.term_b], reduce_name[c.reduce]);
        printf("%-28s %-12s %7.3f %7.3f %7.3f\n", label, move_name[m], churn, rigid, churn - rigid);

        memset(strip, 0, sizeof strip);
        for (unsigned f = 0u; f < STRIP_FRAMES; f++) {
            unsigned cell_x = STRIP_GAP + f * (CELL_W + STRIP_GAP);
            for (unsigned y = 0u; y + 1u < CELL_H; y++)
                for (unsigned x = 0u; x < CELL_W; x++)
                    strip[y*STRIP_W + cell_x + x] =
                        grey_for_state(frame_shades[f][(y*STRIP_SHRINK)*PICTURE_WIDTH + x*STRIP_SHRINK]);
        }
        char path[256];
        snprintf(path, sizeof path, "out/motion-%u-%u.bmp", s, m);
        write_bmp(path, strip, STRIP_W, CELL_H);
    }
    return 0;
}
