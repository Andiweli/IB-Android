// DXT1/DXT5 encoder
#include "tex.h"
#include <math.h>
static int to565(const float* c) {
    auto q = [](float v, int m) {
        int i = (int)(v * m / 255.f + .5f);
        return i < 0 ? 0 : i > m ? m : i;
    };
    return q(c[0], 31) << 11 | q(c[1], 63) << 5 | q(c[2], 31);
}
static void from565(int v, int* c) {
    int r = v >> 11, g = v >> 5 & 63, b = v & 31;
    c[0] = r << 3 | r >> 2;
    c[1] = g << 2 | g >> 4;
    c[2] = b << 3 | b >> 2;
}
// px: 16 pixels RGBA. Returns the squared error of the colour.
static int indices(const uint8_t* px, int c0, int c1, uint32_t& bits) {
    int p[4][3];
    from565(c0, p[0]);
    from565(c1, p[1]);
    for (int k = 0; k < 3; k++) {
        p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
        p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
    }
    bits = 0;
    int err = 0;
    for (int i = 0; i < 16; i++) {
        int best = 1 << 30, bi = 0;
        for (int j = 0; j < 4; j++) {
            int d0 = px[i * 4] - p[j][0], d1 = px[i * 4 + 1] - p[j][1], d2 = px[i * 4 + 2] - p[j][2], d = d0 * d0 + d1 * d1 + d2 * d2;
            if (d < best) {
                best = d;
                bi = j;
            }
        }
        err += best;
        bits |= (uint32_t)bi << (2 * i);
    }
    return err;
}
static int colourBlock(const uint8_t* px, uint8_t* o) {
    float m[3] = {0, 0, 0};
    for (int i = 0; i < 16; i++)
        for (int k = 0; k < 3; k++) m[k] += px[i * 4 + k];
    for (float& v : m) v /= 16;
    float c[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; i++) {
        float r = px[i * 4] - m[0], g = px[i * 4 + 1] - m[1], b = px[i * 4 + 2] - m[2];
        c[0] += r * r;
        c[1] += r * g;
        c[2] += r * b;
        c[3] += g * g;
        c[4] += g * b;
        c[5] += b * b;
    }
    float a[3] = {c[0] + c[1] + c[2], c[1] + c[3] + c[4], c[2] + c[4] + c[5]};
    if (fabsf(a[0]) + fabsf(a[1]) + fabsf(a[2]) < 1) a[0] = c[0] + 1, a[1] = c[3] + 1, a[2] = c[5] + 1;
    for (int n = 0; n < 4; n++) {
        float x = c[0] * a[0] + c[1] * a[1] + c[2] * a[2], y = c[1] * a[0] + c[3] * a[1] + c[4] * a[2], z = c[2] * a[0] + c[4] * a[1] + c[5] * a[2],
              l = fabsf(x);
        if (fabsf(y) > l) l = fabsf(y);
        if (fabsf(z) > l) l = fabsf(z);
        if (l < 1e-6f) break;
        a[0] = x / l;
        a[1] = y / l;
        a[2] = z / l;
    }
    float l = a[0] * a[0] + a[1] * a[1] + a[2] * a[2], lo = 0, hi = 0;
    if (l > 1e-9f)
        for (int i = 0; i < 16; i++) {
            float t = ((px[i * 4] - m[0]) * a[0] + (px[i * 4 + 1] - m[1]) * a[1] + (px[i * 4 + 2] - m[2]) * a[2]) / l;
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
    float e0[3], e1[3];
    for (int k = 0; k < 3; k++) {
        e0[k] = m[k] + a[k] * hi;
        e1[k] = m[k] + a[k] * lo;
    }
    int c0 = to565(e0), c1 = to565(e1);
    uint32_t bits;
    int err = indices(px, c0, c1, bits);
    if (err > 16 && c0 != c1) {
        static const float w0[4] = {1, 0, 2 / 3.f, 1 / 3.f};
        float aa = 0, bb = 0, ab = 0, ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
        for (int i = 0; i < 16; i++) {
            float u = w0[bits >> (2 * i) & 3], v = 1 - u;
            aa += u * u;
            bb += v * v;
            ab += u * v;
            for (int k = 0; k < 3; k++) {
                ax[k] += u * px[i * 4 + k];
                bx[k] += v * px[i * 4 + k];
            }
        }
        float d = aa * bb - ab * ab;
        if (fabsf(d) > 1e-4f) {
            for (int k = 0; k < 3; k++) {
                e0[k] = (ax[k] * bb - bx[k] * ab) / d;
                e1[k] = (bx[k] * aa - ax[k] * ab) / d;
            }
            int n0 = to565(e0), n1 = to565(e1);
            uint32_t nb;
            int ne = indices(px, n0, n1, nb);
            if (ne < err) {
                err = ne;
                c0 = n0;
                c1 = n1;
                bits = nb;
            }
        }
    }
    if (c0 < c1) {
        int t = c0;
        c0 = c1;
        c1 = t;
        bits ^= 0x55555555;
    } else if (c0 == c1) bits = 0;
    o[0] = c0;
    o[1] = c0 >> 8;
    o[2] = c1;
    o[3] = c1 >> 8;
    memcpy(o + 4, &bits, 4);
    return err;
}
static void alphaBlock(const uint8_t* px, uint8_t* o) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) {
        int a = px[i * 4 + 3];
        if (a < lo) lo = a;
        if (a > hi) hi = a;
    }
    o[0] = hi;
    o[1] = lo;
    uint64_t b = 0;
    if (hi > lo)
        for (int i = 0; i < 16; i++) {
            int s = ((px[i * 4 + 3] - lo) * 7 * 2 + (hi - lo)) / (2 * (hi - lo));
            b |= (uint64_t)(s == 7 ? 0 : s == 0 ? 1 : 8 - s) << (3 * i);
        }
    for (int i = 0; i < 6; i++) o[2 + i] = b >> (8 * i);
}
void dxtEncode(const uint32_t* in, int w, int h, bool alpha, uint8_t* o) {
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
