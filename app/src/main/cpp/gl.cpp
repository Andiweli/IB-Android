// EAGL on EGL, and the OpenGL ES calls that differ between iOS and Android.
#include "tex.h"
extern int g_audioPeak;
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <mutex>
#include <pthread.h>
#include <time.h>
#include <atomic>
#include <math.h>
#include <malloc.h>
#define D(c, s, ...) def(c, s, F(+__VA_ARGS__))
#define A(...) alignThunk(F(+__VA_ARGS__))
static EGLDisplay dpy;
static EGLConfig cfg;
static EGLContext first = EGL_NO_CONTEXT;
static EGLSurface winSurf = EGL_NO_SURFACE;
static int fmt;
struct St;
struct Ctx {
    EGLContext c;
    EGLSurface s;
    St* st;
    pthread_t by; // the thread that has it, 0 = none
};
static pthread_key_t tk;
static GLuint screenRB;
// The game makes several framebuffers with the renderbuffer of the screen in them. All of them are the window here.
static std::vector<GLuint> screenFBs;
static bool isScreen(GLuint f) {
    for (GLuint x : screenFBs)
        if (x == f) return true;
    return false;
}
struct TLS {
    id cur;
    bool screen, q, play;
    GLuint buf[2], fb;
    St* st;
};
static TLS* tl() {
    TLS* t = (TLS*)pthread_getspecific(tk);
    if (!t) {
        t = (TLS*)calloc(1, sizeof(TLS));
        pthread_setspecific(tk, t);
    }
    return t;
}
static PFNEGLCREATESYNCKHRPROC cSync;
static PFNEGLDESTROYSYNCKHRPROC dSync;
static PFNEGLCLIENTWAITSYNCKHRPROC wSync;
static std::string glext;
static bool hasMaxLevel, hasPvr;
std::atomic<int> g_draws, g_frames;
int g_test;
static bool g_tegra;
static int depthBits = 24;
// Tegra 3: eglCreateSyncKHR waits until the graphics chip has finished everything (35 times and 41 ms per frame in a mission), and the driver has no
// GL_NV_fence. So a fence is the number of the picture it was made in: three pictures later the chip is done with it, because the screen has at most
// three buffers.
extern std::atomic<int> g_rec;
static std::atomic<int> g_shown;
static int fenceDone;
static bool fenceOld(void* s) {
    int n = (int)(uptr)s - 1;
    return g_shown >= n + 3 || n < fenceDone;
} /* g_shown: the picture of g_rec that was handed to the screen last */
#include "packs.h"
#include "prof.h"
#include "dump.h"
#include "state.h"
#include "queue.h"
#include "buffers.h"
#include "bench.h"
#include "shader.h"
static double upMs;
static int upN;
std::string loadTimes();
static void initEgl() {
    if (first != EGL_NO_CONTEXT) return;
    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(dpy, nullptr, nullptr);
    const char* ee = eglQueryString(dpy, EGL_EXTENSIONS);
    bool nl = ee && strstr(ee, "EGL_NV_depth_nonlinear");
    const int tries[][3] = {{8, 24, 8}, {8, 16, 8}, {8, 24, 0}, {8, 16, 0}, {5, 16, 8}, {5, 16, 0}};
    for (auto& t : tries) {
        EGLint a[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, t[0], EGL_GREEN_SIZE,
            t[0], EGL_BLUE_SIZE, t[0], EGL_DEPTH_SIZE, t[1], EGL_STENCIL_SIZE, t[2], EGL_NONE};
        EGLConfig cs[64];
        EGLint n = 0;
        if (eglChooseConfig(dpy, a, cs, 64, &n) && n) {
            cfg = cs[0];
            int best = -1;
            for (int i = 0; i < n; i++) {
                EGLint al = 1, rd = 0, en = 0;
                eglGetConfigAttrib(dpy, cs[i], EGL_ALPHA_SIZE, &al);
                eglGetConfigAttrib(dpy, cs[i], EGL_RED_SIZE, &rd);
                if (nl) eglGetConfigAttrib(dpy, cs[i], 0x30E2, &en);
                // no alpha: Android 4.1 would blend the finished picture once more; Tegra has 16 bits of depth only, its "nonlinear" kind is much
                // finer in the distance (no stripes on the ground)
                int sc = (!al && rd == t[0] ? 2 : 0) + (en == 0x30E3);
                if (sc > best) {
                    best = sc;
                    cfg = cs[i];
                }
            }
            eglGetConfigAttrib(dpy, cfg, EGL_DEPTH_SIZE, &depthBits);
            LOG("EGL config rgb%d depth %d%s stencil %d", t[0], depthBits, best & 1 ? " nonlinear" : "", t[2]);
            break;
        }
    }
    eglGetConfigAttrib(dpy, cfg, EGL_NATIVE_VISUAL_ID, &fmt);
    cSync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
    dSync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
    wSync = (PFNEGLCLIENTWAITSYNCKHRPROC)eglGetProcAddress("eglClientWaitSyncKHR");
    const char* e = eglQueryString(dpy, EGL_EXTENSIONS);
    if (!e || !strstr(e, "EGL_KHR_fence_sync")) cSync = nullptr;
}
static void makeWin() {
    ANativeWindow_setBuffersGeometry(g_win, g_w, g_h, fmt);
    winSurf = eglCreateWindowSurface(dpy, cfg, g_win, nullptr);
    if (winSurf == EGL_NO_SURFACE) SAY("window surface failed %x", eglGetError());
}
static std::mutex wm;
static bool winChanged;
void glWindowChanged(ANativeWindow* w) {
    std::lock_guard<std::mutex> l(wm);
    g_win = w;
    winChanged = true;
}
// On iOS a context can be current in two threads at once: the main thread makes it and the game thread draws with it. Here the main thread has to let
// go of it first, see glMainThread.
static bool cur(id c, bool wait = true) {
    TLS* t = tl();
    t->cur = c;
    t->screen = false;
    t->st = c ? ((Ctx*)st(c)->p)->st : nullptr;
    if (!c) return eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    Ctx* x = (Ctx*)st(c)->p;
    bool ok = eglGetCurrentContext() == x->c || eglMakeCurrent(dpy, x->s, x->s, x->c);
    for (int i = 0; !ok && wait && i < 2000 && eglGetError() == EGL_BAD_ACCESS; i++) { // the other thread is about to let go of it
        usleep(1000);
        ok = eglMakeCurrent(dpy, x->s, x->s, x->c);
        if (ok) LOG("drawing context free after %d ms", i + 1);
    }
    if (!ok) {
        if (wait) SAY("eglMakeCurrent failed %x (thread %ld)", eglGetError(), (long)pthread_self());
        return false;
    }
    x->by = pthread_self();
    GLint fb = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    t->screen = fb == 0;
    t->fb = fb ? fb : screenFBs.empty() ? 0 : screenFBs[0];
    return true;
}
// Around everything that the main thread runs for the game.
void glMainThread(bool begin) {
    TLS* t = tl();
    if (!t->cur) return;
    Ctx* x = (Ctx*)st(t->cur)->p;
    if (begin) {
        if (!x->by) cur(t->cur, false);
    } else if (x->by && pthread_equal(x->by, pthread_self())) {
        glFlush();
        x->by = 0; // before it is free: the other thread writes itself in as soon as it has it
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
}
static id mkCtx(id o) {
    qStop();
    initEgl();
    EGLint a[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    auto* x = new Ctx();
    x->st = new St;
    x->c = eglCreateContext(dpy, cfg, first, a);
    if (x->c == EGL_NO_CONTEXT) SAY("context failed %x", eglGetError());
    if (first == EGL_NO_CONTEXT) {
        first = x->c;
        makeWin();
    }
    { /* the window goes to the context that presents, see takeWindow */
        EGLint p[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        x->s = eglCreatePbufferSurface(dpy, cfg, p);
    }
    st(o)->p = x;
    LOG("EAGLContext %p surface %p", x->c, x->s);
    return o;
}
static void initExt() {
    if (!glext.empty()) return;
    const char* e = (const char*)glGetString(GL_EXTENSIONS);
    std::string s = e ? e : "";
    hasPvr = s.find("GL_IMG_texture_compression_pvrtc") != s.npos;
    const char* v = (const char*)glGetString(GL_VERSION);
    hasMaxLevel = v && strstr(v, "ES 3");
    g_tex = texKind(e, hasMaxLevel, g_docs + "/..");
    const char* rn = (const char*)glGetString(GL_RENDERER);
    g_tegra = rn && strstr(rn, "NVIDIA Tegra") && !hasMaxLevel;
    if (profProp("debug.ibl.tegra") > 0) g_tegra = true, hasMaxLevel = false; // tests of these ways on another chip
    SAY("GL %s | %s | %s", glGetString(GL_RENDERER), v, hasPvr ? "PVRTC in hardware" : g_tex == TEX_DXT ? "PVRTC to DXT" : g_tex == TEX_ETC ? "PVRTC to ETC2" : "PVRTC decoded");
    LOG("ext %s", s.substr(0, 900).c_str());
    {
        GLint nf = 0;
        glGetIntegerv(0x87FE, &nf);
        LOG("program binaries: %s, %d formats; %s", strstr(s.c_str(), "program_binary") ? "yes" : "no", nf,
            s.size() > 900 ? s.substr(900).c_str() : "");
    }
    // debug extensions would need more functions, so they are left out
    for (const char* x : {"GL_KHR_debug", "GL_ARB_debug_output", "GL_IMG_multisampled_render_to_texture", "GL_OES_get_program_binary",
             "GL_EXT_map_buffer_range", "GL_APPLE_sync", "GL_IMG_texture_compression_pvrtc2"}) {
        size_t p;
        while ((p = s.find(x)) != s.npos) s.replace(p, strlen(x), "GL_XX_removed");
    }
    glext = s + " GL_EXT_map_buffer_range GL_APPLE_sync GL_APPLE_texture_format_BGRA8888" + (hasPvr ? "" : " GL_IMG_texture_compression_pvrtc") +
            (s.find("GL_OES_mapbuffer") == s.npos ? " GL_OES_mapbuffer" : "") +
            (s.find("GL_EXT_discard_framebuffer") == s.npos ? " GL_EXT_discard_framebuffer" : "") + " ";
}
static double ms() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}
// The game makes two contexts and may draw the screen with either of them: the one that presents gets the window.
static void takeWindow() {
    if (winSurf == EGL_NO_SURFACE || eglGetCurrentSurface(EGL_DRAW) == winSurf) return;
    TLS* t = tl();
    Ctx* x = t->cur ? (Ctx*)st(t->cur)->p : nullptr;
    if (!x) return;
    GLint f = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &f);
    static int c;
    if (eglMakeCurrent(dpy, winSurf, winSurf, x->c)) {
        x->s = winSurf;
        glBindFramebuffer(GL_FRAMEBUFFER, f);
        if (c++ < 4) LOG("window for context %p", x->c);
    } else if (c++ < 4) LOG("no window for context %p: %x", x->c, eglGetError());
}
#include "pace.h"
#include "scene.h"
void scenePass(bool begin) {
    auto f = [=](char*) {
        if (begin) sceneBegin();
        else sceneEnd();
    };
    if (rec()) qPush(f);
    else f(nullptr);
}
static double cpuOf(int tid) {
    timespec t = {};
    clock_gettime(tid ? (clockid_t)((~tid << 3) | 6) : CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}
static double qThr;
static void present() {
    if (g_dump < 0) {
        g_dump = 0;
        benchRun();
    }
    dumpPresent();
    profPresent();
    static double last = ms(), worst = 0, prev = ms();
    static int n = 0;
    {
        std::lock_guard<std::mutex> l(wm);
        if (winChanged) {
            winChanged = false;
            TLS* t = tl();
            Ctx* x = t->cur ? (Ctx*)st(t->cur)->p : nullptr;
            eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (winSurf != EGL_NO_SURFACE) eglDestroySurface(dpy, winSurf);
            winSurf = EGL_NO_SURFACE;
            if (g_win) makeWin();
            if (x) {
                x->s = winSurf;
                if (winSurf != EGL_NO_SURFACE) eglMakeCurrent(dpy, winSurf, winSurf, x->c);
            }
        }
    }
    takeWindow();
    ringDraw();
    marksDraw();
    paceWait();
    {
        ProfT pt(0);
        if (winSurf != EGL_NO_SURFACE && !eglSwapBuffers(dpy, winSurf)) {
            static int c;
            EGLint e = eglGetError();
            if (c++ < 4)
                SAY("swap failed %x: context %p (first %p), drawing to %p (window %p), thread %ld", e, eglGetCurrentContext(), first,
                    eglGetCurrentSurface(EGL_DRAW), winSurf, (long)pthread_self());
        }
    }
    sceneTune();
    double t = ms();
    if (t - prev > worst) worst = t - prev;
    prev = t;
    n++;
    g_frames++;
    if (t - last >= 3000) {
        static double cr, cg, cq, ci;
        static int alt, rt;
        if (!tl()->play) rt = gettid();
        double a = cpuOf(0), d = cpuOf(g_gameTid), e = cpuOf(rt); /*TEST*/
        LOG("perf fps=%.1f worst=%.0f ms draws/frame=%d sound=%d test=%d render=%.1f game=%.1f driver=%.1f idle=%.1f syncs=%.1f | "
            "drawing waits %.1f, scale %d",
            n * 1000 / (t - last), worst, (int)g_draws / n, g_audioPeak, g_test, (e - cr) / n, (d - cg) / n, tl()->play ? (a - cq) / n : 0,
            (qIdleMs - ci) / n, (double)qSyncs / n, qThr / n, (int)(scS * 100));
        cr = e;
        cg = d;
        if (tl()->play) cq = a;
        ci = qIdleMs;
        qThr = 0;
        qSyncs = 0;
        int v = profProp("debug.ibl.test");
        g_test = v >= 1000 ? (alt++ & 1 ? v - 1000 : 0) : v;
        g_audioPeak = 0;
        last = t;
        n = 0;
        if (worst > 300 || upN > 15) LOG("loading (%.0f ms): %s", worst, loadTimes().c_str());
        worst = 0;
        g_draws = 0;
    }
}
// Tegra 3: the picture is handed to the screen by the driver thread (queue.h), the game is never more than one picture ahead.
std::string loadTimes() { // for the log: what loading cost since the last call
    static double was[4];
    static int num[4];
    char b[240];
    int o = snprintf(b, sizeof b, "; %d textures handed over in %.0f ms; shaders", upN, upMs);
    const char* const what[] = {"compiled", "linked", "from disk", "to disk"};
    for (int i = 0; i < 4; i++) {
        o += snprintf(b + o, sizeof b - o, " %s %d in %.0f ms", what[i], shN[i] - num[i], shT[i] - was[i]);
        was[i] = shT[i], num[i] = shN[i];
    }
    upMs = 0, upN = 0;
    return packTimes() + texTimes() + b;
}
std::atomic<int> g_rec; // pictures the game is done with
static void presentNow() {
    int n = ++g_rec;
    if (rec()) {
        static uint32_t last;
        qPush([=](char*) {
            present();
            g_shown = n;
        });
        qPublish();
        double t = ms();
        if (qW - last < Q_N) qWait(last);
        qThr += ms() - t;
        last = qW;
        if (g_test & 64) qStop();
        return;
    }
    present();
    g_shown = n;
    if (g_tegra && !(g_test & 64)) qStart();
}
// buffer mapping: a plain memory copy that is uploaded on unmap
struct Map {
    char* p;
    GLintptr off;
    GLsizeiptr len;
    bool ex;
};
static std::map<std::pair<GLenum, GLuint>, Map> maps;
static std::mutex mm;
static GLuint bound(GLenum t) { return tl()->buf[bufSlot(t)]; }
// iOS gives new textures without content as black ones, Tegra gives whatever was in the memory (coloured noise on the water, whose reflection the
// game never draws on small devices).
static void texEmpty(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLenum f, GLenum ty) {
    size_t p = f == GL_RGB ? 3 : f == GL_ALPHA || f == GL_LUMINANCE ? 1 : f == GL_LUMINANCE_ALPHA ? 2 : 4;
    p = ty == GL_UNSIGNED_BYTE ? p : ty == 0x8D61 ? p * 2 : ty == GL_FLOAT ? p * 4 : ty == GL_UNSIGNED_INT || ty == 0x84FA ? 4 : 2;
    void* z = calloc((size_t)w * h, p);
    GLint al = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &al);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(t, l, i, w, h, 0, f, ty, z);
    glPixelStorei(GL_UNPACK_ALIGNMENT, al);
    free(z);
}
static void* mapRange(GLenum t, GLintptr o, GLsizeiptr n, GLbitfield a) {
    ProfT pt(1);
    std::lock_guard<std::mutex> l(mm);
    auto k = std::make_pair(t, bound(t));
    auto& m = maps[k];
    if (m.p) {
        LOG("buffer mapped twice");
        free(m.p);
    }
    m.p = (char*)memalign(32, n ? n : 4);
    m.off = o;
    m.len = n;
    m.ex = a & 0x10;
    return m.p;
}
static GLboolean unmap(GLenum t) {
    ProfT pt(1);
    bufFilled(t);
    bufNeed(bufSlot(t));
    std::lock_guard<std::mutex> l(mm);
    auto i = maps.find({t, bound(t)});
    if (i == maps.end()) return 0;
    if (!i->second.ex) glBufferSubData(t, i->second.off, i->second.len, i->second.p);
    free(i->second.p);
    maps.erase(i);
    return 1;
}
static std::unordered_map<GLuint, int> texAlpha; // under texLock
static void upload(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void* d) {
    double a = profMs();
    glCompressedTexImage2D(t, l, f, w, h, b, n, d);
    upMs += profMs() - a;
    upN++;
}
static GLuint texBound(GLenum t) {
    St* s = sta();
    return s->want[s->unit][t != GL_TEXTURE_2D];
}
static void compressed(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void* d) {
    bool first = l == 0 && (t == GL_TEXTURE_2D || t == GL_TEXTURE_CUBE_MAP_POSITIVE_X); // decides the form of the whole texture
    if (d && texNote(d, n)) {
        std::lock_guard<std::mutex> g(texLock());
        GLuint id = texBound(t);
        auto i = texAlpha.find(id);
        int al = first || i == texAlpha.end() ? -1 : i->second;
        size_t z;
        const void* x = texStored(d, al, z);
        texAlpha[id] = al;
        upload(t, l, texFormat(al), w, h, b, (GLsizei)z, x);
        return;
    }
    if (f >= 0x8C00 && f <= 0x8C03 && !hasPvr) {
        // all levels of a texture need the same format: the first level decides
        if (g_tex != TEX_NONE && d && (t == GL_TEXTURE_2D || (t >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && t < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6))) {
            auto& al = texAlpha;
            std::lock_guard<std::mutex> g(texLock());
            GLuint id = texBound(t);
            auto i = al.find(id);
            int a = first ? -1 : i == al.end() ? 1 : i->second;
            size_t z;
            const void* x = texConvert(d, n, w, h, f == 0x8C01 || f == 0x8C03, a, z);
            al[id] = a;
            upload(t, l, texFormat(a), w, h, b, (GLsizei)z, x);
            return;
        }
        static uint32_t* buf;
        static size_t cap;
        static std::mutex m;
        std::lock_guard<std::mutex> g(m);
        size_t c = (size_t)w * h;
        if (c > cap) {
            free(buf);
            buf = (uint32_t*)malloc(c * 4);
            cap = c;
        }
        if (d) pvrtcDecode(d, w, h, f == 0x8C01 || f == 0x8C03, buf);
        glTexImage2D(t, l, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d ? buf : nullptr);
        return;
    }
    glCompressedTexImage2D(t, l, f, w, h, b, n, d);
}
static int cGen, cDel;
static void rep(std::string& s, const char* a, const char* b) {
    size_t n = strlen(a), m = strlen(b);
    for (size_t p = 0; (p = s.find(a, p)) != std::string::npos; p += m) s.replace(p, n, b);
}
static int startX() {
    static int x = profProp("debug.ibl.x");
    return x;
}
// The game writes "#extension" into the middle of its shaders. Only Apple's compiler accepts that, the line belongs to the start.
// The particles look their corner up in a small table inside the shader; the Tegra 3 only allows that for tables from outside.
static void cornersOfParticles(std::string& s) {
    size_t a = s.find("vec2 CornerUVs[4];"), b = s.rfind("CornerUVs[3] = ");
    if (a == s.npos || b == s.npos || b < a || (b = s.find(';', b)) == s.npos) return;
    s.erase(a, b + 1 - a);
    for (const char* t : {"CornerUVs[SizerIndicesInt.y].x", "CornerUVs[SizerIndicesInt.y].y"})
        for (size_t p; (p = s.find(t)) != s.npos;)
            s.replace(p, strlen(t),
                t[strlen(t) - 1] == 'x' ? "step(1.5, float(SizerIndicesInt.y))"
                                        : "(step(0.5, float(SizerIndicesInt.y)) - step(2.5, float(SizerIndicesInt.y)))");
}
static void extensionFirst(std::string& s) {
    std::string top;
    for (size_t p = 0; (p = s.find("#extension", p)) != s.npos;) {
        size_t e = s.find('\n', p);
        if (e == s.npos) e = s.size();
        std::string l = s.substr(p, e - p), n = l.substr(10, l.find(':') - 10);
        n.erase(0, n.find_first_not_of(" \t"));
        n.erase(n.find_last_not_of(" \t") + 1);
        s.replace(p, e - p, "");
        if (strstr(glext.c_str(), n.c_str()) && top.find(n) == top.npos) top += l + "\n";
    }
    if (!top.empty()) s = top + s;
}
static void drawArrays(GLenum m, GLint f, GLsizei n) {
    g_draws++;
    stDraw(false);
    profBefore();
    ProfT pt(3);
    dumpBefore();
    glDrawArrays(m, f, n);
    dumpDraw(n);
    profDraw(n);
}
static void drawElements(GLenum m, GLsizei n, GLenum t, const void* p) {
    g_draws++;
    stDraw(true);
    profBefore();
    ProfT pt(3);
    dumpBefore();
    glDrawElements(m, n, t, p);
    dumpDraw(n);
    profDraw(n);
}
// Some surfaces lie in the game's own memory: three per picture, but every letter of a text. They are copied along; waiting for the
// driver at each of them would cost more than the drawing. With "e" the corners are chosen by the list p, otherwise by f.
static void drawOwn(bool e, GLenum m, GLint f, GLsizei n, GLenum t, const void* p) {
    struct {
        GLuint i;
        QA a;
        uint32_t at;
    } v[8];
    int c = 0;
    static char d[65536];
    uint32_t z = 0, cnt = n, w = t == GL_UNSIGNED_SHORT ? 2 : 1, own = qOwn & qArr;
    bool ok = n > 0 && !(own & ~0xffffu);
    if (e) ok = ok && !tl()->buf[1] && p && (w == 2 || t == GL_UNSIGNED_BYTE) && (uint32_t)n * w <= sizeof d / 2;
    if (ok && e) {
        uint32_t lo = ~0u, hi = 0;
        for (GLsizei i = 0; i < n; i++) {
            uint32_t x = w == 2 ? ((const uint16_t*)p)[i] : ((const uint8_t*)p)[i];
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        if (!own) lo = 0; /* the corners are in a buffer, their numbers stay */
        for (GLsizei i = 0; i < n; i++)
            if (w == 2) ((uint16_t*)d)[i] = ((const uint16_t*)p)[i] - lo;
            else ((uint8_t*)d)[i] = ((const uint8_t*)p)[i] - lo;
        z = (n * w + 7) & ~7u;
        f = lo;
        cnt = hi - lo + 1;
    }
    auto len = [](const QA& a) {
        return a.n * (a.t == GL_FLOAT || a.t == GL_FIXED ? 4 : a.t == GL_BYTE || a.t == GL_UNSIGNED_BYTE ? 1 : 2);
    };
    // the values of one corner usually stand side by side: such a block is copied once
    struct {
        const char* p;
        uint32_t s, at;
    } bl[8];
    int nb = 0;
    for (GLuint i = 0; ok && i < 16; i++)
        if (own & (1u << i)) {
            QA& a = qAr[i];
            uint32_t s = a.s ? a.s : len(a), end = 0;
            const char *q = (const char*)a.p, *base = q;
            if (c == 8 || !q) {
                ok = false;
                break;
            }
            auto with = [&](GLuint j) { return own & (1u << j) && qAr[j].p && (uint32_t)(qAr[j].s ? qAr[j].s : len(qAr[j])) == s && labs((const char*)qAr[j].p - q) < (long)s; };
            for (GLuint j = 0; j < 16; j++)
                if (with(j)) base = std::min(base, (const char*)qAr[j].p);
            for (GLuint j = 0; j < 16; j++)
                if (with(j)) end = std::max(end, (uint32_t)((const char*)qAr[j].p - base) + len(qAr[j]));
            int b = 0;
            while (b < nb && (bl[b].p != base || bl[b].s != s)) b++;
            if (b == nb) {
                uint64_t l = (uint64_t)s * (cnt - 1) + end;
                if (z + l > sizeof d) {
                    ok = false;
                    break;
                }
                memcpy(d + z, base + (size_t)s * f, l);
                bl[nb++] = {base, s, z};
                z = (z + (uint32_t)l + 7) & ~7u;
            }
            v[c].i = i;
            v[c].a = a;
            v[c++].at = bl[b].at + (uint32_t)(q - base);
        }
    if (!ok) {
        qSync([&] {
            if (e) drawElements(m, n, t, p);
            else drawArrays(m, f, n);
        });
        return;
    }
    qPush(
        [=](char* x) {
            GLuint o = tl()->buf[0];
            if (c) {
                bufBind(GL_ARRAY_BUFFER, 0);
                bufNeed(0);
                for (int i = 0; i < c; i++) glVertexAttribPointer(v[i].i, v[i].a.n, v[i].a.t, v[i].a.k, v[i].a.s, x + v[i].at);
            }
            if (e) drawElements(m, n, t, x);
            else drawArrays(m, 0, n);
            if (c) {
                for (int i = 0; i < c; i++) glVertexAttribPointer(v[i].i, v[i].a.n, v[i].a.t, v[i].a.k, v[i].a.s, v[i].a.p);
                bufBind(GL_ARRAY_BUFFER, o);
            }
        },
        d, z);
}
void setupGL() {
    pthread_key_create(&tk, free);
    const char* E = "EAGLContext";
    D(E, "initWithAPI:", [](id o, SEL, uptr) -> id { return mkCtx(o); });
    D(E, "initWithAPI:sharegroup:", [](id o, SEL, uptr, id) -> id { return mkCtx(o); });
    D(E, "sharegroup", [](id o, SEL) -> id { return o; });
    D(E, "API", [](id, SEL) -> uptr { return 2; });
    D(E, "+setCurrentContext:", [](id, SEL, id c) -> uptr {
        if (rec()) {
            if (c == tl()->cur) return 1;
            qStop();
        }
        bool r = cur(c);
        if (c && r) initExt();
        return r;
    });
    D(E, "+currentContext", [](id, SEL) -> id { return tl()->cur; });
    D(E, "renderbufferStorage:fromDrawable:", [](id o, SEL, uptr, id d) -> uptr {
        qRun([] {
            GLint r = 0;
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &r);
            screenRB = r;
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB565, 1, 1);
            LOG("screen renderbuffer %d, %dx%d", r, g_w, g_h);
        });
        return 1;
    });
    D(E, "presentRenderbuffer:", [](id, SEL, uptr) -> uptr {
        presentNow();
        return 1;
    });
#define G(n) {"_" #n, Q(n)}
// values and data are copied along
#define UV(n, T, w)                                                                                                                                  \
    {"_" #n, A([](GLint l, GLsizei c, const T* v) {                                                                                                  \
         auto u = [](GLint l, GLsizei c, const T* v) {                                                                                               \
             if (!uniSame(l, c, c * w, v)) n(l, c, v);                                                                                               \
         };                                                                                                                                          \
         if (!rec()) u(l, c, v);                                                                                                                     \
         else if (l >= 0) qPush([=](char* d) { u(l, c, (const T*)d); }, v, c * w * 4);                                                               \
     })}
#define UM(n, w)                                                                                                                                     \
    {"_" #n, A([](GLint l, GLsizei c, GLboolean k, const GLfloat* v) {                                                                               \
         auto u = [](GLint l, GLsizei c, GLboolean k, const GLfloat* v) {                                                                            \
             if (!uniSame(l, c, c * w, v)) n(l, c, k, v);                                                                                            \
         };                                                                                                                                          \
         if (!rec()) u(l, c, k, v);                                                                                                                  \
         else if (l >= 0) qPush([=](char* d) { u(l, c, k, (const GLfloat*)d); }, v, c * w * 4);                                                      \
     })}
    addSyms({{"_glActiveTexture", Q(stActive)}, {"_glAttachShader", Q([](GLuint p, GLuint s) {
                                                     if (startX() & 64) profAttach(p, s);
                                                     shAttach(p, s);
                                                 })},
        {"_glBindAttribLocation", Q(shBind)}, {"_glBindBuffer", A([](GLenum t, GLuint b) {
                                                   if (rec()) {
                                                       tl()->buf[bufSlot(t)] = b;
                                                       qPush([=](char*) { bufBind(t, b); });
                                                   } else bufBind(t, b);
                                               })},
        G(glBindRenderbuffer), {"_glBindRenderbufferOES", alignThunk(F(glBindRenderbuffer))}, {"_glBindTexture", Q(stBind)}, G(glBlendEquation),
        G(glBlendFunc), G(glBlendFuncSeparate), {"_glBufferData", A([](GLenum t, GLsizeiptr n, const void* d, GLenum u) {
                                                     auto f = [](GLenum t, GLsizeiptr n, const void* d, GLenum u) {
                                                         ProfT pt(1);
                                                         bufData(t, n, d, u);
                                                     };
                                                     if (!rec()) f(t, n, d, u);
                                                     else {
                                                         bufLenSet(t, n);
                                                         if (d && n > 65536) qSync([&] { f(t, n, d, u); });
                                                         else qPush([=](char* x) { f(t, n, d ? x : nullptr, u); }, d, d ? (uint32_t)n : 0);
                                                     }
                                                 })},
        {"_glBufferSubData", A([](GLenum t, GLintptr o, GLsizeiptr n, const void* d) {
             auto f = [](GLenum t, GLintptr o, GLsizeiptr n, const void* d) {
                 ProfT pt(1);
                 bufFilled(t);
                 bufNeed(bufSlot(t));
                 glBufferSubData(t, o, n, d);
             };
             if (!rec()) f(t, o, n, d);
             else if (n > 65536) qSync([&] { f(t, o, n, d); });
             else qPush([=](char* x) { f(t, o, n, x); }, d, (uint32_t)n);
         })},
        {"_glClear", Q([](GLbitfield m) {
             ProfT pt(4);
             glClear(m);
             dumpClear(m);
         })},
        G(glClearColor), G(glClearDepthf), G(glClearStencil), G(glColorMask), G(glCreateProgram), G(glCreateShader), G(glCullFace),
        {"_glDeleteBuffers", A([](GLsizei n, const GLuint* o) {
             auto f = [](GLsizei n, const GLuint* o) {
                 ProfT pt(1);
                 bufDelete(n, o);
             };
             if (!rec()) {
                 qDrain();
                 f(n, o);
                 return;
             }
             for (int i = 0; i < n; i++)
                 for (GLuint& b : tl()->buf)
                     if (b == o[i]) b = 0;
             qPush([=](char* x) { f(n, (const GLuint*)x); }, o, n * 4);
         })},
        G(glDeleteFramebuffers), {"_glDeleteFramebuffersOES", alignThunk(F(glDeleteFramebuffers))}, {"_glDeleteProgram", Q(shDropProg)},
        G(glDeleteRenderbuffers), {"_glDeleteRenderbuffersOES", alignThunk(F(glDeleteRenderbuffers))}, {"_glDeleteShader", Q(shDrop)},
        {"_glDeleteTextures", Q(stDelTex)}, G(glDepthFunc), G(glDepthMask), G(glDisable), {"_glDisableVertexAttribArray", A([](GLuint i) {
                                                                                               if (rec()) {
                                                                                                   qArr &= ~(1u << (i & 31));
                                                                                                   qPush([=](char*) { stArr(i, false); });
                                                                                               } else stArr(i, false);
                                                                                           })},
        G(glEnable), {"_glEnableVertexAttribArray", A([](GLuint i) {
                          if (rec()) {
                              qArr |= 1u << (i & 31);
                              qPush([=](char*) { stArr(i, true); });
                          } else stArr(i, true);
                      })},
        {"_glFinish", QS([] {
             ProfT pt(6);
             glFinish();
         })},
        {"_glFlush", Q([] {
             ProfT pt(7);
             glFlush();
         })},
        {"_glGenBuffers", A(bufGen)}, G(glGenFramebuffers), {"_glGenFramebuffersOES", alignThunk(F(glGenFramebuffers))}, G(glGenRenderbuffers),
        {"_glGenRenderbuffersOES", alignThunk(F(glGenRenderbuffers))}, G(glGenTextures), {"_glGenerateMipmap", Q([](GLenum t) {
                                                                                              stTex();
                                                                                              glGenerateMipmap(t);
                                                                                          })},
        G(glGetActiveUniform), {"_glGetError", A([]() -> GLenum {
                                    return 0; /* 900 times per picture; errors show up with "#frame" */
                                })},
        G(glGetFloatv), G(glGetProgramInfoLog), G(glGetProgramiv), G(glGetShaderInfoLog), {"_glGetShaderiv", Q(shAsk)}, G(glGetUniformLocation),
        G(glIsEnabled), G(glIsFramebuffer), G(glIsProgram), G(glIsRenderbuffer), G(glPixelStorei), G(glReleaseShaderCompiler),
        {"_glScissor", Q([](GLint x, GLint y, GLsizei w, GLsizei h) {
             if (scScreen()) scView(x, y, w, h);
             glScissor(x, y, w, h);
         })},
        {"_glShaderSource", Q([](GLuint sh, GLsizei n, const char* const* t, const GLint* l) {
             std::string s;
             for (int i = 0; i < n; i++) s.append(t[i], l && l[i] >= 0 ? l[i] : strlen(t[i]));
             extensionFirst(s);
             cornersOfParticles(s);
             if (startX() & 64) profSource(sh, s);
             shSource(sh, s);
         })},
        G(glStencilFunc), G(glStencilMask), G(glStencilOp),
        {"_glTexSubImage2D", Q([](GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void* d) {
             stTex();
             glTexSubImage2D(t, l, x, y, w, h, f, ty, d);
         })},
        {"_glUniform1f", Q([](GLint l, GLfloat a) {
             GLfloat v[] = {a};
             if (!uniSame(l, 1, 1, v)) glUniform1f(l, a);
         })},
        UV(glUniform1fv, GLfloat, 1), {"_glUniform1i", Q([](GLint l, GLint a) {
                                           GLint v[] = {a};
                                           if (!uniSame(l, 1, 1, v)) glUniform1i(l, a);
                                       })},
        UV(glUniform1iv, GLint, 1), {"_glUniform2f", Q([](GLint l, GLfloat a, GLfloat b) {
                                         GLfloat v[] = {a, b};
                                         if (!uniSame(l, 1, 2, v)) glUniform2f(l, a, b);
                                     })},
        UV(glUniform2fv, GLfloat, 2), {"_glUniform3f", Q([](GLint l, GLfloat a, GLfloat b, GLfloat c) {
                                           GLfloat v[] = {a, b, c};
                                           if (!uniSame(l, 1, 3, v)) glUniform3f(l, a, b, c);
                                       })},
        UV(glUniform3fv, GLfloat, 3), {"_glUniform4f", Q([](GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
                                           GLfloat v[] = {a, b, c, d};
                                           if (!uniSame(l, 1, 4, v)) glUniform4f(l, a, b, c, d);
                                       })},
        UV(glUniform4fv, GLfloat, 4), UM(glUniformMatrix3fv, 9), UM(glUniformMatrix4fv, 16), {"_glUseProgram", Q([](GLuint p) {
                                                                                                  profProg = p;
                                                                                                  sta()->prog = p;
                                                                                              })},
        {"_glVertexAttribPointer", A([](GLuint i, GLint n, GLenum t, GLboolean k, GLsizei s, const void* p) {
             auto f = [=](char*) {
                 bufNeed(0);
                 glVertexAttribPointer(i, n, t, k, s, p);
             };
             if (g_tegra) {
                 uint32_t m = 1u << (i & 31);
                 qOwn = tl()->buf[0] ? qOwn & ~m : qOwn | m;
                 if (i < 16) qAr[i] = {n, t, k, s, p};
             }
             if (rec()) qPush(f);
             else f(nullptr);
         })},
        {"_glViewport", Q([](GLint x, GLint y, GLsizei w, GLsizei h) {
             profW = w;
             profH = h;
             if (profX & 1 && tl()->screen) {
                 w = w / 16 + 1;
                 h = h / 16 + 1;
             } else if (scScreen()) scView(x, y, w, h);
             glViewport(x, y, w, h);
         })},
        G(glReadPixels)});
    auto bindFB = Q([](GLenum t, GLuint f) {
        dumpPass();
        // 0x8CA8 and 0x8CA9 are the ends of the copy from the multisampled picture, which does not exist here
        if (t == 0x8CA8 || t == 0x8CA9) return;
        TLS* l = tl();
        l->fb = f;
        l->screen = !f || isScreen(f);
        profPass(l->screen ? 0 : f);
        glBindFramebuffer(t, l->screen ? (scOn ? scFB : 0) : f);
    });
    auto status = Q([](GLenum t) -> GLenum {
        ProfT pt(9);
        GLenum s = glCheckFramebufferStatus(t);
        if (s != GL_FRAMEBUFFER_COMPLETE) SAY("framebuffer incomplete %x", s);
        return s;
    });
    auto fbRB = Q([](GLenum t, GLenum a, GLenum rt, GLuint r) {
        if (r && r == screenRB) {
            GLuint f = tl()->fb;
            if (f && !isScreen(f)) {
                screenFBs.push_back(f);
                LOG("screen framebuffer %d", f);
            }
            tl()->screen = true;
            glBindFramebuffer(t, 0);
            return;
        }
        if (tl()->screen) {
            return;
        }
        if (a == 0x821A) {
            glFramebufferRenderbuffer(t, GL_DEPTH_ATTACHMENT, rt, r);
            a = GL_STENCIL_ATTACHMENT;
        }
        glFramebufferRenderbuffer(t, a, rt, r);
    });
    auto rbp = Q([](GLenum t, GLenum p, GLint* v) {
        GLint b = 0;
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &b);
        if (b && (GLuint)b == screenRB && (p == GL_RENDERBUFFER_WIDTH || p == GL_RENDERBUFFER_HEIGHT)) {
            *v = p == GL_RENDERBUFFER_WIDTH ? g_w : g_h;
            return;
        }
        glGetRenderbufferParameteriv(t, p, v);
    });
    auto rbs = Q([](GLenum t, GLenum f, GLsizei w, GLsizei h) {
        static bool nl = strstr(glext.c_str(), "GL_NV_depth_nonlinear");
        static int said;
        if (said < 6 && w > 64) {
            said++;
            LOG("renderbuffer %x %dx%d", f, w, h);
        }
        if (f == 0x88F0 && !strstr(glext.c_str(), "GL_OES_packed_depth_stencil")) f = GL_DEPTH_COMPONENT16;
        if (nl && f == GL_DEPTH_COMPONENT16) f = 0x8E2C;
        glRenderbufferStorage(t, f == 0x8058 && !strstr(glext.c_str(), "GL_OES_rgb8_rgba8") ? GL_RGB565 : f, w, h);
    });
    addSyms({{"_glBindFramebuffer", bindFB}, {"_glBindFramebufferOES", bindFB}, {"_glCheckFramebufferStatus", status},
        {"_glCheckFramebufferStatusOES", status}, {"_glFramebufferRenderbuffer", fbRB}, {"_glFramebufferRenderbufferOES", fbRB},
        {"_glGetRenderbufferParameteriv", rbp}, {"_glGetRenderbufferParameterivOES", rbp}, {"_glRenderbufferStorage", rbs},
        {"_glRenderbufferStorageOES", rbs}, {"_glFramebufferTexture2D", Q([](GLenum t, GLenum a, GLenum x, GLuint tx, GLint l) {
                                                 if (tl()->screen) {
                                                     LOG("texture attached to the screen ignored");
                                                     return;
                                                 }
                                                 glFramebufferTexture2D(t, a, x, tx, l);
                                             })},
        {"_glGetFramebufferAttachmentParameteriv", Q([](GLenum t, GLenum a, GLenum p, GLint* v) {
             if (tl()->screen) {
                 *v = p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE ? GL_RENDERBUFFER : p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME ? (GLint)screenRB : 0;
                 return;
             }
             glGetFramebufferAttachmentParameteriv(t, a, p, v);
         })},
        {"_glGetIntegerv", Q([](GLenum p, GLint* v) {
             ProfT pt(5);
             if (p == GL_FRAMEBUFFER_BINDING || p == 0x8CAA) {
                 *v = tl()->fb;
                 return;
             }
             stAll();
             glGetIntegerv(p, v);
         })},
        {"_glGetString", Q([](GLenum n) -> const char* {
             if (n == GL_EXTENSIONS) {
                 initExt();
                 return glext.c_str();
             }
             return (const char*)glGetString(n);
         })},
        {"_glDrawArrays", A([](GLenum m, GLint f, GLsizei n) {
             if (rec()) {
                 if (qLocal()) drawOwn(false, m, f, n, 0, nullptr);
                 else qPush([=](char*) { drawArrays(m, f, n); });
             } else drawArrays(m, f, n);
         })},
        {"_glDrawElements", A([](GLenum m, GLsizei n, GLenum t, const void* p) {
             if (rec()) {
                 if (qLocal() || !tl()->buf[1]) drawOwn(true, m, 0, n, t, p);
                 else qPush([=](char*) { drawElements(m, n, t, p); });
             } else drawElements(m, n, t, p);
         })},
        {"_glCompileShader", Q([](GLuint) { /* only when it is needed, see shader.h */ })}, {"_glLinkProgram", Q(shLink)},
        {"_glCompressedTexImage2D", Q([](GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void* d) {
             stTex();
             compressed(t, l, f, w, h, b, n, d);
         })},
        {"_glTexImage2D", Q([](GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void* d) {
             stTex();
             if (f == 0x80E1) i = 0x80E1;
             if (!d && w && h) texEmpty(t, l, i, w, h, f, ty);
             else glTexImage2D(t, l, i, w, h, b, f, ty, d);
         })},
        {"_glTexParameteri", Q([](GLenum t, GLenum p, GLint v) {
             if (p == 0x813D && !hasMaxLevel) {
                 static int c;
                 if (c++ < 3) LOG("max level %d ignored", v);
                 return;
             }
             if (g_tegra && startX() & 16 && p == GL_TEXTURE_MIN_FILTER && v == GL_LINEAR_MIPMAP_LINEAR) v = GL_LINEAR_MIPMAP_NEAREST;
             stTex();
             glTexParameteri(t, p, v);
         })},
        {"_glDiscardFramebufferEXT", F(hsa_ret0)}, {"_glMapBufferRangeEXT", A(mapRange)},
        {"_glMapBufferOES", A([](GLenum t, GLenum) -> void* { return mapRange(t, 0, bufLen(t), 0); })},
        {"_glUnmapBufferOES", A([](GLenum t) -> GLboolean {
             if (!rec()) return unmap(t);
             Map m;
             {
                 std::lock_guard<std::mutex> l(mm);
                 auto i = maps.find({t, bound(t)});
                 if (i == maps.end()) return 0;
                 m = i->second;
                 maps.erase(i);
             }
             qPush([=](char*) {
                 ProfT pt(1);
                 bufFilled(t);
                 bufNeed(bufSlot(t));
                 if (!m.ex) glBufferSubData(t, m.off, m.len, m.p);
                 free(m.p);
             });
             return 1;
         })},
        {"_glFlushMappedBufferRangeEXT", QS([](GLenum t, GLintptr o, GLsizeiptr n) {
             ProfT pt(1);
             std::lock_guard<std::mutex> l(mm);
             auto i = maps.find({t, bound(t)});
             if (i != maps.end()) {
                 i->second.ex = true;
                 bufNeed(bufSlot(t));
                 glBufferSubData(t, i->second.off + o, n, i->second.p + o);
             }
         })},
        {"_glFenceSyncAPPLE", A([](GLenum, GLbitfield) -> void* {
             ProfT pt(2);
             if (g_tegra) return (void*)(uptr)(g_rec + 1);
             if (!cSync) {
                 glFlush();
                 return (void*)1;
             }
             return cSync(dpy, EGL_SYNC_FENCE_KHR, nullptr);
         })},
        {"_glDeleteSyncAPPLE", A([](void* s) {
             if (g_tegra) return;
             if (cSync && s) dSync(dpy, s);
         })},
        {"_glClientWaitSyncAPPLE", A([](void* s, GLbitfield, uint64_t t) -> GLenum {
             if (g_tegra && s) {
                 if (fenceOld(s)) return 0x911A;
                 if (!t) return 0x911B;
                 ProfT pt(6);
                 qRun([] { glFinish(); });
                 fenceDone = g_rec + 1;
                 return 0x911C;
             }
             if (!cSync || !s) return 0x911A;
             ProfT pt(2);
             EGLint r = wSync(dpy, s, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, t);
             return r == EGL_TIMEOUT_EXPIRED_KHR ? 0x911B : 0x911A;
         })},
        {"_glGetSyncivAPPLE", A([](void* s, GLenum p, GLsizei, GLsizei* n, GLint* v) {
             if (n) *n = 1;
             if (g_tegra && s && p == 0x9114) {
                 *v = fenceOld(s) ? 0x9119 : 0x9118;
                 return;
             }
             *v =
                 p == 0x9114 ? ((!cSync || !s || wSync(dpy, s, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, 0) != EGL_TIMEOUT_EXPIRED_KHR) ? 0x9119 : 0x9118) : 0;
         })}});
    // no multisampled buffers here: plain ones, and the copy at the end of the frame
    addSyms({G(glBlendColor), G(glBlendEquationSeparate), G(glDepthRangef), {"_glDetachShader", Q(shDetach)}, G(glFrontFace), G(glGetAttachedShaders),
        G(glGetAttribLocation), G(glGetBooleanv), G(glIsShader), G(glPolygonOffset), G(glStencilFuncSeparate),
        G(glStencilOpSeparate), {"_glValidateProgram", Q([](GLuint p) {
                                     stAll();
                                     glValidateProgram(p);
                                 })},
        {"_glRenderbufferStorageMultisampleAPPLE", Q([](GLenum t, GLsizei, GLenum f, GLsizei w, GLsizei h) {
             LOG("multisampled buffer %dx%d", w, h);
             glRenderbufferStorage(t, f, w, h);
         })},
        {"_glResolveMultisampleFramebufferAPPLE", F(hsa_ret0)}});
    auto X = [](const char* n) {
        void* p = F(eglGetProcAddress(n));
        if (!p) {
            LOG("GL function %s missing", n);
            return F(hsa_ret0);
        }
        if (g_tegra) LOG("GL function %s", n);
        return alignThunk(p);
    };
    for (const char* n : {"glBindVertexArrayOES", "glDeleteVertexArraysOES", "glGenVertexArraysOES", "glBeginQueryEXT", "glEndQueryEXT",
             "glGenQueriesEXT", "glDeleteQueriesEXT", "glGetQueryObjectuivEXT", "glGetQueryivEXT", "glIsQueryEXT"})
        addSyms({{strdup((std::string("_") + n).c_str()), X(n)}});
}
