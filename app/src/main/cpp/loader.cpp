#include "hsa.h"
#include <elf.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
uptr g_base, g_slide, g_end, g_text0, g_text1;
static uint8_t* file;
static struct Seg {
    char n[17];
    uptr vm, vs, fo, fs;
    int prot;
} seg[10];
static int ns;
static uint32_t symoff, nsyms, stroff, dyi[10];
static uptr entry; // main() of the game, a Thumb address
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
void* hook(uptr at, std::initializer_list<uint16_t> was, void* to) {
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
bool replaceFn(uptr at, uint16_t was, void* to) {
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
void* variadic(void* h) { return jumpThunk(F(hsa_va_tramp), (uptr)h, false); }
static void* unimplThunk(const std::string& n) {
    unimpl.push_back(n);
    unimplCount.push_back(0);
    uptr i = unimpl.size() - 1;
    return jumpThunk(F(hsa_unimpl), i, false);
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
    return {i->second.first, i->second.second / sizeof(uptr)};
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
    uint32_t val;
};
static bool defined(const Nl& n) { return (n.type & 0x0e) == 0x0e && !(n.type & 0xe0); }
template <class T> static void eachSymbol(T f) {
    const Nl* n = (const Nl*)(file + symoff);
    for (uint32_t i = 0; i < nsyms; i++)
        if (defined(n[i])) f((const char*)file + stroff + n[i].str, (uptr)(n[i].val | (n[i].desc & 8 ? 1 : 0)));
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
    if (h[0] != 0xfeedface || h[1] != 12) {
        SAY("not a 32 bit ARM program: %x", h[0]);
        close(fd);
        return false;
    }
    uint8_t* p = file + 28;
    for (uint32_t i = 0; i < h[4]; i++) {
        uint32_t* q = (uint32_t*)p;
        if (q[0] == 0x2c || q[0] == 0x21) {
            if (q[4]) {
                SAY("file is encrypted");
                close(fd);
                return false;
            }
        }
        if (q[0] == 1) {
            Seg& s = seg[ns++];
            memcpy(s.n, p + 8, 16);
            s.vm = q[6];
            s.vs = q[7];
            s.fo = q[8];
            s.fs = q[9];
            s.prot = q[11];
            uint32_t k = q[12];
            uint8_t* z = p + 56;
            for (uint32_t j = 0; j < k; j++, z += 68)
                sect[std::string((char*)z, strnlen((char*)z, 16)) + (memcmp(z + 16, "__DATA", 6) ? "" : "/D")] = {
                    *(uint32_t*)(z + 32), *(uint32_t*)(z + 36)};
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
    g_slide = 0;
    g_base = FIRST;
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
        memcpy((void*)from, file + s.fo + skip, s.fs - skip);
        if (text) {
            if (entry) entry += s.vm;
            g_text0 = from;
            g_text1 = s.vm + s.vs;
        } else g_end = s.vm + s.vs;
    }
    close(fd);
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
        if (isGuest(a)) snprintf(b, 260, "%lx %s", (unsigned long)a, nearest(a & ~(uptr)1).c_str());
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
    for (uptr* s = (uptr*)(sp & ~(uptr)3); n < 30 && s < (uptr*)sp + 3000; s++) {
        uptr a = *s;
        bool hit = false;
        if (a > g_text0 + 0x4000 && a < g_text1 - 0x40000) {
            if (a & 1) {
                uint16_t* t = (uint16_t*)(a - 1);
                hit = ((t[-2] & 0xf800) == 0xf000 && (t[-1] & 0xc000) == 0xc000) || (t[-1] & 0xff87) == 0x4780;
            } else if (!(a & 3)) {
                uint32_t i = ((uint32_t*)a)[-1];
                hit = ((i & 0x0f000000) == 0x0b000000 && (i >> 28) != 15) || (i >> 25) == 0x7d || (i & 0x0ffffff0) == 0x012fff30;
            }
        }
        if (hit && a != last) {
            last = a;
            SAY("  %s", w(a).c_str());
            n++;
        }
    }
}
