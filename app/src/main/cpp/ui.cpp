// iOS views of the game (start pictures, films, a few texts): every change is passed on to a real Android view, see Ui.java.
// Also here: threads, timers, the music player and the parts of the game that talk to servers which no longer exist (switched off).
#include "hsa.h"
#include <jni.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <atomic>
#include <mutex>
#include <initializer_list>
#define D(c, s, ...) def(c, s, F(+__VA_ARGS__))
#define A(...) alignThunk(F(+__VA_ARGS__))
#define V(...) variadic(F(+__VA_ARGS__))
#define NOP(c, s) def(c, s, F(hsa_ret0), true)
struct R4 {
    CGFloat x, y, w, h;
};
struct Sz {
    CGFloat w, h;
};
struct P2 {
    CGFloat x, y;
};
void later(double s, std::function<void()> f);
double nowSec();
CGFloat* uiRect(id v);
CGFloat pointScale();
extern bool g_tablet;
extern id mainThread, glView;
static JavaVM* vm;
static jclass ui;
static jmethodID mCmd, mMeasure, mSound, mMusic;
JNIEnv* javaEnv() {
    JNIEnv* e = nullptr;
    if (!vm) return nullptr;
    if (vm->GetEnv((void**)&e, JNI_VERSION_1_6) == JNI_OK) return e;
    static pthread_key_t k;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, [] { pthread_key_create(&k, [](void*) { vm->DetachCurrentThread(); }); });
    if (vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return nullptr;
    pthread_setspecific(k, (void*)1);
    return e;
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* v, void*) {
    vm = v;
    JNIEnv* e;
    if (v->GetEnv((void**)&e, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = e->FindClass("com/ast/infinityblade/Ui");
    if (!c) return JNI_ERR;
    ui = (jclass)e->NewGlobalRef(c);
    mCmd = e->GetStaticMethodID(ui, "cmd", "(IIFFFFLjava/lang/String;)V");
    mMeasure = e->GetStaticMethodID(ui, "measure", "(Ljava/lang/String;Ljava/lang/String;FF)I");
    mSound = e->GetStaticMethodID(ui, "sound", "(Ljava/lang/String;Z)V");
    mMusic = e->GetStaticMethodID(ui, "music", "(IIFLjava/lang/String;)V");
    return e->ExceptionCheck() ? JNI_ERR : JNI_VERSION_1_6;
}
enum {
    MAKE = 0,
    FRAME,
    ADD,
    REMOVE,
    HIDDEN,
    ALPHA,
    ENABLED,
    LIGHT,
    ALIGN,
    BACK,
    COLOR,
    TEXT,
    PICTURE,
    PICTURE_LIT,
    FONT,
    LINES,
    MODE,
    FREE,
    PLAY,
    PAUSE,
    STOP,
    LOOP,
    OPEN,
    FRONT,
    COLOR_OFF,
    COLOR_LIT,
    GLIDE,
    TURN
};
static jstring js(JNIEnv* e, const std::string& s) {
    std::u16string o;
    for (size_t i = 0; i < s.size();) {
        uint8_t c = s[i];
        uint32_t v;
        int n;
        if (c < 0x80) {
            v = c;
            n = 1;
        } else if (c < 0xe0) {
            v = c & 31;
            n = 2;
        } else if (c < 0xf0) {
            v = c & 15;
            n = 3;
        } else {
            v = c & 7;
            n = 4;
        }
        for (int k = 1; k < n && i + k < s.size(); k++) v = v << 6 | (s[i + k] & 63);
        i += n;
        if (v > 0xffff) {
            v -= 0x10000;
            o += (char16_t)(0xd800 + (v >> 10));
            o += (char16_t)(0xdc00 + (v & 0x3ff));
        } else o += (char16_t)v;
    }
    return e->NewString((const jchar*)o.data(), o.size());
}
#ifdef IBL_EMUL // development on the PC: no Java there
void emuCmd(int op, int id, float a, float b, float c, float d, const std::string* s);
#else
static void emuCmd(int, int, float, float, float, float, const std::string*) {}
#endif
static void cmd(int op, int id, float a = 0, float b = 0, float c = 0, float d = 0, const std::string* s = nullptr) {
    JNIEnv* e = javaEnv();
    if (!e) {
        emuCmd(op, id, a, b, c, d, s);
        return;
    }
    jstring t = s ? js(e, *s) : nullptr;
    e->CallStaticVoidMethod(ui, mCmd, op, id, a, b, c, d, t);
    if (t) e->DeleteLocalRef(t);
    if (e->ExceptionCheck()) {
        e->ExceptionDescribe();
        e->ExceptionClear();
    }
}
// ---- views. HState: inum = number of the Java view, p = frame, arr = subviews (kept), prop["super"] = parent (not kept)
static std::recursive_mutex* lockp;
static std::map<int, id> byId;
static std::atomic<int> nextId{1};
struct Lk {
    Lk() { lockp->lock(); }
    ~Lk() { lockp->unlock(); }
};
static thread_local float animTime, animDelay;
static int kind(id v) { return isKind(v, "UIImageView") ? 1 : isKind(v, "UIButton") ? 2 : isKind(v, "UILabel") ? 3 : isKind(v, "MovieView") ? 4 : isKind(v, "UIActivityIndicatorView") ? 5 : 0; }
static int uid(id v) {
    auto* h = st(v);
    if (!h->inum) {
        Lk l;
        if (!h->inum) {
            int n = nextId++;
            byId[n] = v;
            h->inum = n;
            cmd(MAKE, n, kind(v));
            CGFloat* r = uiRect(v);
            cmd(FRAME, n, r[0], r[1], r[2], r[3]);
        }
    }
    return (int)h->inum;
}
static id superOf(id v) {
    auto& p = st(v)->prop;
    auto i = p.find("super");
    return i == p.end() ? nullptr : i->second;
}
id superView(id v) { return superOf(v); }
// the view a finger lands on, like hitTest:withEvent:
static id hit(id v, float x, float y) {
    auto* h = st(v);
    if (h->isInt || h->num <= -0.99) return nullptr;
    auto t = h->prop.find("touch");
    if (t != h->prop.end() && t->second ? !st(t->second)->inum : kind(v) == 1 || kind(v) == 3) return nullptr;
    CGFloat* r = uiRect(v);
    x -= r[0];
    y -= r[1];
    for (size_t i = h->arr.size(); i-- > 0;)
        if (id s = hit(h->arr[i], x, y)) return s;
    return x >= 0 && y >= 0 && x < r[2] && y < r[3] ? v : nullptr;
}
id hitView(float x, float y) {
    extern id theWindow;
    id v = theWindow;
    if (!v) return glView;
    auto* h = st(v);
    for (size_t i = h->arr.size(); i-- > 0;)
        if (id s = hit(h->arr[i], x, y)) return s;
    return glView;
}
static void detach(id v) {
    id s = superOf(v);
    if (!s) return;
    auto& a = st(s)->arr;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i] == v) {
            a.erase(a.begin() + i);
            break;
        }
    st(v)->prop.erase("super");
    cmd(REMOVE, uid(v));
    release(v);
}
static void insert(id p, id v, int at) {
    if (!v) return;
    retain(v);
    if (!glView && className(v) == "EAGLView") glView = v;
    detach(v);
    auto& a = st(p)->arr;
    if (at < 0 || at > (int)a.size()) {
        at = -1;
        a.push_back(v);
    } else a.insert(a.begin() + at, v);
    st(v)->prop["super"] = p;
    uid(v);
    cmd(ADD, uid(v), uid(p), at);
}
static int indexOf(id p, id v) {
    auto& a = st(p)->arr;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i] == v) return (int)i;
    return -1;
}
static void setF(id v, R4 r) {
    CGFloat* f = uiRect(v);
    f[0] = r.x;
    f[1] = r.y;
    f[2] = r.w;
    f[3] = r.h;
    if (st(v)->inum && animTime > 0) cmd(GLIDE, (int)st(v)->inum, animTime, animDelay);
    if (st(v)->inum) cmd(FRAME, (int)st(v)->inum, r.x, r.y, r.w, r.h);
}
// ---- pictures
static bool pngSize(const std::string& p, int& w, int& h) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    uint8_t b[64];
    size_t n = fread(b, 1, 64, f);
    fclose(f);
    if (n < 40) return false;
    for (int o : {0, 16})
        if (!memcmp(b + o + 12, "IHDR", 4)) {
            w = b[o + 16] << 24 | b[o + 17] << 16 | b[o + 18] << 8 | b[o + 19];
            h = b[o + 20] << 24 | b[o + 21] << 16 | b[o + 22] << 8 | b[o + 23];
            return true;
        }
    // files made by Xcode have an additional chunk "CgBI" of 16 bytes in front
    return false;
}
static bool jpgSize(const std::string& p, int& w, int& h) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    unsigned char c[9];
    if (fread(c, 1, 2, f) == 2 && c[0] == 0xff && c[1] == 0xd8)
        while (fread(c, 1, 4, f) == 4 && c[0] == 0xff) {
            int n = c[2] << 8 | c[3];
            if (c[1] >= 0xc0 && c[1] <= 0xcf && c[1] != 0xc4 && c[1] != 0xc8 && c[1] != 0xcc) {
                if (fread(c, 1, 5, f) == 5) {
                    h = c[1] << 8 | c[2];
                    w = c[3] << 8 | c[4];
                    ok = true;
                }
                break;
            }
            if (n < 2 || fseek(f, n - 2, SEEK_CUR)) break;
        }
    fclose(f);
    return ok;
}
static id picture(const std::string& p) {
    int w, h;
    if (!pngSize(p, w, h) && !jpgSize(p, w, h)) {
        LOG("picture %s missing", p.c_str());
        return nullptr;
    }
    id o = newObj("UIImage");
    auto* s = st(o);
    s->s = p;
    float k = p.find("@2x") != p.npos ? 2 : 1;
    s->p = new Sz{w / k, h / k};
    return autorelease(o);
}
static std::string named(std::string n) {
    if (n.size() > 4 && n[n.size() - 4] == '.' && n.compare(n.size() - 4, 4, ".png") && !access((g_bundle + "/" + n).c_str(), R_OK))
        return g_bundle + "/" + n;
    size_t d = n.rfind(".png");
    std::string b = d != n.npos && d == n.size() - 4 ? n.substr(0, d) : n;
    b = g_bundle + "/" + b;
    for (const char* x : {g_tablet ? "@2x~ipad.png" : "@2x~iphone.png", "@2x.png", g_tablet ? "~ipad.png" : "~iphone.png", ".png"})
        if (!access((b + x).c_str(), R_OK)) return b + x;
    return b + ".png";
}
static void setFont(id v, id f) {
    st(v)->prop["font"] = retain(f);
    if (!f) return;
    std::string s = st(f)->s;
    cmd(FONT, uid(v), (float)st(f)->num, 0, 0, 0, &s);
}
static id colour(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
    id c = newObj("UIColor");
    st(c)->p = new R4{r, g, b, a};
    return autorelease(c);
}
static void col(int op, id v, id c) {
    R4* k = c ? (R4*)st(c)->p : nullptr;
    static R4 none = {0, 0, 0, 0};
    if (!k) k = &none;
    cmd(op, uid(v), k->x, k->y, k->w, k->h);
}
static Sz measure(const std::string& s, id font, float width) {
    JNIEnv* e = javaEnv();
    if (s.empty()) return {0, 0};
    if (!e) {
        float z = font ? (float)st(font)->num : 17, w = s.size() * z * .55f;
        int l = width > 0 && w > width ? (int)(w / width) + 1 : 1;
        return {l > 1 ? width : w, l * z * 1.2f};
    }
    jstring a = js(e, s), b = js(e, font ? st(font)->s : std::string());
    int r = e->CallStaticIntMethod(ui, mMeasure, a, b, font ? (float)st(font)->num : 17.f, width);
    if (e->ExceptionCheck()) {
        e->ExceptionDescribe();
        e->ExceptionClear();
    }
    e->DeleteLocalRef(a);
    e->DeleteLocalRef(b);
    return {(float)(r >> 16 & 0x7fff), (float)(r & 0xffff)};
}
static std::string textOf(id v) {
    id t = st(v)->prop["text"];
    return t ? cstr(t) : "";
}
static Sz fits(id v, float w) {
    if (kind(v) == 1 || (kind(v) == 2 && st(v)->prop["picture"])) {
        id p = st(v)->prop["picture"];
        if (p && st(p)->p) return *(Sz*)st(p)->p;
    }
    return measure(textOf(v), st(v)->prop["font"], w);
}
// ---- buttons
struct Act {
    id t;
    SEL s;
    uint32_t ev;
};
static std::map<id, std::vector<Act>> actions;
static void fire(id b, uint32_t ev) {
    std::vector<Act> t;
    {
        Lk l;
        auto i = actions.find(b);
        if (i != actions.end()) t = i->second;
    }
    retain(b);
    for (auto& a : t)
        if (a.ev & ev) ((void (*)(id, SEL, id))hsa_lookup(a.t, a.s))(a.t, a.s, b);
    release(b);
}
extern "C" JNIEXPORT void JNICALL Java_com_ast_infinityblade_Ui_nControl(JNIEnv*, jclass, jint n, jint ev) {
    mainPost([=] {
        id b = nullptr;
        {
            Lk l;
            auto i = byId.find(n);
            if (i != byId.end()) b = i->second;
        }
        if (b) fire(b, ev);
    });
}
// ---- films
void postNotificationInfo(const std::string& name, id obj, id info);
void silenceAll(const char* cls); // objc.cpp
extern "C" JNIEXPORT void JNICALL Java_com_ast_infinityblade_Ui_nMovie(JNIEnv*, jclass, jint n, jint ev) {
    mainPost([=] {
        id v = nullptr;
        {
            Lk l;
            auto i = byId.find(n);
            if (i != byId.end()) v = i->second;
        }
        if (!v) return;
        id p = (id)st(v)->prop["player"];
        LOG("film %d: %s", n, ev == 1 ? "ready" : ev == 2 ? "finished" : "not playable");
        if (p && ev > 1) {
            id d = msg((id)hostClass("NSMutableDictionary"), "new");
            id k = str("MPMoviePlayerPlaybackDidFinishReasonUserInfoKey"), r = num(0, true, ev == 3 ? 1 : 0);
            msg<void>(d, "setObject:forKey:", r, k);
            retain(p);
            postNotificationInfo("MPMoviePlayerPlaybackDidFinishNotification", p, d);
            release(p);
        }
    });
}
static std::vector<std::string> sounds;
static void sound(uint32_t n, bool play) {
    if (n < 1 || n > sounds.size()) return;
    JNIEnv* e = javaEnv();
    if (!e) return;
    jstring s = js(e, sounds[n - 1]);
    e->CallStaticVoidMethod(ui, mSound, s, (jboolean)play);
    e->DeleteLocalRef(s);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
// ---- threads
struct Thr {
    id t, a;
    SEL s;
};
void threadSetup();
extern int g_gameTid;
static void detachThread(SEL s, id t, id a) {
    auto* x = new Thr{retain(t), retain(a), s};
    LOG("new thread for %s %s", className(t).c_str(), s);
    pthread_attr_t at;
    pthread_attr_init(&at);
    void* st = lowStack(&at, 8 << 20);
    if (!st) pthread_attr_setstacksize(&at, 8 << 20);
    pthread_t h;
    pthread_create(
        &h, &at,
        [](void* p) -> void* {
            threadSetup();
            if (!strcmp(((Thr*)p)->s, "MainUE3GameThread:")) {
                g_gameTid = gettid();
                pthread_setname_np(pthread_self(), "IBGame");
            }
            hsa_callsafe(F(+[](void* q) {
                Thr* x = (Thr*)q;
                id pool = msg(newObj("NSAutoreleasePool"), "init");
                ((void (*)(id, SEL, id))hsa_lookup(x->t, x->s))(x->t, x->s, x->a);
                msg<void>(pool, "release");
            }),
                (uptr)p, 0, 0, 0);
            return nullptr;
        },
        x);
    pthread_detach(h);
    lowStackThread(st, h, true);
}
// like on iOS the timer keeps its target alive until it has fired for the last time
static void timer(id t, double dt, id target, SEL s, bool rep) {
    retain(t);
    retain(target);
    later(dt, [=] {
        if (!st(t)->isInt) {
            ((void (*)(id, SEL, id))hsa_lookup(target, s))(target, s, t);
            if (rep && !st(t)->isInt) timer(t, dt, target, s, rep);
        }
        release(target);
        release(t);
    });
}
static void runBlock(id b) {
    if (b) ((void (*)(id))blockFn(b))(b);
}
// the older way to animate: everything between beginAnimations and commitAnimations, a method of the delegate is called at the end
struct Anim {
    double t = 0.2, d = 0;
    id del = nullptr, name = nullptr;
    SEL stop = nullptr;
    void* ctx = nullptr;
    float t0 = 0, d0 = 0;
};
static thread_local std::vector<Anim> anims;
static void animSet() {
    if (!anims.empty()) {
        animTime = (float)anims.back().t;
        animDelay = (float)anims.back().d;
    }
}
static void animCommit() {
    if (anims.empty()) return;
    Anim a = anims.back();
    anims.pop_back();
    animTime = a.t0;
    animDelay = a.d0;
    later(a.t + a.d, [a] {
        if (a.del && a.stop) ((void (*)(id, SEL, id, id, void*))hsa_lookup(a.del, a.stop))(a.del, a.stop, a.name, num(0, true, 1), a.ctx);
        release(a.del);
        release(a.name);
    });
}
static void animate(double dt, double delay, id b, id done) {
    animTime = (float)dt;
    animDelay = (float)delay;
    runBlock(b);
    animTime = animDelay = 0;
    if (done) {
        id c = blockCopy(done);
        later(dt + delay, [c] { ((void (*)(id, int))blockFn(c))(c, 1); });
    }
}
void setupViews() {
    lockp = new std::recursive_mutex;
    const char* U = "UIView";
    for (auto p : std::initializer_list<std::pair<const char*, const char*>>{{"UIImageView", "UIView"}, {"MovieView", "UIView"},
             {"UIScrollView", "UIView"}, {"UITableView", "UIScrollView"}, {"UITableViewCell", "UIView"}, {"UITextField", "UIControl"},
             {"UIAlertView", "UIView"}, {"UIActivityIndicatorView", "UIView"}, {"UIProgressView", "UIView"}})
        hostClass(p.first, p.second);
    for (auto c : {"UIImage", "UIFont", "UIColor", "NSTimer"}) hostClass(c);
    NOP("UIViewController", "setWantsFullScreenLayout:");
    D(U, "init", [](id o, SEL) -> id {
        R4* r = new R4{0, 0, 0, 0};
        st(o)->p = r;
        return o;
    });
    D(U, "initWithFrame:", [](id o, SEL, R4 r) -> id {
        st(o)->p = new R4(r);
        return o;
    });
    D(U, "setFrame:", [](id o, SEL, R4 r) { setF(o, r); });
    D(U, "setBounds:", [](id o, SEL, R4 r) {
        CGFloat* f = uiRect(o);
        setF(o, {f[0] + (f[2] - r.w) / 2, f[1] + (f[3] - r.h) / 2, r.w, r.h});
    });
    D(U, "bounds", [](id o, SEL) -> R4 {
        CGFloat* f = uiRect(o);
        return {0, 0, f[2], f[3]};
    });
    D(U, "frame", [](id o, SEL) -> R4 { return *(R4*)uiRect(o); });
    D(U, "center", [](id o, SEL) -> P2 {
        CGFloat* f = uiRect(o);
        return {f[0] + f[2] / 2, f[1] + f[3] / 2};
    });
    D(U, "setCenter:", [](id o, SEL, P2 c) {
        CGFloat* f = uiRect(o);
        setF(o, {c.x - f[2] / 2, c.y - f[3] / 2, f[2], f[3]});
    });
    D(U, "addSubview:", [](id o, SEL, id v) { insert(o, v, -1); });
    D(U, "insertSubview:atIndex:", [](id o, SEL, id v, long i) { insert(o, v, (int)i); });
    D(U, "insertSubview:belowSubview:", [](id o, SEL, id v, id b) { insert(o, v, indexOf(o, b)); });
    D(U, "insertSubview:aboveSubview:", [](id o, SEL, id v, id b) {
        int i = indexOf(o, b);
        insert(o, v, i < 0 ? -1 : i + 1);
    });
    D(U, "removeFromSuperview", [](id o, SEL) { detach(o); });
    D(U, "superview", [](id o, SEL) -> id { return superOf(o); });
    D(U, "subviews", [](id o, SEL) -> id { return autorelease(arrayOf(st(o)->arr)); });
    D(U, "bringSubviewToFront:", [](id o, SEL, id v) {
        auto& a = st(o)->arr;
        int i = indexOf(o, v);
        if (i >= 0) {
            a.erase(a.begin() + i);
            a.push_back(v);
            cmd(FRONT, uid(v));
        }
    });
    D(U, "setHidden:", [](id o, SEL, int h) {
        st(o)->isInt = h & 255;
        cmd(HIDDEN, uid(o), h & 255);
    });
    D(U, "isHidden", [](id o, SEL) -> uptr { return st(o)->isInt; });
    D(U, "setAlpha:", [](id o, SEL, CGFloat a) {
        st(o)->num = a - 1;
        cmd(ALPHA, uid(o), a, animTime, animDelay);
    });
    D(U, "alpha", [](id o, SEL) -> CGFloat { return (CGFloat)st(o)->num + 1; });
    D(U, "setBackgroundColor:", [](id o, SEL, id c) {
        if (kind(o) != 2) col(BACK, o, c);
    });
    D(U, "setContentMode:", [](id o, SEL, int m) { cmd(MODE, uid(o), m); });
    D(U, "setTag:", [](id o, SEL, long t) { st(o)->prop["tag"] = num(0, true, t); });
    D(U, "tag", [](id o, SEL) -> long {
        id t = st(o)->prop["tag"];
        return t ? (long)st(t)->inum : 0;
    });
    D(U, "sizeThatFits:", [](id o, SEL, Sz s) -> Sz { return fits(o, s.w); });
    D(U, "sizeToFit", [](id o, SEL) {
        Sz s = fits(o, 0);
        CGFloat* f = uiRect(o);
        setF(o, {f[0], f[1], s.w, s.h});
    });
    D(U, "dealloc", [](id o, SEL s) {
        for (id v : std::vector<id>(st(o)->arr)) detach(v);
        st(o)->arr.clear();
        int n = (int)st(o)->inum;
        if (n) {
            cmd(FREE, n);
            Lk l;
            byId.erase(n);
            actions.erase(o);
        }
        delete (R4*)st(o)->p;
        st(o)->p = nullptr;
        void* up[2] = {o, hostClass("UIView")};
        ((void (*)(id, SEL))hsa_lookup_super(up, s))(o, s);
    });
    struct T6 {
        CGFloat a, b, c, d, x, y;
    };
    D(U, "setTransform:", [](id o, SEL, T6 t) { cmd(TURN, uid(o), atan2f((float)t.b, (float)t.a) * 57.29578f, hypotf((float)t.a, (float)t.b)); });
    for (auto s : {"setClipsToBounds:", "setNeedsLayout", "layoutSubviews",
             "endEditing:", "setClearsContextBeforeDrawing:", "setAccessibilityLabel:", "setExclusiveTouch:", "setTintColor:"})
        NOP(U, s);
    D(U, "+beginAnimations:context:", [](id, SEL, id n, void* c) {
        Anim a;
        a.name = retain(n);
        a.ctx = c;
        a.t0 = animTime;
        a.d0 = animDelay;
        anims.push_back(a);
        animSet();
    });
    D(U, "+setAnimationDuration:", [](id, SEL, double t) {
        if (!anims.empty()) anims.back().t = t;
        animSet();
    });
    D(U, "+setAnimationDelay:", [](id, SEL, double t) {
        if (!anims.empty()) anims.back().d = t;
        animSet();
    });
    D(U, "+setAnimationDelegate:", [](id, SEL, id d) {
        if (!anims.empty()) {
            retain(d);
            release(anims.back().del);
            anims.back().del = d;
        }
    });
    D(U, "+setAnimationDidStopSelector:", [](id, SEL, SEL s) {
        if (!anims.empty()) anims.back().stop = s;
    });
    D(U, "+commitAnimations", [](id, SEL) { animCommit(); });
    for (auto s : {"+setAnimationBeginsFromCurrentState:", "+setAnimationCurve:", "+setAnimationWillStartSelector:"}) NOP(U, s);
    D("UIImage", "stretchableImageWithLeftCapWidth:topCapHeight:", [](id o, SEL, int, int) -> id { return o; });
    D(U, "+animateWithDuration:delay:options:animations:completion:", [](id, SEL, double t, double d, unsigned, id b, id c) { animate(t, d, b, c); });
    D(U, "+animateWithDuration:animations:completion:", [](id, SEL, double t, id b, id c) { animate(t, 0, b, c); });
    D(U, "+animateWithDuration:animations:", [](id, SEL, double t, id b) { animate(t, 0, b, nullptr); });
    D("UIImage", "+imageNamed:", [](id, SEL, id n) -> id { return picture(named(cstr(n))); });
    for (auto s : {"+imageWithContentsOfFile:"}) D("UIImage", s, [](id, SEL, id p) -> id { return p ? picture(cstr(p)) : nullptr; });
    D("UIImage", "initWithContentsOfFile:", [](id, SEL, id p) -> id { return p ? retain(picture(cstr(p))) : nullptr; });
    D("UIImage", "size", [](id o, SEL) -> Sz { return st(o)->p ? *(Sz*)st(o)->p : Sz{0, 0}; });
    auto setPic = [](id o, SEL, id p) {
        st(o)->prop["picture"] = retain(p);
        std::string s = p ? st(p)->s : "";
        cmd(PICTURE, uid(o), 0, 0, 0, 0, p ? &s : nullptr);
    };
    D("UIImageView", "setImage:", setPic);
    D("UIImageView", "image", [](id o, SEL) -> id { return st(o)->prop["picture"]; });
    D("UIImageView", "initWithImage:", [](id o, SEL, id p) -> id {
        Sz z = p && st(p)->p ? *(Sz*)st(p)->p : Sz{0, 0};
        st(o)->p = new R4{0, 0, z.w, z.h};
        msg<void>(o, "setImage:", p);
        return o;
    });
    NOP("UIImageView", "stopAnimating");
    NOP("UIImageView", "startAnimating");
    const char* B = "UIButton";
    D(B, "+buttonWithType:", [](id c, SEL, uptr) -> id {
        id b = msg(msg(c, "alloc"), "init");
        return autorelease(b);
    });
    for (auto s : {"setBackgroundImage:forState:", "setImage:forState:"})
        D(B, s, [](id o, SEL, id p, uptr state) {
            std::string s = p ? st(p)->s : "";
            if (state == 0) st(o)->prop["picture"] = retain(p);
            if (state < 2) cmd(state ? PICTURE_LIT : PICTURE, uid(o), 0, 0, 0, 0, p ? &s : nullptr);
        });
    D(B, "setTitle:forState:", [](id o, SEL, id t, uptr state) {
        if (state) return;
        st(o)->prop["text"] = str(cstr(t));
        std::string s = cstr(t);
        cmd(TEXT, uid(o), 0, 0, 0, 0, &s);
    });
    D(B, "titleForState:", [](id o, SEL, uptr) -> id { return st(o)->prop["text"]; });
    D(B, "setTitleColor:forState:", [](id o, SEL, id c, uptr state) {
        if (state == 0) col(COLOR, o, c);
        else if (state & 2) col(COLOR_OFF, o, c);
        else if (state & 1) col(COLOR_LIT, o, c);
    });
    D(B, "titleLabel", [](id o, SEL) -> id { return o; });
    D(B, "imageView", [](id, SEL) -> id { return nullptr; });
    NOP(B, "setTitleShadowColor:forState:");
    const char* C = "UIControl";
    D(C, "addTarget:action:forControlEvents:", [](id o, SEL, id t, SEL s, uint32_t ev) {
        uid(o);
        Lk l;
        actions[o].push_back({t, s, ev});
    });
    D(C, "sendActionsForControlEvents:", [](id o, SEL, uint32_t ev) { fire(o, ev); });
    D(C, "setEnabled:", [](id o, SEL, int e) {
        st(o)->prop["off"] = e & 255 ? nullptr : o;
        cmd(ENABLED, uid(o), e & 255);
    });
    D(C, "isEnabled", [](id o, SEL) -> uptr { return !st(o)->prop["off"]; });
    D(C, "setHighlighted:", [](id o, SEL, int e) {
        st(o)->prop["lit"] = e & 255 ? o : nullptr;
        cmd(LIGHT, uid(o), e & 255);
    });
    D(C, "isHighlighted", [](id o, SEL) -> uptr { return st(o)->prop["lit"] != nullptr; });
    for (const char* L : {"UILabel", "UIButton", "UITextField", "UITextView"}) {
        D(L, "setText:", [](id o, SEL, id t) {
            std::string s = cstr(t);
            if (st(o)->prop["text"] && s == textOf(o)) return;
            st(o)->prop["text"] = str(s);
            cmd(TEXT, uid(o), 0, 0, 0, 0, &s);
        });
        D(L, "text", [](id o, SEL) -> id { return st(o)->prop["text"]; });
        D(L, "setFont:", [](id o, SEL, id f) { setFont(o, f); });
        D(L, "font", [](id o, SEL) -> id { return st(o)->prop["font"]; });
        D(L, "setTextColor:", [](id o, SEL, id c) { col(COLOR, o, c); });
        D(L, "setTextAlignment:", [](id o, SEL, int a) { cmd(ALIGN, uid(o), a); });
        D(L, "setNumberOfLines:", [](id o, SEL, int n) { cmd(LINES, uid(o), n); });
        for (auto s : {"setLineBreakMode:", "setAdjustsFontSizeToFitWidth:", "setMinimumFontSize:", "setHighlightedTextColor:", "setShadowColor:",
                 "setShadowOffset:"})
            NOP(L, s);
    }
    auto font = [](id, SEL, id n, CGFloat s) -> id {
        id f = newObj("UIFont");
        st(f)->s = "";
        st(f)->num = s;
        return autorelease(f);
    };
    D("UIFont", "+fontWithName:size:", font);
    for (auto s : {"+systemFontOfSize:", "+boldSystemFontOfSize:"})
        D("UIFont", s, [](id, SEL, CGFloat s) -> id {
            id f = newObj("UIFont");
            st(f)->s = "";
            st(f)->num = s;
            return autorelease(f);
        });
    D("UIFont", "pointSize", [](id o, SEL) -> CGFloat { return (CGFloat)st(o)->num; });
    D("NSString", "sizeWithFont:constrainedToSize:lineBreakMode:", [](id o, SEL, id f, Sz s, int) -> Sz { return measure(cstr(o), f, s.w); });
    D("NSString", "sizeWithFont:", [](id o, SEL, id f) -> Sz { return measure(cstr(o), f, 0); });
    D("UIColor", "+colorWithRed:green:blue:alpha:", [](id, SEL, CGFloat r, CGFloat g, CGFloat b, CGFloat a) -> id { return colour(r, g, b, a); });
    D("UIColor", "initWithRed:green:blue:alpha:", [](id o, SEL, CGFloat r, CGFloat g, CGFloat b, CGFloat a) -> id {
        st(o)->p = new R4{r, g, b, a};
        return o;
    });
    D("UIColor", "+colorWithWhite:alpha:", [](id, SEL, CGFloat w, CGFloat a) -> id { return colour(w, w, w, a); });
    D("UIColor", "+clearColor", [](id, SEL) -> id { return colour(0, 0, 0, 0); });
    D("UIColor", "+blackColor", [](id, SEL) -> id { return colour(0, 0, 0, 1); });
    D("UIColor", "+whiteColor", [](id, SEL) -> id { return colour(1, 1, 1, 1); });
    D("UIColor", "+redColor", [](id, SEL) -> id { return colour(1, 0, 0, 1); });
    D("UIColor", "+darkTextColor", [](id, SEL) -> id { return colour(0, 0, 0, 1); });
    D("UIColor", "CGColor", [](id o, SEL) -> id { return o; });
    D("UIWindow", "makeKeyAndVisible", [](id o, SEL) {
        extern id theWindow;
        theWindow = o;
        cmd(ADD, uid(o), 0, -1);
    });
    // films
    const char* M = "MPMoviePlayerController";
    D(M, "initWithContentURL:", [](id o, SEL, id u) -> id {
        id v = newObj("MovieView");
        st(v)->p = new R4{0, 0, g_w / pointScale(), g_h / pointScale()};
        st(o)->prop["view"] = v;
        st(v)->prop["player"] = o;
        std::string p = cstr(u);
        LOG("film %s", p.c_str());
        cmd(OPEN, uid(v), 0, 0, 0, 0, &p);
        return o;
    });
    D(M, "view", [](id o, SEL) -> id { return st(o)->prop["view"]; });
    D(M, "play", [](id o, SEL) {
        st(o)->isInt = true;
        cmd(PLAY, uid(st(o)->prop["view"]));
    });
    D(M, "pause", [](id o, SEL) {
        st(o)->isInt = false;
        cmd(PAUSE, uid(st(o)->prop["view"]));
    });
    D(M, "stop", [](id o, SEL) {
        st(o)->isInt = false;
        cmd(STOP, uid(st(o)->prop["view"]));
    });
    D(M, "setRepeatMode:", [](id o, SEL, int m) { cmd(LOOP, uid(st(o)->prop["view"]), m == 1); });
    D(M, "loadState", [](id, SEL) -> long { return 3; });
    D(M, "playbackState", [](id o, SEL) -> long { return st(o)->isInt ? 1 : 0; });
    D(M, "isPreparedToPlay", [](id, SEL) -> uptr { return 1; });
    for (auto s : {"prepareToPlay",
             "setMovieSourceType:", "setControlStyle:", "setFullscreen:", "setFullscreen:animated:", "setScalingMode:", "setShouldAutoplay:", "setUseApplicationAudioSession:", "setAllowsAirPlay:"})
        NOP(M, s);
    D(M, "dealloc", [](id o, SEL s) {
        id v = st(o)->prop["view"];
        if (v) {
            cmd(STOP, uid(v));
            st(v)->prop.erase("player");
            detach(v);
            release(v);
        }
        void* up[2] = {o, classNamed("MPMoviePlayerController")};
        ((void (*)(id, SEL))hsa_lookup_super(up, s))(o, s);
    });
    // music: one MediaPlayer in Java for each player, inum = its number
    static std::atomic<int> players{0};
    static const auto music = [](id o, int op, float v = 0, const std::string* s = nullptr) {
        JNIEnv* e = javaEnv();
        if (!e || !st(o)->inum) return;
        jstring t = s ? js(e, *s) : nullptr;
        e->CallStaticVoidMethod(ui, mMusic, op, (jint)st(o)->inum, v, t);
        if (t) e->DeleteLocalRef(t);
        if (e->ExceptionCheck()) e->ExceptionClear();
    };
    enum { M_OPEN, M_PLAY, M_PAUSE, M_STOP, M_VOLUME, M_LOOP, M_FREE };
    const char* P = "AVAudioPlayer";
    D(P, "initWithContentsOfURL:error:", [](id o, SEL, id u, id* e) -> id {
        std::string p = cstr(u);
        LOG("music %s", p.c_str());
        if (e) *e = nullptr;
        st(o)->inum = ++players;
        music(o, M_OPEN, 0, &p);
        return o;
    });
    D(P, "play", [](id o, SEL) -> uptr {
        st(o)->isInt = true;
        music(o, M_PLAY);
        return 1;
    });
    D(P, "pause", [](id o, SEL) {
        st(o)->isInt = false;
        music(o, M_PAUSE);
    });
    D(P, "stop", [](id o, SEL) {
        st(o)->isInt = false;
        music(o, M_STOP);
    });
    D(P, "isPlaying", [](id o, SEL) -> uptr { return st(o)->isInt; });
    D(P, "prepareToPlay", [](id, SEL) -> uptr { return 1; });
    D(P, "setVolume:", [](id o, SEL, float v) {
        st(o)->num = v;
        music(o, M_VOLUME, v);
    });
    D(P, "volume", [](id o, SEL) -> float { return (float)st(o)->num; });
    D(P, "setNumberOfLoops:", [](id o, SEL, int n) { music(o, M_LOOP, n != 0); });
    NOP(P, "setDelegate:");
    D(P, "dealloc", [](id o, SEL s) {
        music(o, M_FREE);
        void* up[2] = {o, classNamed("AVAudioPlayer")};
        ((void (*)(id, SEL))hsa_lookup_super(up, s))(o, s);
    });
    D("AVAudioSession", "+sharedInstance", [](id, SEL) -> id {
        static id s = newObj("AVAudioSession");
        return s;
    });
    for (auto s : {"setActive:error:", "setCategory:error:"}) D("AVAudioSession", s, [](id, SEL) -> uptr { return 1; });
    NOP("AVAudioSession", "setDelegate:");
    // the wheel that turns while something is loading
    D("UIActivityIndicatorView", "initWithActivityIndicatorStyle:", [](id o, SEL, int style) -> id {
        CGFloat z = style == 0 ? 37 : 20;
        st(o)->p = new R4{0, 0, z, z};
        return o;
    });
    // questions of the game: they are logged and answered with their first button (the one that cancels)
    const char* Q = "UIAlertView";
    D(Q, "initWithTitle:message:delegate:cancelButtonTitle:otherButtonTitles:", [](id o, SEL, id t, id m, id d, id c, id) -> id {
        st(o)->s = describe(t) + ": " + describe(m) + " [" + describe(c) + "]";
        st(o)->p = nullptr;
        st(o)->prop["delegate"] = d;
        st(o)->inum = 0;
        st(o)->prop["count"] = num(0, true, 1);
        return o;
    });
    D(Q, "addButtonWithTitle:", [](id o, SEL, id t) -> long {
        id c = st(o)->prop["count"];
        st(o)->s += " [" + describe(t) + "]";
        return (long)st(c)->inum++;
    });
    D(Q, "show", [](id o, SEL) {
        LOG("alert %s", st(o)->s.c_str());
        id d = st(o)->prop["delegate"];
        if (!d || !responds(classOf(d), "alertView:clickedButtonAtIndex:")) return;
        retain(o);
        later(0.1, [=] {
            msg<void>(d, "alertView:clickedButtonAtIndex:", o, 0l);
            release(o);
        });
    });
    // threads and timers
    D("NSThread", "+detachNewThreadSelector:toTarget:withObject:", [](id, SEL, SEL s, id t, id a) { detachThread(s, t, a); });
    D("NSThread", "+isMainThread", [](id, SEL) -> uptr {
        extern pthread_t g_mainThread;
        return pthread_equal(pthread_self(), g_mainThread);
    });
    D("NSObject", "performSelectorInBackground:withObject:", [](id o, SEL, SEL s, id a) { detachThread(s, o, a); });
    D("NSObject", "performSelector:withObject:afterDelay:", [](id o, SEL, SEL s, id a, double d) {
        retain(o);
        retain(a);
        later(d, [=] {
            ((void (*)(id, SEL, id))hsa_lookup(o, s))(o, s, a);
            release(a);
            release(o);
        });
    });
    D("NSTimer", "+scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", [](id, SEL, double dt, id t, SEL s, id, int rep) -> id {
        id x = newObj("NSTimer");
        timer(x, dt, t, s, rep & 255);
        return autorelease(x);
    });
    D("NSTimer", "fire", [](id, SEL) {});
    D("NSTimer", "invalidate", [](id o, SEL) { st(o)->isInt = true; });
    D("NSTimer", "isValid", [](id o, SEL) -> uptr { return !st(o)->isInt; });
    addSyms({{"_AudioServicesCreateSystemSoundID", A([](id u, uint32_t* o) -> int {
                  sounds.push_back(cstr(u));
                  *o = sounds.size();
                  sound(*o, false);
                  return 0;
              })},
        {"_AudioServicesPlaySystemSound", A([](uint32_t n) { sound(n, true); })}, {"_AudioServicesDisposeSystemSoundID", F(hsa_ret0)},
        {"_AudioServicesAddSystemSoundCompletion", F(hsa_ret0)}});
}
// Advertising, statistics, the shop and Game Center of 2012: the classes of the game stay, but nobody is asked to do anything.
void silenceServices() {
    static const std::pair<const char*, std::vector<const char*>> off[] = {{"IPhoneHome", {"+shouldPhoneHome", "+queueRequest"}},
        {"IPhoneStoreKitManager", {"requestProductData:", "purchaseProduct:", "purchaseProductWithObject:", "cacheProductData"}},
        {"Facebook", {"authorize:delegate:", "requestWithParams:andDelegate:", "dialog:andParams:andDelegate:"}},
        {"FBRequest", {"connect"}}, {"IPhoneAppDelegate", {"openReferralURL:"}}};
    for (auto& c : off)
        for (auto s : c.second)
            if (classNamed(c.first)) NOP(c.first, s);
    silenceAll("Flurry");
    silenceAll("Apsalar");
}
