// ETC2 encoder: the colours in the two ways ETC1 already knew, the transparency as EAC
#include "tex.h"
#include <string.h>
static const int T[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
static int clamp(int v, int m) { return v < 0 ? 0 : v > m ? m : v; }
struct Half {
    int table, err;
    uint32_t bits; // 2 per pixel in the order given: 1 = the larger step, 2 = downwards
};
// The best table for 8 pixels around the colour c. All three channels move by the same step m, so the error is 3m^2 - 2m(sum of the differences) + a
// part that does not depend on the table.
static Half half(const int (*px)[3], const int* c) {
    int s[8], fix = 0;
    for (int i = 0; i < 8; i++) {
        int r = px[i][0] - c[0], g = px[i][1] - c[1], b = px[i][2] - c[2];
        s[i] = r + g + b;
        fix += r * r + g * g + b * b;
    }
    Half best = {0, 1 << 30, 0};
    for (int t = 0; t < 8; t++) {
        int a = T[t][0], b = T[t][1], cut = 3 * (a + b), e = 0;
        uint32_t bits = 0;
        for (int i = 0; i < 8; i++) {
            int v = s[i] < 0 ? -s[i] : s[i];
            bool big = 2 * v > cut;
            int m = big ? b : a;
            e += 3 * m * m - 2 * m * v;
            bits |= (uint32_t)(big | (s[i] < 0) << 1) << (2 * i);
        }
        if (e < best.err) best = {t, e, bits};
    }
    best.err += fix;
    return best;
}
static void colourBlock(const uint8_t* px, uint8_t* o) {
    int best = 1 << 30;
    uint64_t code = 0;
    for (int flip = 0; flip < 2; flip++) {
        int p[2][8][3], sum[2][3] = {{0, 0, 0}, {0, 0, 0}}, n[2] = {0, 0}, at[2][8];
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
                int h = flip ? y >> 1 : x >> 1, k = n[h]++;
                at[h][k] = x * 4 + y;
                for (int c = 0; c < 3; c++) sum[h][c] += p[h][k][c] = px[(y * 4 + x) * 4 + c];
            }
        int q[2][3], c[2][3];
        bool diff = true;
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 3; k++) q[h][k] = (sum[h][k] * 31 + 1020) / 2040;
        for (int k = 0; k < 3; k++) diff &= q[1][k] - q[0][k] >= -4 && q[1][k] - q[0][k] <= 3;
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 3; k++)
                if (diff) c[h][k] = q[h][k] << 3 | q[h][k] >> 2;
                else q[h][k] = (sum[h][k] * 15 + 1020) / 2040, c[h][k] = q[h][k] * 17;
        Half a = half(p[0], c[0]);
        if (a.err >= best) continue;
        Half b = half(p[1], c[1]);
        if (a.err + b.err >= best) continue;
        best = a.err + b.err;
        uint32_t hi, lo = 0;
        if (diff) hi = q[0][0] << 27 | ((q[1][0] - q[0][0]) & 7) << 24 | q[0][1] << 19 | ((q[1][1] - q[0][1]) & 7) << 16 | q[0][2] << 11 | ((q[1][2] - q[0][2]) & 7) << 8 | 2;
        else hi = q[0][0] << 28 | q[1][0] << 24 | q[0][1] << 20 | q[1][1] << 16 | q[0][2] << 12 | q[1][2] << 8;
        hi |= a.table << 5 | b.table << 2 | flip;
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 8; k++) {
                uint32_t v = (h ? b.bits : a.bits) >> (2 * k) & 3;
                lo |= (v & 1) << at[h][k] | (v >> 1) << (at[h][k] + 16);
            }
        code = (uint64_t)hi << 32 | lo;
    }
    for (int i = 0; i < 8; i++) o[i] = code >> (56 - 8 * i);
}
static const int8_t E[16][8] = {{-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10}, {-2, -6, -8, -10, 1, 5, 7, 9},
    {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9}, {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9},
    {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};
static void alphaBlock(const uint8_t* px, uint8_t* o) {
    int lo = 255, hi = 0, a[16];
    for (int i = 0; i < 16; i++) {
        a[i] = px[i * 4 + 3];
        if (a[i] < lo) lo = a[i];
        if (a[i] > hi) hi = a[i];
    }
    int best = 1 << 30, base = lo, mul = 1, table = 13;
    uint64_t bits = 0;
    if (lo == hi) // the fifth step of this table is 0
        for (int i = 0; i < 16; i++) bits |= 4ull << (3 * i);
    else
        for (int t = 0; t < 16 && best; t++) {
            int span = E[t][7] - E[t][3], m = clamp((hi - lo + span - 1) / span, 15), b = clamp(lo - E[t][3] * m, 255), e = 0;
            if (!m) m = 1;
            uint64_t g = 0;
            int v[8];
            for (int k = 0; k < 8; k++) v[k] = clamp(b + E[t][k] * m, 255);
            for (int i = 0; i < 16 && e < best; i++) {
                int d = 1 << 30, w = 0;
                for (int k = 0; k < 8; k++) {
                    int x = (a[i] - v[k]) * (a[i] - v[k]);
                    if (x < d) d = x, w = k;
                }
                e += d;
                g |= (uint64_t)w << (3 * i);
            }
            if (e < best) best = e, bits = g, base = b, mul = m, table = t;
        }
    uint64_t c = (uint64_t)base << 56 | (uint64_t)mul << 52 | (uint64_t)table << 48;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) c |= (bits >> (3 * (y * 4 + x)) & 7) << (45 - 3 * (x * 4 + y));
    for (int i = 0; i < 8; i++) o[i] = c >> (56 - 8 * i);
}
void etcEncode(const uint32_t* in, int w, int h, bool alpha, uint8_t* o) {
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w; x += 4) {
            uint32_t b[16];
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) b[j * 4 + i] = in[(y + j < h ? y + j : h - 1) * (size_t)w + (x + i < w ? x + i : w - 1)];
            if (alpha) {
                alphaBlock((uint8_t*)b, o);
                o += 8;
            }
            colourBlock((uint8_t*)b, o);
            o += 8;
        }
}
