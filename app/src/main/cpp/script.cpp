// Development aid: shows which functions of the game's scripts run. debug.ibl.trace 1 logs every function the first time, the console command #trace
// starts again. Fixed addresses belong to version 1.4.3 (see import.cpp).
#include "hsa.h"
#include <stdio.h>
#include <string.h>
#include <mutex>
#include <set>
// FName::Names: every entry has flags (bit 0 = wide characters) and the text from byte 8 on
std::string scriptName(uint32_t i, uint32_t n) {
    char** t = *(char***)0x9b4a18;
    if (!t || !t[i]) return "?";
    std::string s = *t[i] & 1 ? narrow((const wchar_t*)(t[i] + 8), 200) : std::string(t[i] + 8);
    if (n) s += "_" + std::to_string(n - 1);
    return s;
}
// UObject: +40 outer, +44 name, +52 class
std::string objectName(const uint32_t* o) { return o ? scriptName(o[11], o[12]) : "None"; }
std::string className2(const uint32_t* o) { return o && o[13] ? objectName((uint32_t*)(uptr)o[13]) : "None"; }
static std::mutex tm;
static std::set<std::pair<uint32_t, uint64_t>> seen;
static void execTrace();
void scriptTraceAgain() {
    execTrace();
    std::lock_guard<std::mutex> l(tm);
    seen.clear();
}
static bool fresh(uint32_t c, uint64_t f) {
    std::lock_guard<std::mutex> l(tm);
    return seen.insert({c, f}).second;
}
static uint32_t* (*findWas)(uint32_t*, uint32_t, uint32_t, int);
static void (*finalWas)(uint32_t*, uint32_t*, void*);
static uint32_t* findFunction(uint32_t* o, uint32_t i, uint32_t n, int global) {
    static bool once;
    if (!once) { // the table of the script instructions is there by now
        once = true;
        uptr* t = (uptr*)(0x998048 + 0x1c * 8);
        finalWas = (void (*)(uint32_t*, uint32_t*, void*))t[0];
        t[0] = (uptr)alignThunk(F(+[](uint32_t* o, uint32_t* frame, void* r) {
            uint32_t* f = *(uint32_t**)(uptr)frame[6]; // FFrame: +20 object, +24 code
            if (fresh(o[13], (uint64_t)(uptr)f << 32)) LOG("script %s: %s.%s", objectName(o).c_str(), objectName((uint32_t*)(uptr)f[10]).c_str(), objectName(f).c_str());
            finalWas(o, frame, r);
        }));
    }
    uint32_t* f = findWas(o, i, n, global);
    if (fresh(o[13], (uint64_t)i << 32 | n))
        LOG("script %s: %s%s", objectName(o).c_str(), f ? (objectName((uint32_t*)(uptr)f[10]) + ".").c_str() : "no ", scriptName(i, n).c_str());
    return f;
}
// #trace also shows the console commands that reach the player, with their results
static int (*execWas)(void*, const wchar_t*, void*);
static void execTrace() {
    char* engine = **(char***)0x87c560;
    if (execWas || !engine || *(int*)(engine + 1152) < 1) return;
    uptr* player = **(uptr***)(engine + 1148);
    if (!player) return;
    uptr* vt = (uptr*)player[0];
    execWas = (int (*)(void*, const wchar_t*, void*))vt[75];
    vt[75] = (uptr)alignThunk(F(+[](void* o, const wchar_t* s, void* ar) -> int {
        int r = execWas(o, s, ar);
        LOG("exec '%s' -> %d", narrow(s, 300).c_str(), r);
        return r;
    }));
    LOG("exec of the player is %lx", (unsigned long)(uptr)execWas);
}
void scriptTrace() { findWas = (uint32_t * (*)(uint32_t*, uint32_t, uint32_t, int)) hook(0xbc0e4, {0xb5b0, 0x6944, 0xaf02, 0x2c00}, alignThunk(F(findFunction))); }
