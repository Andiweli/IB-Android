// C++ exceptions of the original code. iOS builds for 32 bit register every function that has something to clean up or to catch in a list
// (setjmp/longjmp style), 64 bit programs have tables that tell where a function keeps the registers of its caller (__unwind_info). What to clean up or
// to catch is in both cases described by the usual language specific data of the Itanium ABI.
#include "hsa.h"
#include <pthread.h>
#include <atomic>
#define A(...) alignThunk(F(+__VA_ARGS__))
struct Fc {
    Fc* prev;
    uint32_t site;
    uptr data[4];
    void* personality;
    const uint8_t* lsda;
    uptr fp, pc, sp;
};
struct Exc {
    std::atomic<int> rc;
    int caught;
    const uptr* type;
    void (*dtor)(void*);
    void* adjusted;
    int selector;
    uint32_t pad[2];
}; // the thrown object follows
struct Tls {
    Fc* top;
    std::vector<Exc*>* caught;
    int uncaught;
};
static pthread_key_t key;
static Tls* tl() {
    Tls* t = (Tls*)pthread_getspecific(key);
    if (!t) {
        t = (Tls*)calloc(1, sizeof(Tls));
        t->caught = new std::vector<Exc*>;
        pthread_setspecific(key, t);
    }
    return t;
}
static void* object(Exc* e) { return e + 1; }
static Exc* header(void* o) { return (Exc*)o - 1; }
// type information: class (name only), single base class, pointer
static uptr vtClass[12], vtSi[12], vtVmi[12], vtPtr[12], vtFund[12];
struct Ti {
    const uptr* vt;
    const char* name;
    const Ti* base;
};
static Ti tiW = {vtPtr + 2, "Pw", nullptr}, tiKW = {vtPtr + 2, "PKw", nullptr};
#ifdef __aarch64__
static const char* nameOf(const Ti* t) { return (const char*)((uptr)t->name & ~(1ull << 63)); } // the highest bit: there may be copies of it
#else
static const char* nameOf(const Ti* t) { return t->name; }
#endif
static bool same(const Ti* a, const Ti* b) { return a == b || !strcmp(nameOf(a), nameOf(b)); }
static bool match(const Ti* want, const Exc* e, void** obj) {
    const Ti* have = (const Ti*)e->type;
    void* o = object((Exc*)e);
    const char* h = nameOf(have);
    if (!want) {
        *obj = h[0] == 'P' ? *(void**)o : o;
        return true;
    } // catch(...)
    const char* w = nameOf(want);
    if (w[0] == 'P') {
        if (h[0] != 'P') return false;
        *obj = *(void**)o;
        return same(want, have) || (w[1] == 'K' && !strcmp(w + 2, h + 1)) || !strcmp(w, "Pv");
    }
    for (const Ti* t = have; t; t = t->vt == vtSi + 2 ? t->base : nullptr)
        if (same(want, t)) {
            *obj = o;
            return true;
        }
    return false;
}
static uptr uleb(const uint8_t*& p) {
    uptr r = 0;
    int s = 0;
    uint8_t b;
    do {
        b = *p++;
        r |= (uptr)(b & 127) << s;
        s += 7;
    } while (b & 128);
    return r;
}
static int sleb(const uint8_t*& p) {
    int r = 0;
    unsigned s = 0;
    uint8_t b;
    do {
        b = *p++;
        r |= (int)(b & 127) << s;
        s += 7;
    } while (b & 128);
    if (s < 32 && (b & 64)) r |= -(1 << s);
    return r;
}
static uptr encoded(const uint8_t*& p, uint8_t enc) {
    const uint8_t* at = p;
    uptr v = 0;
    switch (enc & 15) {
    case 0:
        memcpy(&v, p, sizeof v);
        p += sizeof v;
        break;
    case 3:
    case 11: {
        int32_t x;
        memcpy(&x, p, 4);
        v = enc & 8 ? (uptr)(intptr_t)x : (uint32_t)x;
        p += 4;
        break;
    }
    case 1: v = uleb(p); break;
    case 9: v = sleb(p); break;
    case 2: {
        uint16_t x;
        memcpy(&x, p, 2);
        v = x;
        p += 2;
        break;
    }
    case 10: {
        int16_t x;
        memcpy(&x, p, 2);
        v = x;
        p += 2;
        break;
    }
    default: LOG("unknown pointer encoding %x", enc);
    }
    if (!v) return 0;
    if ((enc & 0x70) == 0x10) v += (uptr)at;
    if (enc & 0x80) v = *(uptr*)v;
    return v;
}
static int encSize(uint8_t e) {
    switch (e & 15) {
    case 0: return sizeof(uptr);
    case 2:
    case 10: return 2;
    default: return 4;
    }
}
enum { NOTHING, CLEANUP, HANDLER, FATAL };
// at: 32 bit: the number of the call in its function, 64 bit: its address, counted from the start of the function
static int scan(const uint8_t* p, uptr at, Exc* e, uptr& pad, int& sel, void*& obj) {
    if (!p) return NOTHING;
#ifndef __aarch64__
    int site = (int)at;
    if (site == -1) return NOTHING;
    if (site == 0) return FATAL;
#endif
    uint8_t enc = *p++;
    if (enc != 0xff) encoded(p, enc);
    uint8_t tenc = *p++;
    const uint8_t* types = nullptr;
    if (tenc != 0xff) {
        uptr o = uleb(p);
        types = p + o;
    }
    uint8_t cenc = *p++;
    uptr len = uleb(p);
    const uint8_t *end = p + len, *actions = end;
    while (p < end) {
#ifdef __aarch64__
        uptr from = encoded(p, cenc & 15), size = encoded(p, cenc & 15), lp = encoded(p, cenc & 15), act = uleb(p);
        if (at < from) return FATAL;
        if (at >= from + size) continue;
        if (!lp) return NOTHING;
#else
        uptr lp = uleb(p), act = uleb(p);
        if (--site) continue;
        (void)cenc;
#endif
        pad = lp;
        if (!act) {
            sel = 0;
            return CLEANUP;
        }
        const uint8_t* a = actions + act - 1;
        bool clean = false;
        for (;;) {
            int filter = sleb(a);
            const uint8_t* n = a;
            int next = sleb(n);
            if (filter > 0) {
                const uint8_t* t = types - filter * encSize(tenc);
                const Ti* w = (const Ti*)encoded(t, tenc);
                if (match(w, e, &obj)) {
                    sel = filter;
                    return HANDLER;
                }
            } else if (filter < 0) {
                const uint8_t* s = types + (-filter - 1);
                bool ok = false;
                while (uptr i = uleb(s)) {
                    const uint8_t* t = types - i * encSize(tenc);
                    const Ti* w = (const Ti*)encoded(t, tenc);
                    if (match(w, e, &obj)) ok = true;
                }
                if (!ok) {
                    sel = filter;
                    return HANDLER;
                }
            } else clean = true;
            if (!next) break;
            a += next;
        }
        if (clean) {
            sel = 0;
            return CLEANUP;
        }
        return NOTHING;
    }
#ifdef __aarch64__
    return FATAL;
#else
    LOG("call site %d not in the table", (int)at);
    return NOTHING;
#endif
}
static std::string what(Exc* e) {
    const Ti* t = (const Ti*)e->type;
    std::string r = nameOf(t);
    if (r == "Pw" || r == "PKw") {
        r += " \"";
        for (const wchar_t* w = *(const wchar_t**)object(e); w && *w && r.size() < 300; w++) r += *w < 127 ? (char)*w : '?';
        r += "\"";
    }
    return r;
}
#ifdef __aarch64__
struct Regs {
    uptr x[10], fp, lr, sp; // x19 to x28
    double d[8];            // d8 to d15
    uptr pad;
}; // arch.S
extern "C" {
void hsa_throw();
void hsa_resume();
void hsa_rethrow();
__attribute__((noreturn)) void hsa_unwind_to(Regs* r, uptr pc, void* object, uptr which);
}
struct Fn {
    uptr start = 0;
    uint32_t enc = 0;
    const uint8_t* lsda = nullptr;
};
// looks up the function around this address in __unwind_info (Apple's compact format, version 1)
static bool unwindInfo(uptr pc, Fn& f) {
    size_t size;
    const uint32_t* h = (const uint32_t*)imageSection("__unwind_info", size);
    if (!h) return false;
    auto at = [&](uint32_t o) { return (const uint32_t*)((const char*)h + o); };
    uint32_t want = pc - g_text0, n = h[6];
    const uint32_t* ix = at(h[5]); // function, second level page, table of the language data
    if (n < 2 || want < ix[0] || want >= ix[(n - 1) * 3]) return false;
    uint32_t a = 0, b = n - 1;
    while (b - a > 1) (ix[(a + b) / 2 * 3] <= want ? a : b) = (a + b) / 2;
    const uint32_t *e = ix + a * 3, *page = at(e[1]);
    uint32_t start = 0, enc = 0;
    const uint16_t* p = (const uint16_t*)(page + 1);
    if (!e[1]) return false;
    if (page[0] == 2) { // regular: function, encoding
        const uint32_t* t = (const uint32_t*)((const char*)page + p[0]);
        uint32_t i = 0, k = p[1];
        while (k - i > 1) (t[(i + k) / 2 * 2] <= want ? i : k) = (i + k) / 2;
        start = t[i * 2], enc = t[i * 2 + 1];
    } else { // compressed: 24 bits function, 8 bits number of the encoding
        const uint32_t* t = (const uint32_t*)((const char*)page + p[0]);
        uint32_t i = 0, k = p[1];
        while (k - i > 1) ((t[(i + k) / 2] & 0xffffff) + e[0] <= want ? i : k) = (i + k) / 2;
        start = (t[i] & 0xffffff) + e[0];
        uint32_t c = t[i] >> 24;
        enc = c < h[2] ? at(h[1])[c] : ((const uint32_t*)((const char*)page + p[2]))[c - h[2]];
    }
    f.start = g_text0 + start;
    f.enc = enc;
    f.lsda = nullptr;
    if (enc & 0x40000000) {
        const uint32_t *l = at(e[2]), *end = at(e[5]); // up to the table of the next page
        for (; l < end; l += 2)
            if (l[0] == start) f.lsda = (const uint8_t*)g_text0 + l[1];
    }
    return true;
}
// one function up: the registers its caller had
static bool stepUp(Regs& r, const Fn& f) {
    uint32_t mode = f.enc >> 24 & 15;
    uptr* at;
    if (mode == 4) at = (uptr*)r.fp - 1;
    else if (mode == 2) at = (uptr*)(r.sp + (f.enc >> 12 & 0xfff) * 16) - 1;
    else return false;
    for (int i = 0; i < 5; i++)
        if (f.enc >> i & 1) r.x[i * 2] = *at--, r.x[i * 2 + 1] = *at--;
    for (int i = 0; i < 4; i++)
        if (f.enc >> (8 + i) & 1) memcpy(r.d + i * 2, at--, 8), memcpy(r.d + i * 2 + 1, at--, 8);
    if (mode == 4) {
        uptr* q = (uptr*)r.fp;
        r.sp = r.fp + 16;
        r.fp = q[0];
        r.lr = q[1];
    } else r.sp += (f.enc >> 12 & 0xfff) * 16; // the way back stayed in its register
    return true;
}
__attribute__((noreturn)) static void unwind(Exc* e, Regs r) {
    uptr pad;
    int sel;
    void* obj;
    for (int depth = 0; depth < 1000; depth++) {
        uptr pc = r.lr;
        Fn f;
        if (!isGuest(pc) || !unwindInfo(pc - 4, f)) {
            // our own code between two parts of the game: it keeps no table, only the chain of the frames is certain
            if (depth && r.fp && !(r.fp & 15) && ((uptr*)r.fp)[0] > r.fp) {
                SAY("exception %s goes through %s", what(e).c_str(), isGuest(pc) ? guestName(pc).c_str() : "code of the system");
                uptr* q = (uptr*)r.fp;
                r.sp = r.fp + 16;
                r.lr = q[1];
                r.fp = q[0];
                continue;
            }
            break;
        }
        int k = scan(f.lsda, pc - 4 - f.start, e, pad, sel, obj);
        if (k == FATAL) {
            SAY("exception %s in a place that must not throw (%s)", what(e).c_str(), guestName(pc).c_str());
            break;
        }
        if (k != NOTHING) {
            if (k == HANDLER) {
                e->adjusted = obj;
                e->selector = sel;
            }
            // the stack of the function itself: the callers above restored it when the functions below them were gone
            hsa_unwind_to(&r, f.start + pad, object(e), sel);
        }
        if (!stepUp(r, f)) {
            SAY("exception %s: no way up from %s (%x)", what(e).c_str(), guestName(pc).c_str(), f.enc);
            break;
        }
    }
    SAY("exception %s: nobody handles it", what(e).c_str());
    abort();
}
#else
extern "C" __attribute__((noreturn)) void hsa_unwind_to(uptr fp, uptr pc, uptr sp);
struct Regs {};
__attribute__((noreturn)) static void unwind(Exc* e, Regs = {}) {
    Tls* t = tl();
    uptr pad;
    int sel;
    void* obj;
    for (Fc* f = t->top; f; f = f->prev) {
        int k = scan(f->lsda, f->site, e, pad, sel, obj);
        if (k == NOTHING) continue;
        if (k == FATAL) {
            SAY("exception %s in a place that must not throw (%s)", what(e).c_str(), guestName(f->pc).c_str());
            break;
        }
        if (k == HANDLER) {
            e->adjusted = obj;
            e->selector = sel;
        }
        t->top = f;
        f->data[0] = (uptr)object(e);
        f->data[1] = sel;
        f->site = pad;
        hsa_unwind_to(f->fp, f->pc, f->sp);
    }
    SAY("exception %s: nobody handles it", what(e).c_str());
    abort();
}
#endif
static void drop(Exc* e) {
    if (--e->rc == 0) {
        if (e->dtor) e->dtor(object(e));
        free(e);
    }
}
__attribute__((noreturn)) static void throwIt(void* o, const uptr* type, void (*dtor)(void*), Regs r, uptr from) {
    Exc* e = header(o);
    e->rc = 1;
    e->type = type;
    e->dtor = dtor;
    static int n;
    if (n++ < 40) LOG("throw %s in %s", what(e).c_str(), guestName(from).c_str());
    tl()->uncaught++;
    unwind(e, r);
}
__attribute__((noreturn)) static void rethrow(Regs r) {
    Tls* t = tl();
    if (t->caught->empty()) {
        LOG("rethrow without exception");
        abort();
    }
    Exc* e = t->caught->back();
    e->rc++;
    e->selector = 0;
    unwind(e, r);
}
#ifdef __aarch64__
extern "C" {
void hsa_throw_c(void* o, const uptr* type, void (*dtor)(void*), Regs* r) { throwIt(o, type, dtor, *r, r->lr); }
void hsa_resume_c(void* o, void*, void*, Regs* r) { unwind(header(o), *r); }
void hsa_rethrow_c(void*, void*, void*, Regs* r) { rethrow(*r); }
}
#endif
void setupExceptions() {
    pthread_key_create(&key, nullptr);
#ifdef __aarch64__
    addSyms({{"___cxa_throw", F(hsa_throw)}, {"__Unwind_Resume", F(hsa_resume)}, {"___cxa_rethrow", F(hsa_rethrow)}, {"___gxx_personality_v0", F(hsa_ret0)}});
#else
    addSyms({{"__Unwind_SjLj_Register", A([](Fc* f) {
                  Tls* t = tl();
                  f->prev = t->top;
                  t->top = f;
              })},
        {"__Unwind_SjLj_Unregister", A([](Fc* f) { tl()->top = f->prev; })}, {"__Unwind_SjLj_Resume", A([](void* o) { unwind(header(o)); })},
        {"___cxa_throw", A([](void* o, const uptr* type, void (*dtor)(void*)) { throwIt(o, type, dtor, {}, (uptr)__builtin_return_address(0)); })},
        {"___cxa_rethrow", A([] { rethrow({}); })}, {"___gxx_personality_sj0", F(hsa_ret0)}});
#endif
    addSyms({{"___cxa_allocate_exception", A([](size_t n) -> void* {
             Exc* e = (Exc*)calloc(1, sizeof(Exc) + n + 16);
             return object(e);
         })},
        {"___cxa_free_exception", A([](void* o) { free(header(o)); })},
        {"___cxa_begin_catch", A([](void* o) -> void* {
             Exc* e = header(o);
             Tls* t = tl();
             if (!e->caught++) t->uncaught--;
             t->caught->push_back(e);
             return e->adjusted;
         })},
        {"___cxa_end_catch", A([] {
             Tls* t = tl();
             if (t->caught->empty()) return;
             Exc* e = t->caught->back();
             t->caught->pop_back();
             if (e->caught > 0 && --e->caught == 0) drop(e);
         })},
        {"___cxa_call_unexpected", A([](void* o) {
             LOG("unexpected exception %s", what(header(o)).c_str());
             abort();
         })},
        {"__ZTVN10__cxxabiv117__class_type_infoE", vtClass},
        {"__ZTVN10__cxxabiv120__si_class_type_infoE", vtSi}, {"__ZTVN10__cxxabiv121__vmi_class_type_infoE", vtVmi},
        {"__ZTVN10__cxxabiv119__pointer_type_infoE", vtPtr}, {"__ZTIPw", &tiW}, {"__ZTIPKw", &tiKW}});
    addSyms({{"_objc_begin_catch", resolveSymbol("___cxa_begin_catch")}, {"_objc_end_catch", resolveSymbol("___cxa_end_catch")}});
}
