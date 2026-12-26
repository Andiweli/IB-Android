// PVRTC1 software decoder (square power-of-two textures, wrapping).
#include "hsa.h"
#include <arm_neon.h>
// both colours of a block, r g b in 5 bits, a in 4
struct Two {
    int16_t v[8];
};
static void colours(uint32_t w, Two& t) {
    int16_t* o = t.v;
    if (w & 0x8000) o[0] = w >> 10 & 31, o[1] = w >> 5 & 31, o[2] = (w >> 1 & 15) << 1 | (w >> 4 & 1), o[3] = 15;
    else {
        o[0] = (w >> 8 & 15) << 1 | (w >> 11 & 1), o[1] = (w >> 4 & 15) << 1 | (w >> 7 & 1);
        o[2] = (w >> 1 & 7) << 2 | (w >> 2 & 3), o[3] = (w >> 12 & 7) << 1;
    }
    w >>= 16;
    o += 4;
    if (w & 0x8000) o[0] = w >> 10 & 31, o[1] = w >> 5 & 31, o[2] = w & 31, o[3] = 15;
    else {
        o[0] = (w >> 8 & 15) << 1 | (w >> 11 & 1), o[1] = (w >> 4 & 15) << 1 | (w >> 7 & 1);
        o[2] = (w & 15) << 1 | (w >> 3 & 1), o[3] = (w >> 12 & 7) << 1;
    }
}
static uint32_t morton(uint32_t x, uint32_t y, uint32_t mn) {
    uint32_t r = 0;
    int s = 0;
    for (uint32_t b = 1; b < mn; b <<= 1, s++) {
        if (y & b) r |= b << s;
        if (x & b) r |= b << (s + 1);
    }
    return r | ((x > y ? x : y) >> s) << (2 * s);
}
bool pvrtcDecode(const void* data, int w, int h, bool two, uint32_t* out) {
    const uint32_t* in = (const uint32_t*)data;
    int bw = two ? 8 : 4, nx = w / bw, ny = h / 4;
    if (nx < 2) nx = 2;
    if (ny < 2) ny = 2;
    int W = nx * bw, H = ny * 4, P = W + 2; // the weights have one more pixel on each side, a copy of the opposite one
    std::vector<Two> col(nx * ny), row(nx + 1);
    std::vector<uint8_t> weights(P * (H + 2));
    uint8_t* mod = &weights[P + 1];
    uint32_t mn = nx < ny ? nx : ny;
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            uint32_t i = morton(x, y, mn);
            uint32_t m = in[i * 2], c = in[i * 2 + 1];
            colours(c, col[y * nx + x]);
            bool md = c & 1;
            static const uint8_t t0[4] = {0, 3, 5, 8}, t1[4] = {0, 4, 0x14, 8};
            for (int j = 0; j < 4; j++) {
                uint8_t* o = &mod[(y * 4 + j) * P + x * bw];
                if (!two) {
                    const uint8_t* t = md ? t1 : t0;
                    uint32_t b = m >> (j * 8);
                    o[0] = t[b & 3], o[1] = t[b >> 2 & 3], o[2] = t[b >> 4 & 3], o[3] = t[b >> 6 & 3];
                } else if (!md) {
                    uint32_t b = m >> (j * 8);
                    for (int k = 0; k < 8; k++) o[k] = (b >> k & 1) << 3;
                } else {
                    uint8_t f = m & 1 ? (m >> 20 & 1) ? 0x40 : 0x20 : 0;
                    for (int k = 0; k < 8; k++) {
                        if ((j ^ k) & 1) o[k] = 0x80 | f;
                        else {
                            int v = m >> ((j * 8 + k) & ~1) & 3;
                            if (k == 0 && j == 0) v = (m & 2) | (m >> 1 & 1);
                            else if (k == 4 && j == 2) v = (m >> 20 & 2) | (m >> 21 & 1);
                            o[k] = t0[v];
                        }
                    }
                }
            }
        }
    if (two) {
        // every second pixel is the mean of its neighbours, which are never of this kind themselves within a block, but may be next to another one
        for (int y = 0; y < H; y++) {
            uint8_t* o = &mod[y * P];
            o[-1] = o[W - 1], o[W] = o[0];
        }
        memcpy(&mod[-P - 1], &mod[(H - 1) * P - 1], P);
        memcpy(&mod[H * P - 1], &mod[-1], P);
        std::vector<uint8_t> n = weights;
        uint8_t* to = &n[P + 1];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x += bw) {
                const uint8_t* c = &mod[y * P + x];
                if (!((c[0] | c[1]) & 0x80)) continue;
                for (int k = 0; k < bw; k++) {
                    const uint8_t* p = c + k;
                    if (!(*p & 0x80)) continue;
                    int l = p[-1] & 31, r = p[1] & 31, u = p[-P] & 31, d = p[P] & 31;
                    to[y * P + x + k] = *p & 0x20 ? (l + r + 1) / 2 : *p & 0x40 ? (u + d + 1) / 2 : (l + r + u + d + 2) / 4;
                }
            }
        weights.swap(n);
        mod = &weights[P + 1];
    }
    // the colours lie at the middle of the blocks, between them they are interpolated
    int hx = bw / 2, s = two ? 1 : 0;
    const int16_t s1[8] = {(int16_t)(-1 - s), (int16_t)(-1 - s), (int16_t)(-1 - s), (int16_t)-s, (int16_t)(-1 - s), (int16_t)(-1 - s), (int16_t)(-1 - s), (int16_t)-s},
                  s2[8] = {(int16_t)(-6 - s), (int16_t)(-6 - s), (int16_t)(-6 - s), (int16_t)(-4 - s), (int16_t)(-6 - s), (int16_t)(-6 - s), (int16_t)(-6 - s), (int16_t)(-4 - s)};
    int16x8_t S1 = vld1q_s16(s1), S2 = vld1q_s16(s2);
    for (int y = 0; y < h; y++) {
        int yy = y - 2 + H, y0 = (yy / 4) % ny, y1 = (y0 + 1) % ny, fy = yy % 4;
        const Two *u = &col[y0 * nx], *d = &col[y1 * nx];
        for (int x = 0; x < nx; x++) vst1q_s16(row[x].v, vmlaq_n_s16(vmulq_n_s16(vld1q_s16(u[x].v), 4 - fy), vld1q_s16(d[x].v), fy));
        row[nx] = row[0];
        const uint8_t* m = &mod[y * P];
        uint32_t* o = out + (size_t)y * w;
        for (int x = 0, b = nx - 1, k = hx; x < w; b = b + 1 == nx ? 0 : b + 1, k = 0) {
            int16x8_t l = vld1q_s16(row[b].v), step = vsubq_s16(vld1q_s16(row[b + 1].v), l), v = vmlaq_n_s16(vmulq_n_s16(l, bw), step, k);
            for (; k < bw && x < w; k++, x++, v = vaddq_s16(v, step)) {
                int16x8_t c = vaddq_s16(vshlq_s16(v, S1), vshlq_s16(v, S2));
                int16x4_t p = vget_low_s16(c), q = vget_high_s16(c);
                int16x4_t r = vshr_n_s16(vmla_n_s16(vshl_n_s16(p, 3), vsub_s16(q, p), m[x] & 15), 3);
                if (m[x] & 16) r = vset_lane_s16(0, r, 3);
                vst1_lane_u32(o + x, vreinterpret_u32_u8(vqmovun_s16(vcombine_s16(r, r))), 0);
            }
        }
    }
    return true;
}
