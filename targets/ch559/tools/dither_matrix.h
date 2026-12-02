/*
 * dither_matrix.h -- the ordered dither matrices of the host encoder (tools/stream_encode.c):
 * thresholds 0..1, matrix[y % matrix_side][x % matrix_side]. Header-only: the encoder is one
 * translation unit. A pixel of grey g (0..1) is white when g >= its threshold.
 */
#ifndef DITHER_MATRIX_H
#define DITHER_MATRIX_H
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MATRIX_SIDE 8u
static double matrix[MATRIX_SIDE][MATRIX_SIDE];
static unsigned matrix_side = MATRIX_SIDE;

static void make_bayer(unsigned side)
{
    static unsigned b[MATRIX_SIDE][MATRIX_SIDE];
    b[0][0] = 0;
    for(unsigned n = 1; n < MATRIX_SIDE; n *= 2)
        for(unsigned y = 0; y < n; y++) for(unsigned x = 0; x < n; x++){
            unsigned v = 4 * b[y][x];
            b[y][x] = v; b[y][x + n] = v + 2; b[y + n][x] = v + 3; b[y + n][x + n] = v + 1;
        }
    /* the recursion puts the side x side matrix, times (8/side)^2, in the top-left corner */
    unsigned scale = (MATRIX_SIDE / side) * (MATRIX_SIDE / side);
    for(unsigned y = 0; y < side; y++) for(unsigned x = 0; x < side; x++)
        matrix[y][x] = ((double)(b[y][x] / scale) + 0.5) / (side * side);
    matrix_side = side;
}

/* Void-and-cluster (Ulichney 1993) on an 8 x 8 torus: ranks every cell so that the first k ranked cells
 * are as evenly spread as k points can be, for every k. A Gaussian of sigma 1.5 is the energy. */
#define VC_SIGMA 1.5
static double vc_energy(const int *pattern, int at, int want)
{
    double e = 0.0;
    int ax = at % (int)MATRIX_SIDE, ay = at / (int)MATRIX_SIDE;
    for(int i = 0; i < (int)(MATRIX_SIDE * MATRIX_SIDE); i++){
        if(pattern[i] != want) continue;
        int dx = abs(i % (int)MATRIX_SIDE - ax), dy = abs(i / (int)MATRIX_SIDE - ay);
        if(dx > (int)MATRIX_SIDE / 2) dx = (int)MATRIX_SIDE - dx;
        if(dy > (int)MATRIX_SIDE / 2) dy = (int)MATRIX_SIDE - dy;
        e += exp(-(dx * dx + dy * dy) / (2.0 * VC_SIGMA * VC_SIGMA));
    }
    return e;
}
static int vc_extreme(const int *pattern, int value, int tightest)   /* tightest cluster of value, or largest void */
{
    int best = -1; double best_e = 0;
    for(int i = 0; i < (int)(MATRIX_SIDE * MATRIX_SIDE); i++){
        if(pattern[i] != value) continue;
        double e = vc_energy(pattern, i, 1);
        if(best < 0 || (tightest ? e > best_e : e < best_e)){ best = i; best_e = e; }
    }
    return best;
}
static void make_blue_noise(void)
{
    enum { N = MATRIX_SIDE * MATRIX_SIDE, INITIAL = N / 10 };
    int pattern[N] = {0}, rank[N], work[N];
    unsigned seed = 1;
    for(int placed = 0; placed < INITIAL; ){
        seed = seed * 1103515245u + 12345u;
        int i = (int)((seed >> 16) % N);
        if(!pattern[i]){ pattern[i] = 1; placed++; }
    }
    for(;;){                                         /* spread the initial points evenly */
        int cluster = vc_extreme(pattern, 1, 1);
        pattern[cluster] = 0;
        int hole = vc_extreme(pattern, 0, 0);
        pattern[hole] = 1;
        if(hole == cluster) break;
    }
    memcpy(work, pattern, sizeof work);
    for(int r = INITIAL - 1; r >= 0; r--){ int c = vc_extreme(work, 1, 1); work[c] = 0; rank[c] = r; }
    memcpy(work, pattern, sizeof work);
    for(int r = INITIAL; r < N; r++){ int h = vc_extreme(work, 0, 0); work[h] = 1; rank[h] = r; }
    for(unsigned i = 0; i < (unsigned)N; i++) matrix[i / MATRIX_SIDE][i % MATRIX_SIDE] = (rank[i] + 0.5) / N;
    matrix_side = MATRIX_SIDE;
}

#endif
