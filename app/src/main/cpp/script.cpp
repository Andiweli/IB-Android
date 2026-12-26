// Development aid: shows which functions of the game's scripts run. debug.ibl.trace 1 logs every function the first time, the console command #trace
// starts again. Fixed addresses belong to version 1.4.3 (see import.cpp).
#include "reflect.h"
#include <stdio.h>
#include <string.h>
#include <mutex>
#include <set>
// FName::Names: every entry has flags (bit 0 = wide characters) and the text from byte 8 on, in 64 bit from byte 16
std::string scriptName(uint32_t i, uint32_t n) {
    char** t = *(char***)image(ADDR(0x9b4a18, 0x100c32520));
    if (!t || !t[i]) return "?";
    const char* w = t[i] + 2 * sizeof(void*);
    std::string s = *t[i] & 1 ? narrow((const wchar_t*)w, 200) : std::string(w);
    if (n) s += "_" + std::to_string(n - 1);
    return s;
}
std::string objectName(const uint32_t* o) { return o ? scriptName(nameOf(o), numberOf(o)) : "None"; }
std::string className2(const uint32_t* o) { return o && typeOf(o) ? objectName(typeOf(o)) : "None"; }
static std::mutex tm;
static std::set<std::pair<Obj, uint64_t>> seen;
static void execTrace();
void scriptTraceAgain() {
    execTrace();
    std::lock_guard<std::mutex> l(tm);
    seen.clear();
}
static bool fresh(Obj c, uint64_t f) {
    std::lock_guard<std::mutex> l(tm);
    return seen.insert({c, f}).second;
}
#ifdef __aarch64__ // the name comes in one register
#define NAME uint64_t name
#define NAMED name
#else
#define NAME uint32_t i, uint32_t n
#define NAMED i, n
#endif
static uint32_t* (*findWas)(uint32_t*, NAME, int);
static void (*finalWas)(uint32_t*, uint32_t*, void*);
static uint32_t* findFunction(uint32_t* o, NAME, int global) {
#ifdef __aarch64__
    uint32_t i = (uint32_t)name, n = (uint32_t)(name >> 32);
#endif
    static bool once;
    if (!once) { // the table of the script instructions is there by now
        once = true;
        uptr* t = (uptr*)image(ADDR(0x998048, 0x100c092c8)) + 0x1c * 2;
        finalWas = (void (*)(uint32_t*, uint32_t*, void*))t[0];
        t[0] = (uptr)alignThunk(F(+[](uint32_t* o, uint32_t* frame, void* r) {
            Obj f; // FFrame: +20 object, +24 code, in 64 bit +32 and +40
            memcpy(&f, part<char*>(frame, sizeof(void*) == 8 ? 40 : 24), sizeof f);
            if (fresh(typeOf(o), (uint64_t)(uptr)f << 32)) LOG("script %s: %s.%s", objectName(o).c_str(), objectName(outerOf(f)).c_str(), objectName(f).c_str());
            finalWas(o, frame, r);
        }));
    }
    uint32_t* f = findWas(o, NAMED, global);
    if (fresh(typeOf(o), (uint64_t)i << 32 | n))
        LOG("script %s: %s%s", objectName(o).c_str(), f ? (objectName(outerOf(f)) + ".").c_str() : "no ", scriptName(i, n).c_str());
    return f;
}
// #trace also shows the console commands that reach the player, with their results
static int (*execWas)(void*, const wchar_t*, void*);
static void execTrace() {
    Obj player = execWas ? nullptr : firstPlayer();
    if (!player) return;
    uptr* vt = methodsOf(player);
    execWas = (int (*)(void*, const wchar_t*, void*))vt[75];
    vt[75] = (uptr)alignThunk(F(+[](void* o, const wchar_t* s, void* ar) -> int {
        int r = execWas(o, s, ar);
        LOG("exec '%s' -> %d", narrow(s, 300).c_str(), r);
        return r;
    }));
    LOG("exec of the player is %lx", (unsigned long)(uptr)execWas);
}
void scriptTrace() {
#ifdef __aarch64__
    std::initializer_list<Insn> code = {0xf9401008, 0xb40005c8, 0xf9402509, 0xf100013f};
#else
    std::initializer_list<Insn> code = {0xb5b0, 0x6944, 0xaf02, 0x2c00};
#endif
    findWas = (uint32_t * (*)(uint32_t*, NAME, int)) hook(ADDR(0xbc0e4, 0x1000eaf88), code, alignThunk(F(findFunction)));
}
