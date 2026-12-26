// Entry points from Java, game thread, crash log.
#include "hsa.h"
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/system_properties.h>
#include <sys/stat.h>
#include <android/native_window_jni.h>
volatile bool g_quit, g_paused;
extern int g_memMB;
extern std::string g_lang, g_country;
void later(double s, std::function<void()> f);
double nowSec();
void touchEvent(int id, int phase, float x, float y);
void padConnected(bool on);
void padTouched(); // pad.cpp
bool startButton(); // patches.cpp
void appEvent(int e);
void glWindowChanged(ANativeWindow* w);
void audioPause(bool p);
void setupExceptions();
void setupSys2();
void silenceServices();
void callInitialize(); // objc.cpp
static struct sigaction old[32];
std::string memAt(uptr a) {
    int fd[2];
    if (pipe(fd)) return "";
    uptr b[12] = {};
    std::string r;
    if (write(fd[1], (void*)a, sizeof b) == (ssize_t)sizeof b && read(fd[0], b, sizeof b) > 0)
        for (uptr v : b) {
            char t[40];
            snprintf(t, 40, "%lx ", (unsigned long)v);
            r += t;
        }
    close(fd[0]);
    close(fd[1]);
    return r;
}
// the memory areas around some addresses; reads the list without taking memory of its own
static void mapsLog(std::initializer_list<uptr> a) {
    int f = open("/proc/self/maps", O_RDONLY);
    if (f < 0) return;
    static char buf[8192];
    size_t have = 0;
    char last[200] = "";
    bool shown = false, after = false;
    for (;;) {
        ssize_t n = read(f, buf + have, sizeof buf - 1 - have);
        if (n <= 0) break;
        have += n;
        buf[have] = 0;
        char* l = buf;
        for (char* e; (e = strchr(l, '\n')); l = e + 1) {
            *e = 0;
            unsigned long x = 0, y = 0;
            sscanf(l, "%lx-%lx", &x, &y);
            bool hit = false;
            for (uptr v : a) hit |= v >= x && v <= y;
            if (hit || after) {
                if (hit && !shown && *last) LOG("map %s", last);
                LOG("map %s", l);
            }
            after = hit;
            shown = hit;
            snprintf(last, sizeof last, "%s", l);
        }
        have -= l - buf;
        memmove(buf, l, have);
    }
    close(f);
}
#ifdef __aarch64__
#define PC(m) ((uptr)(m).pc)
#define LR(m) ((uptr)(m).regs[30])
#define SP(m) ((uptr)(m).sp)
#define FP(m) ((uptr)(m).regs[29])
#define R(m, n) ((uptr)(m).regs[n])
#else
#define PC(m) ((uptr)(m).arm_pc)
#define LR(m) ((uptr)(m).arm_lr)
#define SP(m) ((uptr)(m).arm_sp)
#define FP(m) ((uptr)(m).arm_r7)
#define R(m, n) ((uptr)(&(m).arm_r0)[n])
#endif
static void onSig(int s, siginfo_t* i, void* c) {
    ucontext_t* u = (ucontext_t*)c;
    static volatile int busy;
    if (__sync_add_and_fetch(&busy, 1) > 1) {
        for (;;) pause();
    }
    auto& m = u->uc_mcontext;
    char nm[40] = "", pt[64];
    snprintf(pt, 64, "/proc/self/task/%d/comm", gettid());
    if (int f = open(pt, O_RDONLY); f >= 0) {
        ssize_t n = read(f, nm, 39);
        if (n > 0) nm[n - (nm[n - 1] == '\n')] = 0;
        close(f);
    }
    SAY("SIGNAL %d addr %p thread %d %s pc %08lx lr %08lx", s, i->si_addr, gettid(), nm, (unsigned long)PC(m), (unsigned long)LR(m));
#ifdef __aarch64__
    for (int k = 0; k < 30; k += 6)
        SAY("x%d %lx %lx %lx %lx %lx %lx", k, (long)R(m, k), (long)R(m, k + 1), (long)R(m, k + 2), (long)R(m, k + 3), (long)R(m, k + 4), (long)R(m, k + 5));
    SAY("sp %lx, code at %lx", (long)SP(m), (long)g_slide);
#else
    SAY("r0 %08lx r1 %08lx r2 %08lx r3 %08lx r4 %08lx r5 %08lx r6 %08lx", m.arm_r0, m.arm_r1, m.arm_r2, m.arm_r3, m.arm_r4, m.arm_r5, m.arm_r6);
    SAY("r7 %08lx r8 %08lx r9 %08lx r10 %08lx r11 %08lx r12 %08lx sp %08lx", m.arm_r7, m.arm_r8, m.arm_r9, m.arm_r10, m.arm_fp, m.arm_ip, m.arm_sp);
#endif
    {
        uptr* w = (uptr*)(SP(m) & ~(uptr)3);
        for (int k = 0; k < 96; k += 8)
            SAY("stack %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", (unsigned long)w[k], (unsigned long)w[k + 1], (unsigned long)w[k + 2],
                (unsigned long)w[k + 3], (unsigned long)w[k + 4], (unsigned long)w[k + 5], (unsigned long)w[k + 6], (unsigned long)w[k + 7]);
        SAY("own code at %lx", (unsigned long)onSig);
    }
    mapsLog({(uptr)i->si_addr, PC(m), LR(m), R(m, 1), R(m, 2)});
    SAY("r0 -> %s", memAt(R(m, 0)).c_str());
    SAY("r%d -> %s", sizeof(void*) == 8 ? 19 : 4, memAt(R(m, sizeof(void*) == 8 ? 19 : 4)).c_str());
    backtraceLog(PC(m), LR(m), SP(m));
    sigaction(s, &old[s], nullptr);
    busy = 0;
}
// console command #where: the calls the game thread is in. The game's functions keep (previous frame, return address) pairs at r7 or x29
static void onWhere(int, siginfo_t*, void* c) {
    auto& m = ((ucontext_t*)c)->uc_mcontext;
    auto in = [](uptr a) { return a >= g_text0 && a < g_text1; };
    std::string s;
    char b[24];
    auto add = [&](uptr a) {
        snprintf(b, 24, " %lx", (unsigned long)(in(a) ? a - g_slide : a));
        s += b;
    };
    add(PC(m));
    add(LR(m));
    uptr sp = SP(m), f = FP(m);
    static int tube[2] = {-1, -1};
    if (tube[0] < 0) pipe(tube);
    auto there = [&](uptr a) { // is there memory? the search may go past the end of a stack
        char c[2 * sizeof(void*)];
        return write(tube[1], (void*)a, sizeof c) == (ssize_t)sizeof c && read(tube[0], c, sizeof c) == (ssize_t)sizeof c;
    };
    auto pair = [&](uptr f) { return f >= sp && f < sp + 0x40000 && !(f & 3) && there(f) && in(((uptr*)f)[1] & ~(uptr)1) && *(uptr*)f > f; };
    if (!pair(f))
        for (f = sp & ~(sizeof f - 1); f < sp + 0x1000 && !(pair(f) && pair(*(uptr*)f)); f += sizeof f) {}
    s += " |";
    for (int i = 0; i < 40 && pair(f); i++) {
        add(((uptr*)f)[1]);
        f = *(uptr*)f;
    }
    SAY("where %d:%s", gettid(), s.c_str());
}
void whereIs(int tid) {
    struct sigaction a = {};
    a.sa_sigaction = onWhere;
    a.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGURG, &a, nullptr);
    syscall(__NR_tgkill, getpid(), tid, SIGURG);
}
#ifdef IBL_TESTS
// Test builds: when no picture comes for more than 1.5 seconds, the log tells where every thread is.
#include <dirent.h>
extern std::atomic<int> g_frames;
static void watchPictures() {
    pthread_t t;
    pthread_create(
        &t, nullptr,
        [](void*) -> void* {
            int seen = 0, told = 0;
            double since = nowSec();
            for (;; usleep(100000)) {
                if (int f = g_frames; f != seen || g_paused || !f) {
                    if (told) LOG("hang: over after %.1f s", nowSec() - since);
                    seen = f, since = nowSec(), told = 0;
                    continue;
                }
                if (nowSec() - since < 1.5 + told * 1.5 || told > 3) continue;
                told++;
                LOG("hang: no picture for %.1f s", nowSec() - since);
                DIR* d = opendir("/proc/self/task");
                while (dirent* e = d ? readdir(d) : nullptr) {
                    int tid = atoi(e->d_name);
                    char p[64], b[256] = "";
                    snprintf(p, 64, "/proc/self/task/%d/stat", tid);
                    if (!tid || tid == gettid()) continue;
                    if (int h = open(p, O_RDONLY); h >= 0) read(h, b, 255), close(h);
                    char* q = strrchr(b, ')');
                    if (!q) continue;
                    *q = 0;
                    LOG("hang: %d %c %s", tid, q[2], strchr(b, '(') + 1);
                    if (!strstr(b, "(IB")) continue; // only our own threads have the stack the handler reads
                    whereIs(tid);
                    usleep(3000);
                }
                if (d) closedir(d);
            }
            return nullptr;
        },
        nullptr);
}
#endif
// every thread needs its own stack for the signal handler
void threadSetup() {
    static pthread_key_t k;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, [] {
        pthread_key_create(&k, [](void* p) {
            stack_t s = {};
            s.ss_flags = SS_DISABLE;
            s.ss_size = 65536;
            sigaltstack(&s, nullptr);
            free(p);
        });
    });
    if (pthread_getspecific(k)) return;
    lowStackStarted();
    void* p = malloc(65536);
    pthread_setspecific(k, p);
    stack_t ss = {};
    ss.ss_sp = p;
    ss.ss_size = 65536;
    sigaltstack(&ss, nullptr);
}
std::string g_binary;
void* gameThread(void*) {
    pthread_setname_np(pthread_self(), "IBMain");
    threadSetup();
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_sigaction = onSig;
    a.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGFPE, SIGTRAP}) sigaction(s, &a, &old[s]);
    setupObjC();
    setupSys();
    setupSys2();
    setupSys3();
    setupExceptions();
    setupApple();
    setupGL();
    setupAudio();
    if (!loadImage(g_binary.c_str())) return nullptr;
    silenceServices();
    runInitialisers();
    initAppleLate();
    callInitialize();
    chdir(g_bundle.c_str());
    void profAll();
    profAll();
#ifdef IBL_TESTS
    watchPictures();
#endif
    SAY("starting the game");
    static const char* av[] = {"SwordGame", nullptr};
    int r = ((int (*)(int, const char**))guestEntry())(1, av);
    SAY("game ended %d", r);
    return nullptr;
}
// options.txt in the folder of the game, written with the standard values when it is not there
int g_fps = 30;
static void readOptions(const std::string& name) {
    char l[256];
    if (FILE* f = fopen(name.c_str(), "r")) {
        while (fgets(l, sizeof l, f)) sscanf(l, " fps = %d", &g_fps);
        fclose(f);
    } else if (FILE* f = fopen(name.c_str(), "w")) {
        fputs("# Infinity Blade for Android\n# fps=30: 30 pictures per second, evenly spaced with the display\n# fps=35: up to 35, as the original game does it\nfps=30\n", f);
        fclose(f);
    }
    char t[PROP_VALUE_MAX];
    if (testProp("debug.ibl.fps", t) > 0 && atoi(t)) g_fps = atoi(t);
    if (g_fps != 35) g_fps = 30;
    SAY("pictures per second: %d", g_fps);
}
void paceRefresh(int64_t t);
#define J(r, n) extern "C" JNIEXPORT r JNICALL Java_com_ast_infinityblade_MainActivity_##n
J(jboolean, nReserve)(JNIEnv*, jclass) { return reserveImage(); }
J(void, nInit)(JNIEnv* e, jclass, jstring dir, jstring lang, jstring country, jboolean tablet, jint memMB, jboolean test) {
    auto s = [&](jstring j) {
        const char* c = e->GetStringUTFChars(j, nullptr);
        std::string r = c;
        e->ReleaseStringUTFChars(j, c);
        return r;
    };
    std::string d = s(dir);
    g_bundle = d + "/SwordGame.app";
    g_docs = d + (test ? "/DocumentsTest" : "/Documents"); // tests get their own folder for saved games
    g_binary = g_bundle + (sizeof(void*) == 8 ? "/SwordGame64" : "/SwordGame"); // see import.cpp
    readOptions(d + "/options.txt");
    mkdir(g_docs.c_str(), 0777);
    g_lang = s(lang);
    g_country = s(country);
    g_tablet = tablet;
    g_memMB = memMB;
}
J(void, nSurface)(JNIEnv* e, jclass, jobject sf, jint w, jint h) {
    static bool started;
    ANativeWindow* n = sf ? ANativeWindow_fromSurface(e, sf) : nullptr;
    if (!started) {
        if (!n) return;
        started = true;
        g_win = n;
        g_w = w;
        g_h = h;
        SAY("surface %dx%d", w, h);
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        lowInit();
        if (!lowStack(&at, 8 << 20)) pthread_attr_setstacksize(&at, 8 << 20);
        pthread_create(&t, &at, gameThread, nullptr);
        return;
    }
    glWindowChanged(n);
}
J(void, nRefresh)(JNIEnv*, jclass, jlong t) { paceRefresh(t); }
J(void, nTouch)(JNIEnv*, jclass, jint id, jint ph, jfloat x, jfloat y) {
    padTouched();
    touchEvent(id, ph, x, y);
}
J(void, nAxes)(JNIEnv*, jclass, jfloat lx, jfloat ly, jfloat rx, jfloat ry, jfloat lt, jfloat rt) {
    g_pad.lx = lx;
    g_pad.ly = ly;
    g_pad.rx = rx;
    g_pad.ry = ry;
    g_pad.lt = lt;
    g_pad.rt = rt;
}
void padButton(int b, bool d) {
    bool* p[] = {&g_pad.a, &g_pad.b, &g_pad.x, &g_pad.y, &g_pad.l1, &g_pad.r1, &g_pad.up, &g_pad.down, &g_pad.left, &g_pad.right};
    static double t0[14];
    if (b < 0 || b > 13) return;
    bool* q = b < 10 ? p[b] : b == 12 ? &g_pad.start : b == 13 ? &g_pad.back : nullptr;
    float* f = b == 10 ? &g_pad.lt : &g_pad.rt;
    // the game samples once per frame: a very short press stays visible for a moment
    double wait = 0;
    if (d) t0[b] = nowSec();
    else wait = 0.07 - (nowSec() - t0[b]);
    auto set = [=] {
        // the start screen of the game only knows the finger; the press is used up by it
        if (d && (b == 0 || b == 12) && startButton()) return;
        if (q) *q = d;
        else *f = d;
    };
    if (wait > 0) later(wait, set);
    else mainPost(set);
}
J(void, nButton)(JNIEnv*, jclass, jint b, jboolean d) { padButton(b, d); }
// tests: "#keys [times*]a b x y l r U D L R S <45 800" presses buttons one after the other (l r = L1 R1, S = start), numbers are pauses in milliseconds
void padKeys(std::string s) {
    padConnected(true);
    pthread_t t;
    pthread_create(
        &t, nullptr,
        [](void* p) -> void* {
            std::string s = *(std::string*)p;
            delete (std::string*)p;
            while (g_paused && !g_quit) usleep(20000);
            usleep(300000); /* am start pauses the app for a moment, a press would get lost there */
            int times = 1;
            size_t star = s.find('*');
            if (star != s.npos) {
                times = atoi(s.c_str());
                s = s.substr(star + 1);
            }
            for (int n = 0; n < times && !g_quit; n++) {
                LOG("keys: round %d", n + 1);
                for (size_t i = 0; i < s.size();) {
                    if (s[i] == ' ') {
                        i++;
                        continue;
                    }
                    if (isdigit(s[i])) {
                        int ms = atoi(&s[i]);
                        while (i < s.size() && isdigit(s[i])) i++;
                        for (double t = nowSec() + ms / 1000.; nowSec() < t;) usleep(20000);
                        continue;
                    }
                    if (s[i] == '<' || s[i] == '>') { // "<45" pushes the left stick to the upper right and lets it go, ">" the right one
                        float g = atof(&s[i + 1]) * 3.14159f / 180;
                        float *x = s[i] == '<' ? &g_pad.lx : &g_pad.rx, *y = s[i] == '<' ? &g_pad.ly : &g_pad.ry;
                        for (i++; i < s.size() && isdigit(s[i]);) i++;
                        for (int j = 1; j <= 8; j++, usleep(16000)) {
                            float r = j < 4 ? j / 4.f : j < 7 ? 1 : 0;
                            *x = cosf(g) * r;
                            *y = sinf(g) * r;
                        }
                        continue;
                    }
                    static const char k[] = "abxylrUDLR  S";
                    const char* f = strchr(k, s[i++]);
                    if (!f) continue;
                    int hold = 90;
                    if (i < s.size() && s[i] == '=') { // "b=3000" holds it that long
                        hold = atoi(&s[++i]);
                        while (i < s.size() && isdigit(s[i])) i++;
                    }
                    auto wait = [&hold] {
                        for (double t = nowSec() + hold / 1000.; nowSec() < t;) usleep(10000);
                    };
                    padButton(f - k, true);
                    wait();
                    padButton(f - k, false);
                    hold = 90;
                    wait();
                }
            }
            LOG("keys: done");
            return nullptr;
        },
        new std::string(s));
    pthread_detach(t);
}
void consoleCommand(const std::string& s);
J(void, nConsole)(JNIEnv* e, jclass, jstring s) {
    const char* c = e->GetStringUTFChars(s, nullptr);
    consoleCommand(c);
    e->ReleaseStringUTFChars(s, c);
}
J(void, nQuiet)(JNIEnv*, jclass, jboolean on) {
    extern bool g_quiet;
    g_quiet = on;
}
J(void, nPad)(JNIEnv*, jclass, jboolean on) { padConnected(on); }
J(void, nActive)(JNIEnv*, jclass, jboolean on) {
    if (on) g_paused = false;
    appEvent(on);
    audioPause(!on);
    if (!on) usleep(100000), g_paused = true;
}
