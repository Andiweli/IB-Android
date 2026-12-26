// Everything that depends on the code of exactly this version of the game (1.4.3, build 7982.136), and the commands of the test builds.
#include "hsa.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>
extern int g_memMB;
extern int g_gameTid;
void whereIs(int tid);
void scriptTrace(); // script.cpp
void scriptTraceAgain();
void execCommand(const std::string& s);
void padKeys(std::string s);
void padHooks(); // pad.cpp
void askGame(const std::string& s);
void touchEvent(int id, int phase, float x, float y);
void later(double s, std::function<void()> f);
static std::string prop(const char* n) {
    char t[PROP_VALUE_MAX] = "";
    testProp(n, t);
    return t;
}
// The game picks its settings by the device: the iPhone 4 stands for few effects, the iPhone 5 for shadows, light shafts and a better look.
const char* deviceName() {
    static const std::string d = [] {
        std::string p = prop("debug.ibl.device");
        return p.size() ? p : std::string(g_memMB <= 1100 ? "iPhone3,1" : "iPhone5,2");
    }();
    return d.c_str();
}
// the misspelled switch is the one the game knows: its multisampling belongs to Apple's extension
std::string launchOptions() {
    std::string o = " -IPHONEDISBABLEMSAA", p = prop("debug.ibl.options");
    return p.size() ? o + " " + p : o;
}
// The part of the renderer that draws the 3D picture (scene.h). What the game writes on the canvas comes after it and goes straight to the screen.
void scenePass(bool begin); // gl.cpp
static void (*sceneWas)(void*);
void patchCode(char* text, size_t n) {
    padHooks();
    #ifdef __aarch64__
    std::initializer_list<Insn> code = {0x6dbb23e9, 0xa9015ff8, 0xa90257f6, 0xa9034ff4};
#else
    std::initializer_list<Insn> code = {0xb5f0, 0xaf03, 0xe92d, 0x0d00};
#endif
    sceneWas = (void (*)(void*))hook(ADDR(0x5e93f4, 0x100743e48), code, alignThunk(F(+[](void* o) {
        scenePass(true);
        sceneWas(o);
        scenePass(false);
    })));
    if (prop("debug.ibl.trace") == "1") scriptTrace();
    // appOutputDebugString: debug.ibl.log 1 shows the texts of the engine
    if (prop("debug.ibl.log") == "1")
        replaceFn(ADDR(0x74b6ec, 0x1008e2dcc), (Insn)ADDR(0x4601, 0xaa0003e8), alignThunk(F(+[](const uint32_t* s) {
            std::string t = narrow((const wchar_t*)s, 2000);
            while (t.size() && t.back() == '\n') t.pop_back();
            LOG("UE %s", t.c_str());
        })));
}
// a console command of the engine, on the way the game uses for its start button: the game thread takes it over with its next picture
void execCommand(const std::string& s) {
    id t = msg(newObj("IPhoneAsyncTask"), "init");
    msg<void>(t, "setGameThreadCallbackFn:", (void*)image(ADDR(0x75d03d, 0x1008f8374)));
    msg<void>(t, "setUserData:", retain(str(s.c_str())));
    msg<void>(t, "FinishedTask");
}
// The pulsing button of the start screen is a view above the game. True when it was there. On the main thread.
bool startButton() {
    if (!classNamed("StartButtonView")) return false;
    id d = msg(msg((id)classNamed("UIApplication"), "sharedApplication"), "delegate");
    if (!d || !responds(classOf(d), "StartButton") || !msg(d, "StartButton")) return false;
    LOG("start button pressed with the controller");
    msg<void>(d, "OnStartButtonPressed");
    return true;
}
// "#keys …" see main.cpp, "#tap x y" and "#swipe x0 y0 x1 y1 [ms]" in thousandths of the picture
void consoleCommand(const std::string& s) {
    LOG("command %s", s.c_str());
    if (!s.compare(0, 6, "#keys ")) {
        padKeys(s.substr(6));
        return;
    }
    if (s == "#where") {
        for (int i = 0; i < 5; i++) later(i * 0.2, [] { whereIs(g_gameTid); });
        return;
    }
    if (!s.compare(0, 6, "#prop ") || !s.compare(0, 6, "#call ") || !s.compare(0, 6, "#goto ") || !s.compare(0, 8, "#player ") || !s.compare(0, 5, "#set ") || s == "#menu" || s == "#watch" || s == "#auto") {
        askGame(s);
        return;
    }
    if (s == "#trace") {
        scriptTraceAgain();
        return;
    }
    if (s == "#start") {
        id d = msg(msg((id)classNamed("UIApplication"), "sharedApplication"), "delegate");
        LOG("start button: %s", cstr(msg(d, "StartButtonExecCommand")).c_str());
        return;
    }
    if (!s.compare(0, 5, "#mem ")) { // "#mem a010b0 48c 10": the 10 words at *(a010b0) + 48c, more numbers follow more pointers
        std::vector<uptr> v;
        for (const char* p = s.c_str() + 5; *p;) {
            char* e;
            uptr x = strtoul(p, &e, 16);
            if (e == p) break;
            v.push_back(x);
            p = e;
        }
        if (v.size() < 2) return;
        uptr a = (uptr)image(v[0]);
        for (size_t i = 1; i + 1 < v.size() && a > 0x1000; i++) a = *(uptr*)a + v[i];
        std::string o;
        char b[32];
        for (uptr i = 0; i < v.back() && a > 0x1000; i++) {
            uint32_t w = ((uint32_t*)a)[i];
            float x;
            memcpy(&x, &w, 4);
            snprintf(b, 32, fabsf(x) > 1e-4f && fabsf(x) < 1e6f ? " %x(%.4g)" : " %x", w, x);
            o += b;
        }
        LOG("mem %lx:%s", (unsigned long)a, o.c_str());
        return;
    }
    if (!s.compare(0, 6, "#exec ")) {
        execCommand(s.substr(6));
        return;
    }
    float a = 0, b = 0, c = 0, d = 0, ms = 0;
    if (sscanf(s.c_str(), "#tap %f %f", &a, &b) == 2) {
        float x = a * g_w / 1000, y = b * g_h / 1000;
        touchEvent(90, 0, x, y);
        later(0.08, [=] { touchEvent(90, 3, x, y); });
    } else if (int n = sscanf(s.c_str(), "#swipe %f %f %f %f %f", &a, &b, &c, &d, &ms); n >= 4) {
        if (n < 5) ms = 150;
        const int N = 8;
        for (int i = 0; i <= N; i++) {
            float x = (a + (c - a) * i / N) * g_w / 1000, y = (b + (d - b) * i / N) * g_h / 1000;
            later(ms / 1000 * i / N, [=] {
                touchEvent(90, i ? 1 : 0, x, y);
                if (i == N) touchEvent(90, 3, x, y);
            });
        }
    }
}
