// Controller. In a fight the buttons call the game's own functions (the ones its key bindings name), so nothing waits for a drawn finger movement.
// Everywhere else a ring jumps between the things that can be tapped: menu buttons, zones of the picture and the blue circles in the world.
#include "reflect.h"
#include <math.h>
#include <stdio.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
void touchEvent(int id, int phase, float x, float y);
double nowSec();
// ---- variables by name
uint32_t* findProp(Obj type, const char* name) {
    static std::map<std::pair<Obj, std::string>, uint32_t*> known;
    auto k = std::make_pair(type, std::string(name));
    auto it = known.find(k);
    if (it != known.end()) return it->second;
    wchar_t w[64];
    size_t n = 0;
    for (; name[n] && n < 63; n++) w[n] = name[n];
    w[n] = 0;
    uint32_t* p = ((uint32_t * (*)(Obj, const wchar_t*))image(ADDR(0x46e981, 0x100074500)))(type, w); // FindField<UProperty>
    known[k] = p;
    return p;
}
// Address of "Name" or "Struct.Name"
static char* at(Obj o, const char* path, uint32_t** prop = nullptr) {
    if (!o) return nullptr;
    Obj type = typeOf(o);
    char* a = (char*)o;
    for (std::string s = path; s.size();) {
        size_t d = s.find('.');
        uint32_t* p = findProp(type, s.substr(0, d).c_str());
        if (!p) return nullptr;
        a += placeOf(p);
        type = structOf(p);
        if (prop) *prop = p;
        s = d == s.npos ? "" : s.substr(d + 1);
    }
    return a;
}
template <class T> static T get(Obj o, const char* path, T none = T()) {
    char* a = at(o, path);
    return a ? *(T*)a : none;
}
static bool flag(Obj o, const char* path) {
    uint32_t* p = nullptr;
    char* a = at(o, path, &p);
    return a && *(uint32_t*)a & bitOf(p);
}
static void setFlag(Obj o, const char* path, bool on) {
    uint32_t* p = nullptr;
    char* a = at(o, path, &p);
    if (a) *(uint32_t*)a = on ? *(uint32_t*)a | bitOf(p) : *(uint32_t*)a & ~bitOf(p);
}
static std::string text(Obj o, const char* path) {
    Array a = get<Array>(o, path, Array{nullptr, 0, 0});
    return a.num > 0 ? narrow((wchar_t*)a.data, 200) : "";
}
static bool isA(Obj o, const char* cls) {
    static std::map<std::pair<Obj, std::string>, bool> known;
    if (!o) return false;
    auto k = std::make_pair(typeOf(o), std::string(cls));
    auto it = known.find(k);
    if (it != known.end()) return it->second;
    bool r = false;
    for (Obj c = typeOf(o); c && !r; c = superOf(c)) r = objectName(c) == cls;
    return known[k] = r;
}
Obj player() { return firstPlayer(); }
bool playerExec(const char* command) {
    Obj p = player();
    if (!p) return false;
    wchar_t w[128];
    size_t n = 0;
    for (; command[n] && n < 127; n++) w[n] = command[n];
    w[n] = 0;
    void* log = *(void**)image(ADDR(0x947490, 0x100bb3938)); // GLog
    return ((int (*)(Obj, const wchar_t*, void*))methodsOf(p)[75])(p, w, log);
}
// ---- what can be tapped
struct Target {
    float x, y, w, h; // pixels of the window
    std::string tag;
    Obj o;
    bool area = false;   // a large surface behind other things: the back button reaches it, the ring does not
    bool advert = false; // for other products, their shop pages are gone: only in the way
    // a row of a list
    Obj list = nullptr;
    int row = 0;
    float at = 0, size = 0; // along the list, in its own units
    bool shown = true;      // inside the frame of the list
    float lo = 0, hi = 0;   // a slider: the ends of its track
};
enum { M_NONE, M_PAUSE, M_CINEMA, M_FIGHT, M_RECOVER, M_MAGIC, M_HIDDEN, M_HIDDEN2, M_BOSS, M_PATH, M_CLASH, M_GESTURE };
static Obj pc, hud, input;
static int mode;
static std::vector<Target> targets;
static bool menuOpen;
static Obj menuScene;
static float viewX = 1, viewY = 1; // canvas -> window
static Obj itemPart(Obj item, const char* tag) { // tag nullptr: the first one that takes touches
    Array m = get<Array>(item, "MenuObjects", Array{nullptr, 0, 0});
    for (int i = 0; i < m.num; i++) {
        Obj o = ((Obj*)m.data)[i];
        if (o && flag(o, "bIsActive") && (!tag || text(o, "Tag") == tag)) return o;
    }
    return nullptr;
}
static void rows(const Target& l) {
    Array a = get<Array>(l.o, "Items", Array{nullptr, 0, 0});
    bool v = flag(l.o, "bIsVerticalList");
    int first = std::max(0, get<int>(l.o, "SelectedItem.Index"));
    float p = get<float>(l.o, "SelectedOffset") + get<float>(l.o, "SelectedItem.Offset"), length = v ? l.h : l.w;
    auto size = [&](int i) { return flag(((Obj*)a.data)[i], "bIsVisible") ? get<int>(((Obj*)a.data)[i], v ? "Height" : "Width") : 0; };
    for (int i = 0; i < first && i < a.num; i++) p -= size(i);
    for (int i = 0; i < a.num; p += size(i++)) {
        Obj o = ((Obj*)a.data)[i];
        float s = size(i);
        if (s <= 0 || p < -length || p > 2 * length) continue;
        Target t{v ? l.x : l.x + p, v ? l.y + p : l.y, v ? l.w : s, v ? s : l.h, "row", o};
        t.list = l.o, t.row = i, t.at = p, t.size = s;
        t.shown = p + s * 0.6f > 0 && p + s * 0.6f < length;
        if (isA(o, "SwordOptionListItem")) {
            Obj k = itemPart(o, "Thumb"), track = k ? itemPart(o, "Track") : nullptr;
            if (track) t.lo = t.x + get<float>(track, "Left"), t.hi = t.lo + get<float>(track, "Width");
            if (!k) k = itemPart(o, nullptr);
            if (!k) continue;
            t.x += get<float>(k, "Left"), t.y += get<float>(k, "Top"), t.w = get<float>(k, "Width"), t.h = get<float>(k, "Height");
        }
        targets.push_back(t);
    }
}
static void menuTargets(Obj scene) {
    float sx = get<float>(scene, "Left"), sy = get<float>(scene, "Top");
    Array a = get<Array>(scene, "MenuObjects", Array{nullptr, 0, 0});
    for (int i = 0; i < a.num; i++) {
        Obj o = ((Obj*)a.data)[i];
        if (!o || flag(o, "bIsHidden") || !flag(o, "bIsActive")) continue;
        Target t{sx, sy, get<float>(o, "Width"), get<float>(o, "Height"), text(o, "Tag"), o};
        int n = 0;
        for (Obj r = o; r && n < 8; r = get<Obj>(r, "RelativeTo"), n++) t.x += get<float>(r, "Left"), t.y += get<float>(r, "Top");
        t.advert = t.tag.find("Upsell") != std::string::npos;
        // lists: their rows instead, the zones that scroll them are not needed then
        bool list = isA(o, "MobileMenuList") && !isA(o, "SwordCreditsList");
        t.area = list || !t.tag.compare(0, 6, "Scroll");
        targets.push_back(t);
        if (list) rows(t);
    }
}
// ---- treasures and potions lie in the world, the game finds them by a ray from the finger
struct Found {
    int index;
    Obj o;
};
static std::vector<Found> treasures;
enum { OTHER, TREASURE, OPTIONS, PAUSE };
static int kind(Obj c) {
    static std::unordered_map<Obj, int> known;
    auto it = known.find(c);
    if (it != known.end()) return it->second;
    int r = OTHER;
    for (Obj k = c; k && !r; k = superOf(k)) {
        std::string n = objectName(k);
        r = n == "SwordTouchRewardActor" ? TREASURE : n == "SwordUserOptionsList" ? OPTIONS : n == "SwordPauseMenuScene" ? PAUSE : OTHER;
    }
    return known[c] = r;
}
// The game advertises its successors and books and asks for a rating. The shop pages are gone, so the entries are switched off with the game's own
// switches (also in the defaults a new menu is made from), and the questions count as answered.
static void noAdverts(Obj o, int k) {
    if (k == OPTIONS)
        for (const char* n : {"bShowIB2", "bShowIB3", "bShowIBA", "bShowIBR"}) setFlag(o, n, false);
    else
        for (const char* n : {"bShowIB2Upsell", "bShowIB3Upsell", "bShowBookUpsell"}) setFlag(o, n, false);
}
static void noQuestions(Obj pawn) {
    static const struct {
        const char* n;
        int v;
    } done[] = {{"HasRatedGame", 4}, {"HasCheckedIB2", 1}, {"HasCheckBook", 1}, {"HasCheckedIB3", 1}};
    for (auto& d : done) {
        int* a = (int*)at(pawn, d.n);
        if (a && *a < d.v) *a = d.v;
    }
}
// looks through a part of all objects in each picture, a round takes about half a second
static Array allObjects() { return *(Array*)image(ADDR(0x9f4e78, 0x100cb29a8)); } // UObject::GObjObjects
static void lookAround() {
    Array all = allObjects();
    static int next = 0;
    static std::vector<Found> fresh;
    int part = std::max(1000, all.num / 16);
    for (int i = 0; i < part; i++, next++) {
        if (next >= all.num) {
            next = 0;
            treasures.swap(fresh);
            fresh.clear();
            return;
        }
        Obj o = ((Obj*)all.data)[next];
        int k = o && typeOf(o) ? kind(typeOf(o)) : OTHER;
        if (k == TREASURE) fresh.push_back({next, o});
        else if (k) noAdverts(o, k);
    }
}
static void treasureTargets() {
    float* view = (float*)at(get<Obj>(pc, "PlayerCamera"), "CameraCache.POV"); // location, rotation, field of view across the picture
    if (!view || view[6] < 1) return;
    int* turn = (int*)view + 3;
    const float U = 3.14159265f / 32768;
    float sp = sinf(turn[0] * U), cp = cosf(turn[0] * U), sy = sinf(turn[1] * U), cy = cosf(turn[1] * U), sr = sinf(turn[2] * U), cr = cosf(turn[2] * U);
    float ax[3][3] = {{cp * cy, cp * sy, sp}, {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp}, {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
    float scale = g_w / 2.f / tanf(view[6] * 0.00872665f);
    Array all = allObjects();
    for (Found& f : treasures) {
        if (f.index >= all.num || ((Obj*)all.data)[f.index] != f.o || flagsOf(f.o) & 0x402) continue; // gone or going
        if (!flag(f.o, "bEnableMobileTouch") || flag(f.o, "bHidden") || !get<Obj>(f.o, "WorldInfo")) continue;
        float* b = (float*)at(get<Obj>(f.o, "CollisionComponent"), "Bounds"); // middle, half size, radius
        if (!b) continue;
        float d[3] = {b[0] - view[0], b[1] - view[1], b[2] - view[2]}, v[3];
        for (int i = 0; i < 3; i++) v[i] = d[0] * ax[i][0] + d[1] * ax[i][1] + d[2] * ax[i][2];
        if (v[0] < 10) continue;
        // only what the player sees, the game asks for the same
        if (get<float>(get<Obj>(f.o, "WorldInfo"), "TimeSeconds") - get<float>(f.o, "LastRenderTime") > 0.15f) continue;
        float r = b[6] * scale / v[0], x = g_w / 2.f + v[1] * scale / v[0], y = g_h / 2.f - v[2] * scale / v[0];
        targets.push_back(Target{(x - r) / viewX, (y - r) / viewY, 2 * r / viewX, 2 * r / viewY, "treasure", f.o});
    }
}
static void collect() {
    targets.clear();
    menuOpen = false;
    Array s = get<Array>(input, "MobileMenuStack", Array{nullptr, 0, 0});
    for (int i = 0; i < s.num && !menuOpen; i++) {
        Obj scene = ((Obj*)s.data)[i];
        if (!scene || flag(scene, "bSceneDoesNotRequireInput")) continue;
        size_t had = targets.size();
        menuTargets(scene);
        // the signs of the enemy's elements take touches too, but nothing follows
        if (isA(scene, "SwordBossInfoPopupScene"))
            for (size_t k = targets.size(); k-- > had;)
                if (targets[k].tag != "HealBttn") targets.erase(targets.begin() + k);
        // hints, health and gold and what is known about the enemy lie over the picture, at most with the potion that heals: the game goes on below
        bool over = targets.size() > had || isA(scene, "SwordRewardsScene") || isA(scene, "SwordBossInfoPopupScene") || (isA(scene, "SwordPopupScene") && !flag(scene, "bSwollowInput"));
        for (size_t k = had; k < targets.size(); k++) over &= targets[k].tag == "HealBttn";
        if (over) {
            if (mode == M_FIGHT || mode == M_CINEMA) targets.resize(had);
            continue;
        }
        targets.erase(targets.begin(), targets.begin() + had);
        menuScene = scene;
        menuOpen = true;
    }
    if (!menuOpen) {
        Array p = get<Array>(hud, "PostRenderedActors", Array{nullptr, 0, 0});
        for (int i = 0; i < p.num; i++) {
            Obj o = ((Obj*)p.data)[i];
            if (!isA(o, "SwordMobileTouchActor")) continue;
            Target t{get<float>(o, "DrawPos.X"), get<float>(o, "DrawPos.Y"), get<float>(o, "DrawSize.X"), get<float>(o, "DrawSize.Y"), "world", o};
            if (t.w > 0) targets.push_back(t);
        }
        if (mode != M_FIGHT && mode != M_MAGIC && mode != M_CLASH) treasureTargets();
    }
    for (Target& t : targets) {
        t.x *= viewX, t.w *= viewX, t.y *= viewY, t.h *= viewY, t.lo *= viewX, t.hi *= viewX;
        t.area |= menuOpen && !t.list && targets.size() > 1 && t.w * t.h > g_w * g_h * 0.25f;
    }
}
// ---- tests: #menu shows all of this, #prop one variable
static std::mutex askLock;
static std::vector<std::string> asked;
void askGame(const std::string& s) {
    std::lock_guard<std::mutex> l(askLock);
    asked.push_back(s);
}
static bool watching;
// "#watch": every change of health and shield in a fight, with what the shield is doing
static void watch() {
    static int before[3];
    Obj p = get<Obj>(pc, "PlayerPawn");
    int n[3] = {get<int>(p, "Health"), get<int>(p, "CurrentShieldHealth"), get<int>(get<Obj>(p, "Enemy"), "Health")};
    if (!p || !memcmp(n, before, sizeof n)) return;
    memcpy(before, n, sizeof n);
    LOG("watch: health %d shield %d enemy %d, B %d blocking %d holding %d, mode %d", n[0], n[1], n[2], g_pad.b, flag(p, "bBlocking"),
        flag(p, "bHoldingDefense"), mode);
}
static float ringX, ringY; // pixels of the window
static bool moved;         // the ring was moved since this menu opened
// Runs a function that is written in script (native ones read their parameters in another way). parms: the parameters one after the other
static bool runScript(Obj o, const char* function, void* parms) {
    for (Obj c = o ? typeOf(o) : nullptr; c; c = superOf(c))
        for (Obj f = firstOf(c); f; f = nextOf(f))
            if (objectName(f) == function && className2(f) == "Function") {
                ((void (*)(Obj, Obj, void*, void*))methodsOf(o)[65])(o, f, parms, nullptr); // ProcessEvent
                return true;
            }
    return false;
}
// the places on the screen that the game listens to at the moment: MobileInputGroups[n] = { name, zones }
template <class T> static void zones(T f) {
    Array g = get<Array>(input, "MobileInputGroups", Array{nullptr, 0, 0});
    int n = get<int>(input, "CurrentMobileGroup");
    if (n < 0 || n >= g.num) return;
    Array z = ((Array*)g.data)[n * 2 + 1];
    for (int i = 0; i < z.num; i++)
        if (Obj o = ((Obj*)z.data)[i]) f(o);
}
static void answer(const std::string& q) {
    if (q == "#watch") {
        watching = true;
        return;
    }
    if (q == "#menu") {
        LOG("pad: mode %d, menu %d, picture %dx%d, view %.3f %.3f, hud %s size %.0fx%.0f canvas %dx%d", mode, menuOpen, g_w, g_h, viewX, viewY,
            className2(hud).c_str(), get<float>(hud, "SizeX"), get<float>(hud, "SizeY"), get<int>(get<Obj>(hud, "Canvas"), "SizeX"),
            get<int>(get<Obj>(hud, "Canvas"), "SizeY"));
        Array s = get<Array>(input, "MobileMenuStack", Array{nullptr, 0, 0});
        for (int i = 0; i < s.num; i++) {
            Obj scene = ((Obj*)s.data)[i];
            std::string line;
            for (Obj c = scene ? typeOf(scene) : nullptr; c; c = superOf(c)) line += objectName(c) + " ";
            LOG("pad: scene %s%.0f %.0f %.0f %.0f noinput %d swallow %d", line.c_str(), get<float>(scene, "Left"), get<float>(scene, "Top"),
                get<float>(scene, "Width"), get<float>(scene, "Height"), flag(scene, "bSceneDoesNotRequireInput"), flag(scene, "bSwollowInput"));
            Array a = get<Array>(scene, "MenuObjects", Array{nullptr, 0, 0});
            for (int k = 0; k < a.num; k++) {
                Obj o = ((Obj*)a.data)[k];
                LOG("pad:   %s '%s' %.0f %.0f %.0f %.0f hidden %d active %d", className2(o).c_str(), text(o, "Tag").c_str(), get<float>(o, "Left"),
                    get<float>(o, "Top"), get<float>(o, "Width"), get<float>(o, "Height"), flag(o, "bIsHidden"), flag(o, "bIsActive"));
            }
        }
        Array g = get<Array>(input, "MobileInputGroups", Array{nullptr, 0, 0});
        LOG("pad: input group %d of %d", get<int>(input, "CurrentMobileGroup"), g.num);
        zones([](Obj z) {
            LOG("pad:   zone %s %s %.0f %.0f %.0f %.0f visible %d state %d", objectName(z).c_str(), className2(z).c_str(), get<float>(z, "X"), get<float>(z, "Y"),
                get<float>(z, "SizeX"), get<float>(z, "SizeY"), !flag(z, "bIsInvisible"), (int)*(uint8_t*)(at(z, "State") ?: "\xff"));
        });
        for (Target& t : targets) LOG("pad: target %s '%s' %.0f %.0f %.0f %.0f", className2(t.o).c_str(), t.tag.c_str(), t.x, t.y, t.w, t.h);
        LOG("pad: ring at %.0f %.0f, moved %d", ringX, ringY, moved);
        return;
    }
    if (!q.compare(0, 5, "#set ")) { // "#set PlayerPawn>Enemy>Health 1": tests get on faster
        size_t e = q.rfind(' ');
        std::string way = q.substr(5, e - 5);
        Obj o = pc;
        for (size_t g; (g = way.find('>')) != way.npos; way = way.substr(g + 1)) o = get<Obj>(o, way.substr(0, g).c_str());
        uint32_t* p = nullptr;
        char* a = at(o, way.c_str(), &p);
        std::string type = p ? objectName(typeOf(p)) : "";
        if (type == "FloatProperty") *(float*)a = atof(q.c_str() + e);
        else if (type == "BoolProperty") setFlag(o, way.c_str(), atoi(q.c_str() + e));
        else if (type == "IntProperty") *(int*)a = atoi(q.c_str() + e);
        else if (type == "ByteProperty") *(uint8_t*)a = atoi(q.c_str() + e);
        LOG("set %s (%s)", q.c_str() + 5, type.c_str());
        return;
    }
    if (!q.compare(0, 6, "#call ")) { // "#call OnFoo" of the player controller, "#call PlayerPawn>Enemy>DoStabVulnerable 0 1 4" with whole numbers as parameters
        int none[64] = {}, c = 0;
        std::string way = q.substr(6);
        size_t e = way.find(' ');
        for (const char* p = e == way.npos ? "" : &way[e]; *p == ' ' && c < 60;) none[c++] = strtol(p, (char**)&p, 10);
        way = way.substr(0, e);
        Obj o = pc;
        for (size_t g; o && (g = way.find('>')) != way.npos; way = way.substr(g + 1)) o = get<Obj>(o, way.substr(0, g).c_str());
        LOG("call %s: %d", q.c_str() + 6, o && runScript(o, way.c_str(), none));
        return;
    }
    if (!q.compare(0, 6, "#goto ")) { // "#goto SeqAct_StartChoiceMode_41": saves as if the player stood there and loads that
        Array all = allObjects();
        for (int i = 0; i < all.num; i++) {
            Obj o = ((Obj*)all.data)[i];
            if (!o || !typeOf(o) || objectName(o) != q.substr(6) || className2(o) != "SeqAct_StartChoiceMode") continue;
            if (char* g = at(get<Obj>(pc, "PlayerPawn"), "GenerationCount"))
                if (!*(int*)g) *(int*)g = 1; // no ordinary fight belongs into the prologue, its rules would start the same film for ever
            uint32_t parms[64] = {nameOf(o), numberOf(o)}; // its name, no name, itself
            memcpy(parms + 4, &o, sizeof o);
            bool ok = runScript(pc, "SaveChoiceModePoint", parms);
            LOG("goto %s: %d %d", q.c_str() + 6, ok, playerExec("open Birthright_p"));
            return;
        }
        LOG("goto: no such place");
        return;
    }
    if (!q.compare(0, 8, "#player ")) {
        LOG("player command '%s': %d", q.c_str() + 8, playerExec(q.c_str() + 8));
        return;
    }
    uint32_t* p = nullptr;
    std::string n = q.substr(6);
    Obj o = !n.compare(0, 4, "hud.") ? hud : !n.compare(0, 6, "input.") ? input : pc;
    if (o == hud || o == input) n = n.substr(n.find('.') + 1);
    for (size_t g; (g = n.find('>')) != n.npos; n = n.substr(g + 1)) o = get<Obj>(o, n.substr(0, g).c_str());
    char* a = at(o, n.c_str(), &p);
    if (a) LOG("prop %s: %s at %lx: %x %g '%s'", q.c_str() + 6, className2(p).c_str(), (unsigned long)(uptr)a, *(uint32_t*)a, *(float*)a,
            className2(p) == "StrProperty" ? text(o, n.c_str()).c_str() : "");
    else LOG("prop %s: none", q.c_str() + 6);
}
// ---- the ring
std::atomic<double> g_ringAt; // when the game last looked at the controller
std::atomic<uint64_t> g_ring; // for gl.cpp: x, y, radius and brightness, 16 bits each, 0 = nothing to draw
static Obj chosen;
static bool ringOn;
static double ringSeen;
static const Target* target() {
    for (Target& t : targets)
        if (t.o == chosen) return &t;
    return nullptr;
}
static float midX(const Target& t) { return t.x + t.w / 2; }
static float midY(const Target& t) { return t.y + t.h / 2; }
static bool canDrink();
static bool visible(const Target& t) { return t.shown && !t.area && !t.advert && midX(t) > 0 && midY(t) > 0 && midX(t) < g_w && midY(t) < g_h; }
static void choose(const Target* t) {
    chosen = t ? t->o : nullptr;
    if (t) ringX = std::min(std::max(midX(*t), 0.f), (float)g_w), ringY = std::min(std::max(midY(*t), 0.f), (float)g_h);
}
static int tapping;
static float tapX, tapY;
static void tapAt(float x, float y) {
    if (tapping) return;
    touchEvent(81, 0, tapX = x, tapY = y);
    tapping = 4;
}
// Brings a row into the frame of its list with the list's own soft movement. Lists of things to wear have the chosen one always in the same place.
static void scrollTo(const Target& t) {
    float base = get<float>(t.list, "SelectedOffset"), length = 0, move;
    for (Target& l : targets)
        if (l.o == t.list) length = flag(t.list, "bIsVerticalList") ? l.h / viewY : l.w / viewX;
    if (flag(t.list, "bTapToScrollToItem") || t.at < 0) move = t.at - base;
    else {
        float over = t.at + t.size * 1.6f - length;
        if (over <= 0) return;
        move = 0;
        for (Target& r : targets) // the first row that leaves enough room when it is the topmost
            if (r.list == t.list && r.row <= t.row && r.at - base >= over && (!move || r.at - base < move)) move = r.at - base;
        if (!move) return;
    }
    uint32_t* p = nullptr;
    char *from = at(t.list, "SelectedItem", &p), *to = at(t.list, "Movement.OrigSelectedItem"), *all = at(t.list, "Movement.FullMovement"),
         *time = at(t.list, "Movement.TotalTime"), *now = at(t.list, "Movement.CurrentTime");
    if (!from || !to || !all || !time || !now || sizeOf(p) > 64) return;
    memcpy(to, from, sizeOf(p));
    *(float*)all = move;
    *(float*)time = 0.2f;
    *(float*)now = 0;
    setFlag(t.list, "Drag.bIsDragging", false);
    setFlag(t.list, "Movement.bIsMoving", true);
}
// the nearest one in this direction, sideways distance counts double
static void jump(float dx, float dy) {
    moved = true;
    const Target *best = nullptr, *c = target();
    if (c && c->list) {
        bool v = flag(c->list, "bIsVerticalList"), along = v == (fabsf(dy) > fabsf(dx));
        if (along) {
            bool on = (v ? dy : dx) > 0;
            for (Target& t : targets)
                if (t.list == c->list && (on ? t.row > c->row : t.row < c->row) && (!best || (on ? t.row < best->row : t.row > best->row))) best = &t;
            if (best) {
                scrollTo(*best);
                choose(best);
                return;
            }
        } else if (c->hi > c->lo) { // a touch on the track moves a slider one step to that side
            tapAt(dx > 0 ? c->lo + (c->hi - c->lo) * 0.97f : c->lo + (c->hi - c->lo) * 0.03f, midY(*c));
            return;
        }
    }
    float least = 1e9f;
    for (Target& t : targets) {
        if (t.o == chosen || !visible(t)) continue;
        float x = midX(t) - ringX, y = midY(t) - ringY, along = x * dx + y * dy, across = fabsf(x * dy - y * dx);
        if (along < 4 || along < across * 0.35f) continue;
        float d = along + across * 2;
        if (d < least) least = d, best = &t;
    }
    if (best) choose(best);
}
static void ringUpdate(bool wanted) {
    static Obj before;
    if (before != (menuOpen ? menuScene : nullptr)) before = menuOpen ? menuScene : nullptr, moved = false;
    const Target* t = target();
    if (t && (visible(*t) || t->list) && (moved || !menuOpen)) choose(t);
    else {
        // Start with the first row of a list or the thing next to the middle of the picture. A menu may still be sliding in, so again until it is used.
        const Target* best = nullptr;
        float least = 1e9f;
        bool results = menuOpen && isA(menuScene, "SwordBattleResultsScene");
        for (Target& u : targets) {
            if (!menuOpen && u.tag == "HealBttn") continue; // X drinks, and the ring would stay there when the picture of it has faded
            float d = hypotf(midX(u) - g_w / 2.f, midY(u) - g_h / 2.f);
            if (u.list) d = flag(u.list, "bTapToScrollToItem") ? fabsf(u.at - get<float>(u.list, "SelectedOffset")) - 1e6f : u.row - 1e6f;
            // points to give away come first, then the button that keeps them
            if (u.tag == "HealthLevelBttn") d = -3e6f;
            if (u.tag == "AcceptStatsUpgrade") d = -2e6f;
            if (u.tag == "BackBttn") d = results ? -3e6f : -5e5f; // after a fight A goes on
            if (visible(u) && d < least) least = d, best = &u;
        }
        // Its corner to go on only comes when everything is counted. Until then no ring, or A would open the thing it happens to lie on.
        if (results && !moved && least > -1e6f) best = nullptr;
        choose(best);
        t = best;
    }
    ringOn = wanted && t;
    if (!ringOn) {
        g_ring = 0;
        return;
    }
    float r = std::max(g_h * 0.03f, std::min(g_h * 0.07f, std::min(t->w, t->h) * 0.55f));
    float glow = 0.75f + 0.25f * sinf(fmodf(nowSec(), 60) * 5);
    g_ring = (uint64_t)(uint16_t)ringX | (uint64_t)(uint16_t)ringY << 16 | (uint64_t)(uint16_t)r << 32 | (uint64_t)(uint16_t)(glow * 60000) << 48;
}
// While a section loads the game stands still, the ring would stay on the black picture.
bool ringFresh() { return nowSec() - g_ringAt < 0.3; }
// ---- buttons
enum { A, B, X, Y, L1, R1, UP, DOWN, LEFT, RIGHT, L2, R2, START, BACK, BUTTONS };
static bool now[BUTTONS], was[BUTTONS];
static double since[BUTTONS];
static bool down(int b) { return now[b] && !was[b]; }
static bool up(int b) { return !now[b] && was[b]; }
static std::atomic<bool> padUsed; // the last input came from the controller, not from a finger
void padTouched() { padUsed = false; }
static void readPad() {
    Pad p = g_pad;
    bool n[BUTTONS] = {p.a, p.b, p.x, p.y, p.l1, p.r1, p.up, p.down, p.left, p.right, p.lt > 0.5f, p.rt > 0.5f, p.start, p.back};
    for (int i = 0; i < BUTTONS; i++) {
        was[i] = now[i];
        now[i] = n[i];
        if (down(i)) since[i] = nowSec(), padUsed = true;
    }
    if (hypotf(p.lx, p.ly) > 0.5f || hypotf(p.rx, p.ry) > 0.5f) padUsed = true;
}
static void run(const char* command) {
    bool ok = playerExec(command);
    if (!ok) LOG("pad: '%s' not taken", command);
}
// A push of a stick counts once, the next one after it came back or went on to another direction. angle: 0 right, 90 up
struct Flick {
    bool out = false;
    float a = 0;
    bool push(float x, float y, float& angle) {
        float m = hypotf(x, y);
        if (m < 0.4f) out = false;
        if (m < 0.75f) return false;
        angle = atan2f(y, x) * 57.29578f;
        float d = fabsf(remainderf(angle - a, 360));
        if (out && d < 75) return false;
        out = true;
        a = angle;
        return true;
    }
};
static Flick flickL, flickR;
// The names tell where the sword starts: a swipe to the right is SlashLeft. Twelve directions, like the swipe zones of the game.
static void slash(float angle) {
    static const char* const c[] = {"SlashLeft", "SlashLeftLow", "SlashDownLeft", "SlashDown", "SlashDownRight", "SlashRightLow",
        "SlashRight", "SlashRightHigh", "SlashCenterRight", "SlashCenter", "SlashCenterLeft", "SlashLeftHigh"};
    run(c[((int)lroundf(angle / 30) % 12 + 12) % 12]);
}
static float dpadAngle() {
    float x = now[RIGHT] - now[LEFT], y = now[UP] - now[DOWN];
    return atan2f(y, x) * 57.29578f;
}
static bool dpad() { return down(UP) || down(DOWN) || down(LEFT) || down(RIGHT); }
// for menus: a held direction goes on by itself
static bool direction(float& a) {
    static double next;
    bool d = dpad(), s = !d && flickL.push(g_pad.lx, g_pad.ly, a), held = now[UP] || now[DOWN] || now[LEFT] || now[RIGHT];
    if (d || held) a = dpadAngle();
    if (d || s) {
        next = nowSec() + 0.4;
        return true;
    }
    if (nowSec() < next || !(held || hypotf(g_pad.lx, g_pad.ly) > 0.75f)) return false;
    if (!held) a = atan2f(g_pad.ly, g_pad.lx) * 57.29578f;
    next = nowSec() + 0.13;
    return true;
}
static double raised;
static bool blocking, dodgeL, dodgeR, forward, pressed;
static void freePoint(const Target& t, float& x, float& y);
static void press(bool on, const Target* there = nullptr) {
    static float x, y;
    if (on && there) freePoint(*there, x, y);
    else if (on) x = target() ? ringX : g_w / 2.f, y = target() ? ringY : g_h / 2.f; // some pages go on wherever they are touched
    touchEvent(80, on ? 0 : 3, x, y);
    pressed = on;
}
static void strike(const Target* weak = nullptr) {
    float a;
    bool s = flickL.push(g_pad.lx, g_pad.ly, a) || flickR.push(g_pad.rx, g_pad.ry, a);
    if (dpad()) a = dpadAngle(), s = true;
    if (s && weak) tapAt(midX(*weak), midY(*weak));
    else if (s) slash(a);
}
// The first fights explain the moves: the picture stands still until the player does the one that is asked for (SwordBoss.TutorialWaitingForPlayerInput),
// everything else is ignored. 0: no lesson.
static int lesson() {
    Obj boss = get<Obj>(get<Obj>(pc, "PlayerPawn"), "Enemy");
    int n = boss ? get<uint8_t>(boss, "TutorialGuy") : 0;
    return n && flag(get<Obj>(boss, "Mesh"), "bPauseAnims") ? n : 0;
}
static void fight() {
    // After a good parry the game sometimes slows down for two seconds and shows a weak point on the enemy. A finger has to touch it, a strike
    // beside it only counts as a mistake; with the controller A and every strike go there.
    const Target* weak = nullptr;
    for (Target& t : targets)
        if (className2(t.o) == "SwordBossTouchActor") weak = &t;
    strike(weak);
    if (down(A) && targets.size()) press(true, weak);
    if (!blocking && (down(B) || (down(A) && !pressed))) run("ButtonBlockCenter"), blocking = true, raised = nowSec();
    // pressed in the middle of a strike the game forgets it, so as long as it is held: again
    if (blocking && nowSec() - raised > 0.2 && flag(pc, "bCanAcceptInput") && !flag(get<Obj>(pc, "PlayerPawn"), "bHoldingDefense"))
        run("ButtonBlockCenter"), raised = nowSec();
    // The first lesson waits for the shield before every blow. Whoever simply keeps holding the button would have to let go first.
    if (blocking && nowSec() - raised > 0.7 && lesson() == 1) run("ReleaseButtonBlockCenter"), run("ButtonBlockCenter"), raised = nowSec();
    if (!dodgeL && (down(L1) || down(L2))) run("ButtonDodgeLeft"), dodgeL = true;
    if (!dodgeR && (down(R1) || down(R2))) run("ButtonDodgeRight"), dodgeR = true;
    if (down(X)) run("ActivateMagicMode");
    if (down(Y)) run("ActivateSuperMode");
}
// the spells stand side by side: left, middle and right like the buttons
static void magic() {
    int n = get<Array>(get<Obj>(pc, "PlayerPawn"), "CurMagicSpellsMap", Array{nullptr, 0, 0}).num, s = -1;
    if (down(X) || down(LEFT)) s = 0;
    if (down(A) || down(Y) || down(DOWN) || down(UP)) s = n > 2 ? 1 : 0;
    if (down(B) || down(RIGHT)) s = n - 1;
    static const char* const c[] = {"DoMagicSlot0", "DoMagicSlot1", "DoMagicSlot2"};
    if (s >= 0 && s < n && s < 3) run(c[s]);
    else if (down(L1) || down(R1) || down(L2) || down(R2)) run("ActivateMagicMode"); // once more: back to the fight
}
// The point of this surface with the most room around it: other buttons may lie on top of its middle
static void freePoint(const Target& t, float& x, float& y) {
    float most = -1;
    for (int i = 1; i < 16; i++)
        for (int k = 1; k < 10; k++) {
            float px = t.x + t.w * i / 16, py = t.y + t.h * k / 10;
            if (px < 8 || py < 8 || px > g_w - 8 || py > g_h - 8) continue;
            float room = 1e9f;
            for (Target& u : targets) {
                if (u.o == t.o || u.area) continue;
                float dx = std::max(std::max(u.x - px, px - u.x - u.w), 0.f), dy = std::max(std::max(u.y - py, py - u.y - u.h), 0.f);
                room = std::min(room, hypotf(dx, dy));
            }
            if (room > most) most = room, x = px, y = py;
        }
}
static const Target* tagged(std::initializer_list<const char*> l) {
    for (const char* n : l)
        for (Target& t : targets)
            if (t.tag == n && (t.area || visible(t))) return &t;
    return nullptr;
}
static void ringInput() {
    float a;
    if (direction(a)) jump(cosf(a / 57.29578f), -sinf(a / 57.29578f));
    if (down(A)) press(true);
}
static void menu() {
    // On a thing to wear A puts it on. In the shop the ring goes to the button that buys it, so that nothing is bought by accident.
    static Obj wish;
    const Target *c = target(), *equip = tagged({"EquipButton"}), *buy = tagged({"BuyButton"});
    if (down(A) && c && c->list && (equip || buy)) {
        wish = c->o;
        padUsed = true;
    } else ringInput();
    if (wish && (wish != chosen || !c)) wish = nullptr;
    if (wish && !flag(c->list, "Movement.bIsMoving")) { // the button belongs to the chosen thing only when the list stands still
        wish = nullptr;
        if (equip) {
            float x, y;
            freePoint(*equip, x, y);
            tapAt(x, y);
        } else if (buy) choose(buy), moved = true;
    }
    if (down(B) || down(START)) {
        const Target* t = tagged({"BackBttn", "Pause_ResumeClick", "No", "Cancel"});
        if (t && !pressed) press(true, t);
    }
}
static void world() {
    ringInput();
    float rx = g_pad.rx, ry = g_pad.ry;
    if (hypotf(rx, ry) > 0.15f) {
        if (char* p = at(input, "aTurn")) *(float*)p = rx;
        if (char* p = at(input, "aLookUp")) *(float*)p = -ry; // up looks up, like a swipe up
    }
    // first look, then drink
    if (down(X)) {
        const Target* t = canDrink() ? tagged({"HealBttn"}) : nullptr;
        if (t && !pressed) press(true, t);
        else run("ShowPlayerInfo");
    }
    if (down(Y) || down(BACK)) run("ToggleBossPopup");
}
// Small button pictures next to the things that a button does (drawn by scene.h). Places in units of the game's own layout, 960 x 640.
std::atomic<uint64_t> g_marks[8]; // x, y, radius: 12 bits each, button 8, brightness 8; 0 = no more
struct Mark {
    int button;
    float x, y, light; // light: 0 = gone, 1 = full
    bool on;
};
static Mark markOf[13];
enum { K_SUPER, K_MAGIC, K_SHIELD, K_DODGEL, K_DODGER, K_WEAK, K_SPELL, K_CLASH = K_SPELL + 3, K_POTION, K_SKIP, K_BOSS }; // the places in markOf
static void mark(int k, int button, float x, float y) { markOf[k] = {button, x, y, markOf[k].light, true}; }
// The conditions are those of the game's own functions (SwordPC, SwordPlayer, SwordHudBase): a mark means that its button works now.
static bool fighting() { // no change of the place or film between two parts of the fight
    Obj pawn = get<Obj>(pc, "PlayerPawn"), boss = get<Obj>(pawn, "Enemy");
    return boss && get<int>(pawn, "Health") > 0 && !flag(pawn, "bBattlePaused") && !flag(boss, "bBattlePaused") && !flag(boss, "bTransitionPending");
}
static bool canSuper() { // CanDoSuperMove
    Obj pawn = get<Obj>(pc, "PlayerPawn");
    int l = lesson();
    return fighting() && (!l || l == 9) && !flag(pc, "bCantUseSuper") && flag(pawn, "bSuperMoveAvailable") && !flag(pawn, "bSuperMoveModeActive") &&
           !flag(get<Obj>(pawn, "Enemy"), "bDoingSuperMove");
}
static bool canMagic() { // CanActivateMagicMode, ActivateMagicMode
    Obj pawn = get<Obj>(pc, "PlayerPawn");
    int l = lesson();
    return fighting() && (!l || l == 10 || l == 11) && !flag(pc, "bCantUseMagic") && !flag(pc, "bMenuPaused") && !flag(pawn, "bSuperMoveModeActive") && !flag(pawn, "bHasNoMagic") &&
           get<float>(pawn, "CurrentMagicLevel") >= 1;
}
static bool canBlock() {
    return fighting() && lesson() <= 1 && !flag(pc, "bCantUseShield") && get<int>(get<Obj>(pc, "PlayerPawn"), "CurrentShieldHealth") > 0;
}
static bool canDodge(bool left) {
    int l = lesson();
    return fighting() && (!l || l == 3 || (l == 4 && !left)) && !flag(pc, "bCantUseDodge");
}
static bool canSkip() { // MatineeFastForward
    Obj arrow = get<Obj>(hud, "FastForwardBttn");
    return mode == M_CINEMA && arrow && !flag(arrow, "bIsInvisible") && !get<Obj>(hud, "VictoryBanner") &&
           (flag(pc, "bWaitingOnFinalBossFinish") || !flag(hud, "bFastForwardDisabled"));
}
static bool canDrink() { // SwordHealthPotionBttn.OnTouch
    Obj pawn = get<Obj>(pc, "PlayerPawn");
    return get<int>(pawn, "CurrentHealthPotions") > 0 && get<int>(pawn, "Health") < get<int>(pawn, "HealthMax");
}
static void marks() {
    static double last;
    double t = nowSec(), dt = std::min(t - last, 0.1);
    last = t;
    for (Mark& m : markOf) m.on = false;
    if (padUsed && !menuOpen) {
        Obj pawn = get<Obj>(pc, "PlayerPawn");
        if (mode == M_FIGHT) {
            if (canSuper()) mark(K_SUPER, Y, 84, 132);
            if (canMagic()) mark(K_MAGIC, X, 876, 132);
            if (canBlock()) mark(K_SHIELD, B, 534, 556);
            if (canDodge(true)) mark(K_DODGEL, L1, 70, 594);
            if (canDodge(false)) mark(K_DODGER, R1, 890, 594);
            for (Target& t : targets)
                if (className2(t.o) == "SwordBossTouchActor") mark(K_WEAK, A, midX(t) / g_w * 960 + 58, midY(t) / g_h * 640 + 58);
        } else if (mode == M_MAGIC && !flag(pawn, "bDoingMagicAction")) {
            int n = get<Array>(pawn, "CurMagicSpellsMap", Array{nullptr, 0, 0}).num;
            static const int two[] = {X, B}, three[] = {X, A, B};
            for (int i = 0; i < n && i < 3; i++) mark(K_SPELL + i, n == 1 ? A : n == 2 ? two[i] : three[i], 960.f / (n + 1) * (i + 1), 486);
        } else if (mode == M_CLASH) mark(K_CLASH, A, 480, 520);
        else {
            const Target* h = mode == M_CINEMA || !canDrink() ? nullptr : tagged({"HealBttn"});
            if (h && visible(*h)) mark(K_POTION, X, (midX(*h) + h->w / 2) / g_w * 960 + 2, (midY(*h) - h->h / 2) / g_h * 640 + 16);
            zones([&](Obj z) {
                std::string n = objectName(z);
                float x = get<float>(z, "X") * viewX / g_w * 960, y = get<float>(z, "Y") * viewY / g_h * 640, h = get<float>(z, "SizeY") * viewY / g_h * 640;
                bool bags = false;
                for (Target& t : targets) bags |= visible(t);
                if (n.find("SkipMatineeZone") != n.npos && canSkip()) mark(K_SKIP, bags ? B : A, x - 12, y + h / 2);
                if (n.find("BossInfoZone") != n.npos && !flag(z, "bIsInvisible") && get<Obj>(pc, "ChoiceNode")) mark(K_BOSS, Y, x - 6, y + h / 2);
            });
        }
    }
    int n = 0;
    for (Mark& m : markOf) { // soft, so that a short interruption does not flicker
        m.light = std::min(std::max(m.light + (float)(m.on ? dt / 0.2 : -dt / 0.25), 0.f), 1.f);
        if (m.light < 0.02f || n >= 8) continue;
        float bright = &m == markOf + K_CLASH ? m.light * (0.6f + 0.4f * sinf(fmodf(t, 60) * 16)) : m.light;
        uint64_t px = m.x / 960 * g_w, py = m.y / 640 * g_h, r = g_h * 0.024f + 0.5f;
        g_marks[n++] = px | py << 12 | r << 24 | (uint64_t)m.button << 36 | (uint64_t)(bright * 255) << 44 | 1ull << 63;
    }
    while (n < 8) g_marks[n++] = 0;
}
static void control() {
    bool wantRing = false;
    if (menuOpen) menu(), wantRing = true;
    else if (mode == M_FIGHT || mode == M_RECOVER) fight(), wantRing = targets.size();
    else if (mode == M_HIDDEN || mode == M_HIDDEN2) {
        // The enemy is beaten and staggers: for some seconds every further strike brings experience. The game takes its buttons away, but not the sword.
        strike();
    } else if (mode == M_MAGIC) magic();
    else if (mode == M_CLASH) {
        float a;
        if (down(A) || down(B) || down(X) || down(Y) || dpad() || flickL.push(g_pad.lx, g_pad.ly, a) || flickR.push(g_pad.rx, g_pad.ry, a))
            run("SwordClashMash");
    } else if (mode == M_CINEMA) {
        // bags of gold can be taken on the way
        bool any = false;
        for (Target& t : targets) any |= visible(t);
        if (any) ringInput(), wantRing = true;
        if (!forward && (down(B) || (down(A) && !any))) run("MatineeFastForward"), forward = true;
    } else world(), wantRing = true;
    if (down(START) && !menuOpen) run("PauseGame");
    // what was begun is finished, whatever the game shows by now
    if (blocking && !now[A] && !now[B]) run("ReleaseButtonBlockCenter"), blocking = false;
    if (dodgeL && !now[L1] && !now[L2]) run("ReleaseButtonDodgeLeft"), dodgeL = false;
    if (dodgeR && !now[R1] && !now[R2]) run("ReleaseButtonDodgeRight"), dodgeR = false;
    if (forward && !now[A] && !now[B]) run("MatineeResume"), forward = false;
    if (pressed && !now[A] && !now[B] && !now[START] && !now[X]) press(false);
    if (tapping && !--tapping) touchEvent(81, 3, tapX, tapY);
    ringUpdate(wantRing && padUsed);
}
// once per picture on the game's thread, before the game looks at its input
#ifdef IBL_TESTS
#include "autoplay.h"
#endif
// slow motion of the game leaves a line in the log: it feels like a low frame rate, but is none
static void speed() {
    static double since;
    static float low;
    float s = get<float>(get<Obj>(pc, "WorldInfo"), "TimeDilation", 1.f);
    if (s < 0.99f) {
        if (!since) since = nowSec(), low = 1;
        low = std::min(low, s);
    } else if (since) {
        LOG("slow motion for %.2f s, down to %.3f, mode %d", nowSec() - since, low, mode);
        since = 0;
    }
}
// The limit of the engine works with a clock of its own (Engine.MaxSmoothedFrameRate = 35), pace.h does that better.
extern int g_fps;
static void noLimit() {
    Obj engine = (Obj)gameEngine();
    if (engine && g_fps == 30 && flag(engine, "bSmoothFrameRate")) {
        LOG("limit of the engine: %.0f to %.0f pictures per second, now by the display", get<float>(engine, "MinSmoothedFrameRate"), get<float>(engine, "MaxSmoothedFrameRate"));
        setFlag(engine, "bSmoothFrameRate", false);
    }
}
static void frame() {
    noLimit();
    pc = get<Obj>(player(), "Actor");
    hud = get<Obj>(pc, "myHUD");
    input = get<Obj>(pc, "PlayerInput");
    mode = get<uint8_t>(hud, "HudMode.Mode");
    Obj canvas = get<Obj>(hud, "Canvas");
    int w = get<int>(canvas, "SizeX"), h = get<int>(canvas, "SizeY");
    if (w > 0 && h > 0) viewX = (float)g_w / w, viewY = (float)g_h / h;
    g_ringAt = nowSec();
    lookAround();
    noQuestions(get<Obj>(pc, "PlayerPawn"));
    speed();
    collect();
    if (watching) watch();
    readPad();
#ifdef IBL_TESTS
    if (autoOn && pc && hud && input) autoplay();
    if (pc) clockLog();
#endif
    if (pc && hud && input) control(), marks();
    else {
        g_ring = 0;
        for (auto& m : g_marks) m = 0;
    }
    std::vector<std::string> q;
    {
        std::lock_guard<std::mutex> l(askLock);
        q.swap(asked);
    }
    for (auto& s : q) {
#ifdef IBL_TESTS
        if (s == "#auto") {
            autoOn = !autoOn;
            srand(time(nullptr));
            LOG("auto: %s", autoOn ? "on" : "off");
            continue;
        }
#endif
        answer(s);
    }
}
static void (*tickWas)(void*);
// The option to invert the view turns both axes: SwordLookCamera.UpdateCamera multiplies SwordPC.SavedLook, from the finger or the stick, by -1. Left and
// right stay as they are. No other script multiplies this vector by a number, so the other uses of this function are not touched.
static void (*timesWas)(Obj, void*, void*); // UObject::execMultiplyEqual_Vector2DFloat
static void times(Obj o, void* frame, void* result) {
    float *look = (float*)at(get<Obj>(player(), "Actor"), "SavedLook"), x = look ? *look : 0;
    timesWas(o, frame, result);
    if (look) *look = x;
}
void padHooks() {
#ifdef __aarch64__
    std::initializer_list<Insn> code = {0x6dba23e9, 0xa90167fa, 0xa9025ff8, 0xa90357f6}, timesCode = {0xa9bd57f6, 0xa9014ff4, 0xa9027bfd, 0x910083fd};
#else
    std::initializer_list<Insn> code = {0xb5f0, 0xaf03, 0xe92d, 0x0d00}, timesCode = {0xb5f0, 0xaf03, 0xf84d, 0x8d04};
#endif
    timesWas = (void (*)(Obj, void*, void*))hook(ADDR(0x6cbd8, 0x100080d5c), timesCode, alignThunk(F(times)));
    tickWas = (void (*)(void*))hook(ADDR(0x77f350, 0x100920db4), code, alignThunk(F(+[](void* o) {
        frame();
        tickWas(o);
    })));
}
