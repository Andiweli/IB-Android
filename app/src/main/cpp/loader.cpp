#include "hsa.h"
#include <elf.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <algorithm>
uptr g_base, g_slide, g_end, g_text0, g_text1;
static uint8_t* file;
static struct Seg {
    char n[17];
    uptr vm, vs, fo, fs;
    int prot;
} seg[10];
static int ns;
static uint32_t symoff, nsyms, stroff, dyi[10];
static uptr entry; // main() of the game, in 32 bit a Thumb address
static std::map<std::string, std::pair<uptr, uptr>> sect;
static std::unordered_map<std::string, void*> syms;
static std::unordered_map<std::string, void*> resolved;
static std::unordered_map<std::string, uptr> weakDef;
static std::vector<std::string> unimpl;
static std::vector<int> unimplCount;
static uint32_t* code;
static size_t cpos;
static const size_t CODE = 1 << 20;
static uint32_t* allocCode(int words) {
    if (!code) {
        code = (uint32_t*)mmap(0, CODE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (code == MAP_FAILED) SAY("code mmap failed %s", strerror(errno));
    }
    uint32_t* c = code + cpos;
    cpos += (words + 3) & ~3;
    return c;
}
static void flush(uint32_t* c, int n) { __builtin___clear_cache((char*)c, (char*)(c + n)); }
#ifdef __aarch64__
// jumps to via with val in x16 (x17 for via itself)
static void* jumpThunk(void* via, uptr val, bool) {
    uint32_t* c = allocCode(8);
    uptr v = (uptr)via;
    c[0] = 0x58000090; // ldr x16, c+4
    c[1] = 0x580000b1; // ldr x17, c+6
    c[2] = 0xd61f0220; // br x17
    c[3] = 0xd503201f; // nop
    memcpy(c + 4, &val, 8);
    memcpy(c + 6, &v, 8);
    flush(c, 8);
    return c;
}
void* alignThunk(void* fn) { return fn; } // the stack is always aligned
static uint32_t* jumpTo(uint32_t* c, uptr to) { // 4 words, changes x16
    c[0] = 0x58000050; // ldr x16, c+2
    c[1] = 0xd61f0200; // br x16
    memcpy(c + 2, &to, 8);
    return c + 4;
}
// Redirects a function of the game. was: its first four instructions, none of them may depend on its position except short conditional branches.
// Returns the way to the original.
void* hook(uptr at, std::initializer_list<Insn> was, void* to) {
    uint32_t *p = (uint32_t*)(at + g_slide), k = 0;
    if (was.size() != 4) return nullptr;
    for (uint32_t w : was)
        if (p[k++] != w) {
            SAY("hook: other code at %lx (%08x instead of %08x)", (unsigned long)at, p[k - 1], w);
            return nullptr;
        }
    uint32_t *c = allocCode(28), *o = c;
    for (k = 0; k < 4; k++) {
        uint32_t w = p[k];
        bool cb = (w & 0x7e000000) == 0x34000000, bc = (w & 0xff000010) == 0x54000000; // cbz and cbnz, b.cond
        if (!cb && !bc) {
            *o++ = w;
            continue;
        }
        uptr target = (uptr)(p + k) + (int32_t)(w << 8 >> 13 << 13) / 2048;
        *o++ = ((w & 0xff00001f) | 5 << 5) ^ (cb ? 1u << 24 : 1u); // the opposite condition skips the far jump
        o = jumpTo(o, target);
    }
    o = jumpTo(o, (uptr)(p + 4));
    flush(c, o - c);
    jumpTo(p, (uptr)to);
    flush(p, 4);
    return c;
}
// a function of the game that starts with the instruction was is not run any more, to takes its place
bool replaceFn(uptr at, Insn was, void* to) {
    uint32_t* p = (uint32_t*)(at + g_slide);
    if (*p != was) {
        SAY("replaceFn: other code at %lx (%08x instead of %08x)", (unsigned long)at, *p, was);
        return false;
    }
    jumpTo(p, (uptr)to);
    flush(p, 4);
    return true;
}
#else
static void* jumpThunk(void* via, uptr val, bool cond) {
    uint32_t* c = allocCode(8);
    int k = 0;
    if (cond) {
        c[k++] = 0xe31d0007; /*tst sp,#7*/
        c[k++] = 0x059ff008; /*ldreq pc,[pc,#8] -> c+5*/
        c[k++] = 0xe59fc004; /*ldr r12,[pc,#4] -> c+5*/
        c[k++] = 0xe59ff004; /*ldr pc,[pc,#4] -> c+6*/
        c[k++] = 0;
        c[5] = val;
        c[6] = (uptr)via;
    } else {
        c[0] = 0xe59fc000; /*ldr r12,[pc] -> c+2*/
        c[1] = 0xe59ff000; /*ldr pc,[pc] -> c+3*/
        c[2] = val;
        c[3] = (uptr)via;
    }
    flush(c, 8);
    return c;
}
void* alignThunk(void* fn) { return jumpThunk(F(hsa_align_slow), (uptr)fn, true); }
// Redirects a Thumb function of the game. was: its first instructions, whole ones of together 8 bytes (10 when the function starts at an address that
// is not divisible by 4), none of them may depend on its position. Returns the way to the original.
void* hook(uptr at, std::initializer_list<Insn> was, void* to) {
    uint16_t* p = (uint16_t*)(at & ~(uptr)1);
    size_t n = was.size(), k = 0;
    if (n != ((uptr)p & 2 ? 5u : 4u)) {
        LOG("hook: %d halfwords for %lx", (int)n, (unsigned long)at);
        return nullptr;
    }
    for (uint16_t w : was)
        if (p[k++] != w) {
            SAY("hook: other code at %lx (%04x instead of %04x)", (unsigned long)at, p[k - 1], w);
            return nullptr;
        }
    uint32_t* c = allocCode(6);
    uint16_t* o = (uint16_t*)c;
    k = 0;
    for (uint16_t w : was) o[k++] = w;
    if (k & 1) o[k++] = 0xbf00;
    o[k++] = 0xf8df; // ldr.w pc, [pc]
    o[k++] = 0xf000;
    *(uint32_t*)(o + k) = (uint32_t)((uptr)p + n * 2) | 1;
    flush(c, 6);
    k = 0;
    if ((uptr)p & 2) p[k++] = 0xbf00;
    p[k++] = 0xf8df;
    p[k++] = 0xf000;
    *(uint32_t*)(p + k) = (uint32_t)(uptr)to;
    __builtin___clear_cache((char*)p, (char*)(p + n));
    return (void*)((uptr)c | 1);
}
// a function of the game that starts with the instruction was is not run any more, to takes its place
bool replaceFn(uptr at, Insn was, void* to) {
    uint16_t* p = (uint16_t*)(at & ~(uptr)1);
    if (*p != was) {
        SAY("replaceFn: other code at %lx (%04x instead of %04x)", (unsigned long)at, *p, was);
        return false;
    }
    uint16_t* o = p;
    if ((uptr)p & 2) *o++ = 0xbf00;
    *o++ = 0xf8df; // ldr.w pc, [pc]
    *o++ = 0xf000;
    *(uint32_t*)o = (uint32_t)(uptr)to;
    __builtin___clear_cache((char*)p, (char*)(p + 6));
    return true;
}
#endif
void* variadic(void* h) { return jumpThunk(F(hsa_va_tramp), (uptr)h, false); }
static void* unimplThunk(const std::string& n) {
    unimpl.push_back(n);
    unimplCount.push_back(0);
    uptr i = unimpl.size() - 1;
    return jumpThunk(F(hsa_unimpl), i, false); // index in r12 or x16
}
extern "C" void hsa_unimpl_log(int i) {
    if (unimplCount[i]++ < 2) { LOG("UNIMPLEMENTED %s", unimpl[i].c_str()); }
}
void addSyms(const std::initializer_list<std::pair<const char*, void*>>& l) {
    for (auto& p : l) syms[p.first] = p.second;
}
void* resolveSymbol(const char* n) {
    auto it = resolved.find(n);
    if (it != resolved.end()) return it->second;
    void* r = nullptr;
    auto s = syms.find(n);
    if (s != syms.end()) r = s->second;
    else if (!strncmp(n, "_OBJC_CLASS_$_", 14)) r = hostClass(n + 14);
    else if (!strncmp(n, "_OBJC_METACLASS_$_", 18)) r = (void*)hostClass(n + 18)->isa;
    else if (strstr(n, "Notification") || strstr(n, "_AVAudioSessionCategory") || strstr(n, "_kCF") || strstr(n, "_kSec") || strstr(n, "_kEAGL") || strstr(n, "_kCV") || strstr(n, "_NS") ||
               strstr(n, "_AVMediaType") || strstr(n, "_SKStore") || strstr(n, "_kCM")) {
        void** v = (void**)calloc(1, 64);
        v[0] = str(n + 1);
        r = v;
    } // string constants
    if (!r) r = unimplThunk(n);
    resolved[n] = r;
    return r;
}
static std::pair<uptr, uptr> secp(const char* n) {
    auto i = sect.find(n);
    if (i == sect.end()) i = sect.find(std::string(n) + "/D");
    if (i == sect.end()) return {0, 0};
    return {i->second.first + g_slide, i->second.second / sizeof(uptr)};
}
const void* imageSection(const char* n, size_t& bytes) {
    auto s = secp(n);
    bytes = s.second * sizeof(uptr);
    return (const void*)s.first;
}
static uint64_t uleb(const uint8_t*& p) {
    uint64_t r = 0;
    int s = 0;
    uint8_t b;
    do {
        b = *p++;
        r |= (uint64_t)(b & 127) << s;
        s += 7;
    } while (b & 128);
    return r;
}
static int64_t sleb(const uint8_t*& p) {
    int64_t r = 0;
    int s = 0;
    uint8_t b;
    do {
        b = *p++;
        r |= (int64_t)(b & 127) << s;
        s += 7;
    } while (b & 128);
    if (s < 64 && (b & 64)) r |= -((int64_t)1 << s);
    return r;
}
#ifdef __aarch64__
// the image does not stand where it was linked to: every pointer inside it is moved
static void rebase(uint32_t off, uint32_t sz) {
    const uint8_t *p = file + off, *e = p + sz;
    int s = 0;
    uptr o = 0;
    auto one = [&](uint64_t n, uptr skip) {
        while (n--) {
            *(uptr*)(seg[s].vm + g_slide + o) += g_slide;
            o += 8 + skip;
        }
    };
    while (p < e) {
        uint8_t b = *p++;
        int im = b & 15;
        uint64_t n;
        switch (b & 0xf0) {
        case 0x00: return;
        case 0x20:
            s = im;
            o = uleb(p);
            break;
        case 0x30: o += uleb(p); break;
        case 0x40: o += im * 8; break;
        case 0x50: one(im, 0); break;
        case 0x60: one(uleb(p), 0); break;
        case 0x70: one(1, uleb(p)); break;
        case 0x80:
            n = uleb(p);
            one(n, uleb(p));
            break;
        }
    }
}
#endif
static void bindAll(uint32_t off, uint32_t sz, int kind) {
    const uint8_t *p = file + off, *e = p + sz;
    int s = 0;
    uptr o = 0;
    const char* nm = "";
    int64_t add = 0;
    const uptr W = sizeof(uptr);
    auto one = [&] {
        uptr* d = (uptr*)(seg[s].vm + g_slide + o);
        if (kind == 2) {
            auto g = weakDef.find(nm);
            if (g != weakDef.end() && g->second) {
                *d = g->second + add;
                o += W;
                return;
            }
        } else if (kind == 3) {
            weakDef[nm] = 0;
            o += W;
            return;
        }
        *d = (uptr)resolveSymbol(nm) + add;
        o += W;
    };
    while (p < e) {
        uint8_t b = *p++;
        int im = b & 15;
        uint64_t n, k;
        switch (b & 0xf0) {
        case 0:
            if (kind != 1) return;
            break;
        case 0x20: uleb(p); break;
        case 0x40:
            nm = (const char*)p;
            p += strlen(nm) + 1;
            break;
        case 0x60: add = sleb(p); break;
        case 0x70:
            s = im;
            o = uleb(p);
            break;
        case 0x80: o += uleb(p); break;
        case 0x90: one(); break;
        case 0xa0:
            one();
            o += uleb(p);
            break;
        case 0xb0:
            one();
            o += im * W;
            break;
        case 0xc0:
            n = uleb(p);
            k = uleb(p);
            while (n--) {
                one();
                o += k;
            }
            break;
        default: break;
        }
    }
}
bool isGuest(uptr a) { return a >= g_text0 && a < g_text1; }
// symbol table of the image: read from the mapped file when needed, it is far too long to keep in memory
struct Nl {
    uint32_t str;
    uint8_t type, sect;
    uint16_t desc;
    uptr val;
};
static bool defined(const Nl& n) { return (n.type & 0x0e) == 0x0e && !(n.type & 0xe0); }
template <class T> static void eachSymbol(T f) {
    const Nl* n = (const Nl*)(file + symoff);
    for (uint32_t i = 0; i < nsyms; i++)
#ifdef __aarch64__
        if (defined(n[i])) f((const char*)file + stroff + n[i].str, n[i].val + g_slide);
#else
        if (defined(n[i])) f((const char*)file + stroff + n[i].str, (uptr)(n[i].val | (n[i].desc & 8 ? 1 : 0)));
#endif
}
void* guestSymbol(const char* w) {
    uptr r = 0;
    eachSymbol([&](const char* n, uptr v) {
        if (!r && !strcmp(n, w)) r = v;
    });
    if (!r) LOG("no symbol %s in the game", w);
    return (void*)r;
}
static std::string nearest(uptr a) {
    uptr best = 0;
    const char* bn = "?";
    if (file)
        eachSymbol([&](const char* n, uptr v) {
            v &= ~(uptr)1;
            if (v <= a && v > best) {
                best = v;
                bn = n;
            }
        });
    char b[200];
    snprintf(b, 200, "%.150s+%lx", bn, (unsigned long)(a - best));
    return b;
}
std::string guestName(uptr a) { return isGuest(a) ? nearest(a & ~(uptr)1) : "?"; }
#ifdef __aarch64__
bool reserveImage() { return true; } // it can stand anywhere
static const uint32_t MAGIC = 0xfeedfacf, CPU = 0x0100000c, SEGMENT = 0x19, HEADER = 32, SECTION = 80;
#else
static const uint32_t MAGIC = 0xfeedface, CPU = 12, SEGMENT = 1, HEADER = 28, SECTION = 68;
// The game was built for fixed addresses (no relocation table), so it has to stand exactly where it stood on iOS. Android keeps the first 32 KB of
// memory locked, but the game has nothing except the file header there.
static const uptr FIRST = 0x8000, LAST = 0xa10000;
static bool reserved;
bool reserveImage() {
    if (reserved) return true;
    FILE* f = fopen("/proc/self/maps", "r");
    bool free = true;
    if (f) {
        char l[400];
        while (fgets(l, sizeof l, f)) {
            unsigned long a = 0, b = 0;
            sscanf(l, "%lx-%lx", &a, &b);
            if (a < LAST && b > FIRST) {
                free = false;
                SAY("address range in use: %s", l);
            }
        }
        fclose(f);
    }
    if (!free) return false;
    void* p = mmap((void*)FIRST, LAST - FIRST, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    if (p != (void*)FIRST) {
        SAY("cannot reserve the address range: %s", strerror(errno));
        return false;
    }
    return reserved = true;
}
#endif
bool loadImage(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        SAY("cannot open %s: %s", path, strerror(errno));
        return false;
    }
    struct stat sb;
    fstat(fd, &sb);
    uint8_t* m = (uint8_t*)mmap(0, sb.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (m == MAP_FAILED) {
        close(fd);
        return false;
    }
    file = m;
    uint32_t* h = (uint32_t*)file;
    if (h[0] != MAGIC || h[1] != CPU) {
        SAY("not a %d bit ARM program: %x", (int)sizeof(uptr) * 8, h[0]);
        close(fd);
        return false;
    }
    uint8_t* p = file + HEADER;
    for (uint32_t i = 0; i < h[4]; i++) {
        uint32_t* q = (uint32_t*)p;
        if (q[0] == 0x2c || q[0] == 0x21) {
            if (q[4]) {
                SAY("file is encrypted");
                close(fd);
                return false;
            }
        }
        if (q[0] == SEGMENT) {
            Seg& s = seg[ns++];
            memcpy(s.n, p + 8, 16);
            uptr* v = (uptr*)(p + 24);
            s.vm = v[0];
            s.vs = v[1];
            s.fo = v[2];
            s.fs = v[3];
            uint32_t* r = (uint32_t*)(v + 4);
            s.prot = r[1];
            uint8_t* z = (uint8_t*)(r + 4);
            for (uint32_t j = 0; j < r[2]; j++, z += SECTION)
                sect[std::string((char*)z, strnlen((char*)z, 16)) + (memcmp(z + 16, "__DATA", 6) ? "" : "/D")] = {
                    ((uptr*)(z + 32))[0], ((uptr*)(z + 32))[1]};
        } else if (q[0] == 0x80000022 || q[0] == 0x22) memcpy(dyi, q + 2, 40);
        else if (q[0] == 0x80000028) entry = q[2]; // LC_MAIN: offset in the file, made an address below
        else if (q[0] == 2) {
            symoff = q[2];
            nsyms = q[3];
            stroff = q[4];
        }
        p += q[1];
    }
    if (!reserveImage()) {
        close(fd);
        return false;
    }
#ifdef __aarch64__
    uptr lo = ~(uptr)0, hi = 0;
    for (int i = 0; i < ns; i++)
        if (!strcmp(seg[i].n, "__TEXT") || !strcmp(seg[i].n, "__DATA")) lo = std::min(lo, seg[i].vm), hi = std::max(hi, seg[i].vm + seg[i].vs);
    char* a = (char*)mmap(nullptr, hi - lo + 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (a == MAP_FAILED) {
        SAY("no memory for the image: %s", strerror(errno));
        close(fd);
        return false;
    }
    g_base = ((uptr)a + 0x3fff) & ~(uptr)0x3fff; // its pages have 16 KB
    g_slide = g_base - lo;
    const uptr FIRST = lo, LAST = hi;
#else
    g_slide = 0;
    g_base = FIRST;
#endif
    for (int i = 0; i < ns; i++) {
        Seg& s = seg[i];
        bool text = !strcmp(s.n, "__TEXT");
        if (!text && strcmp(s.n, "__DATA")) continue;
        if (s.vm + s.vs > LAST) {
            SAY("segment %s does not fit", s.n);
            close(fd);
            return false;
        }
        uptr from = s.vm < FIRST ? FIRST : s.vm, skip = from - s.vm;
        memcpy((void*)(from + g_slide), file + s.fo + skip, s.fs - skip);
        if (text) {
            if (entry) entry += s.vm + g_slide;
            g_text0 = from + g_slide;
            g_text1 = s.vm + s.vs + g_slide;
        } else g_end = s.vm + s.vs + g_slide;
    }
    close(fd);
#ifdef __aarch64__
    rebase(dyi[0], dyi[1]);
#endif
    bindAll(dyi[2], dyi[3], 0);
    bindAll(dyi[6], dyi[7], 1);
    bindAll(dyi[4], dyi[5], 3);
    eachSymbol([&](const char* n, uptr v) {
        auto i = weakDef.find(n);
        if (i != weakDef.end()) i->second = v;
    });
    bindAll(dyi[4], dyi[5], 2);
    weakDef.clear();
    LOG("image at %p-%p, %d functions without replacement", (void*)g_base, (void*)g_end, (int)unimpl.size());
    std::string l;
    for (auto& u : unimpl) {
        l += u + " ";
        if (l.size() > 800) {
            LOG("missing: %s", l.c_str());
            l.clear();
        }
    }
    if (l.size()) LOG("missing: %s", l.c_str());
    patchCode((char*)g_text0, g_text1 - g_text0);
    if (mprotect((void*)g_text0, g_text1 - g_text0, PROT_READ | PROT_EXEC)) {
        SAY("mprotect: %s", strerror(errno));
        return false;
    }
    __builtin___clear_cache((char*)g_text0, (char*)g_text1);
    auto c = secp("__objc_classlist");
    registerGuestClasses(c.first, c.second);
    auto cat = secp("__objc_catlist");
    registerCategories(cat.first, cat.second);
    return true;
}
void runInitialisers() {
    auto l = secp("__objc_nlclslist");
    callLoads(l.first, l.second);
    auto m = secp("__mod_init_func");
    static const char* av[] = {"SwordGame", nullptr};
    for (uptr i = 0; i < m.second; i++) ((void (*)(int, const char**, const char**, const char**))((uptr*)m.first)[i])(1, av, av + 1, av + 1);
    LOG("%d initialisers done", (int)m.second);
}
uptr guestEntry() { return entry; }
void backtraceLog(uptr pc, uptr lr, uptr sp) {
    auto w = [&](uptr a) {
        char b[260];
        if (isGuest(a)) snprintf(b, 260, "%lx %s", (unsigned long)(a - g_slide), nearest(a & ~(uptr)1).c_str());
        else {
            Dl_info i;
            if (dladdr((void*)a, &i) && i.dli_fname)
                snprintf(b, 260, "%s+%lx %s", strrchr(i.dli_fname, '/') ? strrchr(i.dli_fname, '/') + 1 : i.dli_fname,
                    (unsigned long)(a - (uptr)i.dli_fbase), i.dli_sname ? i.dli_sname : "");
            else snprintf(b, 260, "%lx", (unsigned long)a);
        }
        return std::string(b);
    };
    SAY("CRASH pc %s | lr %s", w(pc).c_str(), w(lr).c_str());
    int n = 0;
    uptr last = 0;
    for (uptr* s = (uptr*)(sp & ~(uptr)(sizeof(uptr) - 1)); n < 30 && s < (uptr*)sp + 3000; s++) {
        uptr a = *s;
        bool hit = false;
        if (a > g_text0 + 0x4000 && a < g_text1 - 0x40000) {
#ifdef __aarch64__
            if (!(a & 3)) {
                uint32_t i = ((uint32_t*)a)[-1];
                hit = i >> 26 == 0x25 || (i & 0xfffffc1f) == 0xd63f0000; // bl, blr
            }
#else
            if (a & 1) {
                uint16_t* t = (uint16_t*)(a - 1);
                hit = ((t[-2] & 0xf800) == 0xf000 && (t[-1] & 0xc000) == 0xc000) || (t[-1] & 0xff87) == 0x4780;
            } else if (!(a & 3)) {
                uint32_t i = ((uint32_t*)a)[-1];
                hit = ((i & 0x0f000000) == 0x0b000000 && (i >> 28) != 15) || (i >> 25) == 0x7d || (i & 0x0ffffff0) == 0x012fff30;
            }
#endif
        }
        if (hit && a != last) {
            last = a;
            SAY("  %s", w(a).c_str());
            n++;
        }
    }
}
