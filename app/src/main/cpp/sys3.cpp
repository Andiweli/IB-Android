// More of the C library, Mach, CommonCrypto and CoreFoundation that only this game uses: wide strings, checksums, semaphores and many functions of
// crash reporters and statistics that may simply fail.
#include "hsa.h"
#include <condition_variable>
#include <errno.h>
#include <math.h>
#include <mutex>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#define A(...) alignThunk(F(+__VA_ARGS__))
#define V(...) variadic(F(+__VA_ARGS__))
typedef uint32_t W; // wchar_t has 32 bits in both systems
// ---- wide strings (Android before 5.0 has some of them only as placeholders)
static size_t wlen(const W* s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static W* wchr(const W* s, W c) {
    for (;; s++) {
        if (*s == c) return (W*)s;
        if (!*s) return nullptr;
    }
}
static W* wrchr(const W* s, W c) {
    const W* r = nullptr;
    for (;; s++) {
        if (*s == c) r = s;
        if (!*s) return (W*)r;
    }
}
static int wcmp(const W* a, const W* b) {
    while (*a && *a == *b) a++, b++;
    return *a < *b ? -1 : *a > *b;
}
static W* wcpy(W* d, const W* s) {
    memcpy(d, s, (wlen(s) + 1) * 4);
    return d;
}
static W* wcat(W* d, const W* s) {
    wcpy(d + wlen(d), s);
    return d;
}
static W* wncpy(W* d, const W* s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
static W* wstr(const W* s, const W* f) {
    size_t n = wlen(f);
    if (!n) return (W*)s;
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] == f[i]) i++;
        if (i == n) return (W*)s;
    }
    return nullptr;
}
static double wtod(const W* s, W** e) {
    char t[64];
    size_t n = 0;
    while (n < sizeof t - 1 && s[n] && s[n] < 128) t[n] = (char)s[n], n++;
    t[n] = 0;
    char* q;
    double v = strtod(t, &q);
    if (e) *e = (W*)s + (q - t);
    return v;
}
// ---- MD5, SHA-1, AES-CBC
static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
static std::vector<uint8_t> padded(const uint8_t* p, size_t n, bool big) {
    std::vector<uint8_t> m(p, p + n);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) m.push_back((uint8_t)(bits >> (big ? 56 - i * 8 : i * 8)));
    return m;
}
static uint8_t* md5(const uint8_t* p, uint32_t n, uint8_t* out) {
    static const int R[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    auto m = padded(p, n, false);
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
        memcpy(w, &m[o], 64);
        for (int i = 0; i < 64; i++) {
            uint32_t f;
            int g;
            switch (i / 16) {
            case 0: f = (b & c) | (~b & d), g = i; break;
            case 1: f = (d & b) | (~d & c), g = (5 * i + 1) & 15; break;
            case 2: f = b ^ c ^ d, g = (3 * i + 5) & 15; break;
            default: f = c ^ (b | ~d), g = (7 * i) & 15;
            }
            uint32_t k = (uint32_t)(int64_t)floor(fabs(sin(i + 1.)) * 4294967296.);
            uint32_t t = d;
            d = c;
            c = b;
            b += rol(a + f + k + w[g], R[i / 16][i & 3]);
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    memcpy(out, h, 16);
    return out;
}
static uint8_t* sha1(const uint8_t* p, uint32_t n, uint8_t* out) {
    uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    auto m = padded(p, n, true);
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 16; i++) w[i] = m[o + i * 4] << 24 | m[o + i * 4 + 1] << 16 | m[o + i * 4 + 2] << 8 | m[o + i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        for (int i = 0; i < 80; i++) {
            uint32_t f = i < 20 ? ((b & c) | (~b & d)) + 0x5a827999 : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1
                       : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdc : (b ^ c ^ d) + 0xca62c1d6;
            uint32_t t = rol(a, 5) + f + e + w[i];
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    for (int i = 0; i < 5; i++)
        for (int k = 0; k < 4; k++) out[i * 4 + k] = (uint8_t)(h[i] >> (24 - k * 8));
    return out;
}
struct Aes {
    uint8_t s[256], inv[256], rk[240];
    int rounds;
    static uint8_t x2(uint8_t a) { return (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1b : 0)); }
    static uint8_t mul(uint8_t a, uint8_t b) {
        uint8_t r = 0;
        for (; b; b >>= 1, a = x2(a))
            if (b & 1) r ^= a;
        return r;
    }
    Aes(const uint8_t* key, int len) {
        uint8_t p = 1, q = 1;
        do { // walks through all values and their inverses
            p = (uint8_t)(p ^ x2(p));
            q ^= q << 1;
            q ^= q << 2;
            q ^= q << 4;
            if (q & 0x80) q ^= 9;
            uint8_t v = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
            s[p] = v;
        } while (p != 1);
        s[0] = 0x63;
        for (int i = 0; i < 256; i++) inv[s[i]] = (uint8_t)i;
        int nk = len / 4;
        rounds = nk + 6;
        memcpy(rk, key, len);
        uint8_t rc = 1;
        for (int i = nk; i < 4 * (rounds + 1); i++) {
            uint8_t t[4];
            memcpy(t, rk + (i - 1) * 4, 4);
            if (i % nk == 0) {
                uint8_t f = t[0];
                t[0] = s[t[1]] ^ rc;
                t[1] = s[t[2]];
                t[2] = s[t[3]];
                t[3] = s[f];
                rc = x2(rc);
            } else if (nk > 6 && i % nk == 4)
                for (auto& c : t) c = s[c];
            for (int k = 0; k < 4; k++) rk[i * 4 + k] = rk[(i - nk) * 4 + k] ^ t[k];
        }
    }
    void add(uint8_t* b, int r) {
        for (int i = 0; i < 16; i++) b[i] ^= rk[r * 16 + i];
    }
    void enc(uint8_t* b) {
        add(b, 0);
        for (int r = 1; r <= rounds; r++) {
            uint8_t t[16];
            for (int i = 0; i < 16; i++) t[i] = s[b[(i + (i & 3) * 4) & 15]];
            for (int c = 0; c < 16; c += 4) {
                uint8_t* q = t + c;
                if (r < rounds) {
                    uint8_t a = q[0] ^ q[1] ^ q[2] ^ q[3], f = q[0];
                    for (int k = 0; k < 4; k++) b[c + k] = q[k] ^ a ^ x2(q[k] ^ (k < 3 ? q[k + 1] : f));
                } else memcpy(b + c, q, 4);
            }
            add(b, r);
        }
    }
    void dec(uint8_t* b) {
        add(b, rounds);
        for (int r = rounds - 1; r >= 0; r--) {
            uint8_t t[16];
            for (int i = 0; i < 16; i++) t[(i + (i & 3) * 4) & 15] = inv[b[i]];
            add(t, r);
            for (int c = 0; c < 16; c += 4) {
                uint8_t* q = t + c;
                if (r)
                    for (int k = 0; k < 4; k++) b[c + k] = mul(q[k], 14) ^ mul(q[(k + 1) & 3], 11) ^ mul(q[(k + 2) & 3], 13) ^ mul(q[(k + 3) & 3], 9);
                else memcpy(b + c, q, 4);
            }
        }
    }
};
// CommonCrypto: 0 = done, -4300 = wrong parameter, -4301 = buffer too small, -4303 = length not a multiple of 16
static int ccCrypt(uint32_t op, uint32_t alg, uint32_t opt, const uint8_t* key, size_t kl, const uint8_t* iv, const uint8_t* in, size_t n, uint8_t* out,
    size_t room, size_t* moved) {
    if (alg != 0 || (kl != 16 && kl != 24 && kl != 32)) {
        LOG("CCCrypt: algorithm %u, key %u", alg, (unsigned)kl);
        return -4300;
    }
    bool pad = opt & 1, ecb = opt & 2;
    size_t need = op == 0 && pad ? (n / 16 + 1) * 16 : n;
    if (moved) *moved = need;
    if (room < need) return -4301;
    if ((op || !pad) && n % 16) return -4303;
    Aes a(key, (int)kl);
    uint8_t c[16] = {};
    if (iv) memcpy(c, iv, 16);
    for (size_t o = 0; o < need; o += 16) {
        uint8_t b[16];
        size_t k = n - o < 16 ? n - o : 16;
        if (o >= n) k = 0;
        memcpy(b, in + o, k);
        memset(b + k, (int)(16 - k), 16 - k);
        if (op == 0) {
            if (!ecb)
                for (int i = 0; i < 16; i++) b[i] ^= c[i];
            a.enc(b);
            memcpy(c, b, 16);
        } else {
            uint8_t was[16];
            memcpy(was, b, 16);
            a.dec(b);
            if (!ecb)
                for (int i = 0; i < 16; i++) b[i] ^= c[i];
            memcpy(c, was, 16);
        }
        memcpy(out + o, b, 16);
    }
    if (op && pad && need) {
        uint8_t k = out[need - 1];
        if (k && k <= 16 && moved) *moved = need - k;
    }
    return 0;
}
// ---- dispatch semaphores
struct Sem {
    void* isa;
    std::mutex m;
    std::condition_variable c;
    long n;
};
struct B16 {
    uint8_t b[16];
};
struct T6 {
    CGFloat v[6];
};
struct R4 {
    CGFloat x, y, w, h;
};
void setupSys3() {
#define H(n) {"_" #n, alignThunk(F(n))}
    addSyms({{"_wcslen", A(wlen)}, {"_wcschr", A(wchr)}, {"_wcsrchr", A(wrchr)}, {"_wcscmp", A(wcmp)}, {"_wcscpy", A(wcpy)}, {"_wcscat", A(wcat)},
        {"_wcsncpy", A(wncpy)}, {"_wcsstr", A(wstr)}, {"_wcstod", A(wtod)}, {"_CC_MD5", A(md5)}, {"_CC_SHA1", A(sha1)}, {"_CCCrypt", A(ccCrypt)}});
    addSyms({H(access), H(getpid), H(gmtime_r), H(mkstemp), H(strdup), H(utimes), {"_arc4random", A([]() -> uint32_t { return (uint32_t)lrand48() << 1 ^ (uint32_t)mrand48(); })},
        {"_exp2f", A([](float a) -> float { return powf(2, a); })}, {"_ldexpf", A([](float a, int n) -> float { return ldexpf(a, n); })},
        {"_pause", A([]() -> int { return usleep(1000000), -1; })}, {"_getprogname", A([]() -> const char* { return "SwordGame"; })},
        {"_sigaction", A([](int, const void*, void* old) -> int {
             if (old) memset(old, 0, sizeof(void*) + 8);
             return 0;
         })},
        {"_sigaltstack", F(hsa_ret0)}, {"_dladdr", F(hsa_ret0)}, {"_ioctl", A([]() -> int { return -1; })},
        {"_getsockname", A([]() -> int { return -1; })}, {"_getsockopt", A([]() -> int { return -1; })}, {"_getaddrinfo", A([]() -> int { return 8; })},
        {"_freeaddrinfo", F(hsa_ret0)}, {"_link_ntoa", A([]() -> const char* { return ""; })},
        {"___snprintf_chk", V([](uptr* f, char* s) -> uptr {
             std::string t = gformat((char*)f[4], VA::make(f, 5, s));
             if (size_t n = f[1]) {
                 size_t k = t.size() < n - 1 ? t.size() : n - 1;
                 memcpy((void*)f[0], t.data(), k);
                 ((char*)f[0])[k] = 0;
             }
             return t.size();
         })}});
    // locks and semaphores
    addSyms({{"_OSMemoryBarrier", A([]() { __sync_synchronize(); })}, {"_OSSpinLockLock", A([](volatile int* p) {
                                                                           for (int n = 0; !__sync_bool_compare_and_swap(p, 0, 1); n++)
                                                                               if (n > 50) usleep(100);
                                                                       })},
        {"_OSSpinLockUnlock", A([](volatile int* p) {
             __sync_synchronize();
             *p = 0;
         })},
        {"_dispatch_queue_create", A([](const char* n, void*) -> void* {
             LOG("dispatch queue %s", n ? n : "-");
             return calloc(1, 32);
         })},
        {"_dispatch_release", F(hsa_ret0)}, {"_dispatch_semaphore_create", A([](long n) -> void* {
                                                 auto* s = new Sem;
                                                 s->n = n;
                                                 return s;
                                             })},
        {"_dispatch_semaphore_signal", A([](Sem* s) -> long {
             std::lock_guard<std::mutex> l(s->m);
             s->n++;
             s->c.notify_one();
             return 0;
         })},
#ifdef __aarch64__
        {"_dispatch_semaphore_wait", A([](Sem* s, uint64_t t) -> long {
#else
        {"_dispatch_semaphore_wait", A([](Sem* s, uint32_t, uint64_t t) -> long {
#endif
             std::unique_lock<std::mutex> l(s->m);
             while (s->n <= 0) {
                 if (!t) return 49;
                 if (t == ~0ull) s->c.wait(l);
                 else if (s->c.wait_for(l, std::chrono::milliseconds(100)) == std::cv_status::timeout) return 49;
             }
             s->n--;
             return 0;
         })}});
    // memory of the kernel's kind
    static uptr page = 4096;
    static uint8_t zeros[64];
    addSyms({{"_vm_page_size", &page}, {"_NDR_record", zeros}, {"_UIBackgroundTaskInvalid", zeros}, {"__OBJC_EHTYPE_id", zeros},
        {"_vm_allocate", A([](uint32_t, void** a, size_t n, int) -> int {
             void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
             if (p == MAP_FAILED) return 3;
             *a = p;
             return 0;
         })},
        {"_vm_deallocate", A([](uint32_t, void* a, size_t n) -> int { return munmap(a, n) ? 1 : 0; })}, {"_vm_protect", F(hsa_ret0)},
        {"_vm_read_overwrite", A([](uint32_t, const void* a, size_t n, void* d, uptr* o) -> int {
             memcpy(d, a, n);
             if (o) *o = n;
             return 0;
         })},
        {"_mach_thread_self", A([]() -> int { return gettid(); })}});
    for (const char* n : {"_vm_map", "_mach_make_memory_entry_64", "_mach_msg", "_mach_port_allocate", "_mach_port_insert_right", "_mach_port_mod_refs",
             "_mach_port_move_member", "_mach_port_request_notification", "_task_get_exception_ports", "_task_swap_exception_ports", "_task_threads",
             "_thread_get_exception_ports", "_thread_swap_exception_ports", "_thread_get_state", "_thread_info", "_thread_resume", "_thread_suspend",
             "_exception_raise", "_exception_raise_state", "_exception_raise_state_identity"})
        addSyms({{n, A([]() -> int { return 5; })}});
    // the database of a statistics library that never starts
    for (const char* n : {"_sqlite3_bind_double", "_sqlite3_bind_int", "_sqlite3_bind_int64", "_sqlite3_bind_text", "_sqlite3_config", "_sqlite3_exec",
             "_sqlite3_initialize", "_sqlite3_prepare_v2", "_sqlite3_step"})
        addSyms({{n, A([]() -> int { return 1; })}});
    addSyms({{"_sqlite3_open", A([](const char*, void** d) -> int {
                  *d = nullptr;
                  return 14;
              })}});
    for (const char* n : {"_sqlite3_column_double", "_sqlite3_column_int", "_sqlite3_column_text", "_sqlite3_finalize", "_sqlite3_last_insert_rowid",
             "_sqlite3_reset", "_sqlite3_shutdown", "_sqlite3_threadsafe", "_mach_port_deallocate", "__dyld_register_func_for_add_image",
             "__dyld_register_func_for_remove_image", "_CFURLCreateStringByReplacingPercentEscapesUsingEncoding", "_UIImagePNGRepresentation",
             "_CGColorSpaceCreateDeviceRGB", "_CGColorSpaceRelease", "_CGContextAddArcToPoint", "_CGContextAddRect", "_CGContextBeginPath",
             "_CGContextClosePath", "_CGContextFillPath", "_CGContextFillRect", "_CGContextMoveToPoint", "_CGContextRestoreGState", "_CGContextSaveGState",
             "_CGContextScaleCTM", "_CGContextSetFillColor", "_CGContextSetLineWidth", "_CGContextSetStrokeColor", "_CGContextSetStrokeColorSpace",
             "_CGContextStrokeLineSegments", "_CGContextTranslateCTM"})
        addSyms({{n, F(hsa_ret0)}});
    // identifiers: s = the 16 bytes
    static const auto uuid = [](const std::string& s) {
        id o = newObj("__CFUUID");
        st(o)->s = s;
        return o;
    };
    addSyms({{"_CFUUIDCreate", A([](id) -> id {
                  std::string s;
                  FILE* f = fopen("/dev/urandom", "rb");
                  for (int i = 0; i < 16; i++) s += (char)(f ? fgetc(f) : lrand48());
                  if (f) fclose(f);
                  return uuid(s);
              })},
        {"_CFUUIDCreateFromUUIDBytes", A([](id, B16 b) -> id { return uuid(std::string((char*)b.b, 16)); })},
        {"_CFUUIDGetUUIDBytes", A([](id o) -> B16 {
             B16 b = {};
             memcpy(b.b, st(o)->s.data(), st(o)->s.size() < 16 ? st(o)->s.size() : 16);
             return b;
         })},
        {"_CFUUIDCreateString", A([](id, id o) -> id {
             std::string r;
             for (size_t i = 0; i < st(o)->s.size(); i++) {
                 char t[4];
                 snprintf(t, 4, "%02X", (uint8_t)st(o)->s[i]);
                 if (i == 4 || i == 6 || i == 8 || i == 10) r += "-";
                 r += t;
             }
             return str(r);
         })},
        {"_CGAffineTransformRotate", A([](T6 t, CGFloat) -> T6 { return t; })}, {"_CGAffineTransformScale", A([](T6 t, CGFloat x, CGFloat y) -> T6 {
                                                                                   t.v[0] *= x;
                                                                                   t.v[1] *= x;
                                                                                   t.v[2] *= y;
                                                                                   t.v[3] *= y;
                                                                                   return t;
                                                                               })},
        {"_CGAffineTransformTranslate", A([](T6 t, CGFloat x, CGFloat y) -> T6 {
             t.v[4] += t.v[0] * x + t.v[2] * y;
             t.v[5] += t.v[1] * x + t.v[3] * y;
             return t;
         })},
        {"_CGRectContainsPoint", A([](R4 r, CGFloat x, CGFloat y) -> int { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; })},
        {"_CGRectGetMinX", A([](R4 r) -> CGFloat { return r.x; })}, {"_CGRectInset", A([](R4 r, CGFloat x, CGFloat y) -> R4 {
                                                                       return {r.x + x, r.y + y, r.w - 2 * x, r.h - 2 * y};
                                                                   })}});
    srand48(time(nullptr) ^ getpid());
}
