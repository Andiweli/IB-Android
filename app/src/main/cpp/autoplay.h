// Builds for debugging only: "#auto" lets the game play by itself through the castle, one bloodline after the other, with the buttons of the controller.
// Every film gets another kind of skipping: one short press, five quick ones, a long one, none. A film that starts over is reported, and so is standstill.
#pragma once
void later(double s, std::function<void()> f);
void padButton(int b, bool d);
static bool autoOn;
static void tapButton(int b, double hold = 0.1, double after = 0) {
    later(after, [=] {
        padButton(b, true);
        later(hold, [=] { padButton(b, false); });
    });
}
static std::string filmName(Obj o) {
    std::string s = objectName(o);
    while (o && o[10]) o = (Obj)(uptr)o[10];
    return objectName(o) + "." + s;
}
static void autoFilm(double t) {
    static const char* const kinds[] = {"short press", "five presses", "long press", "no press"};
    static Obj film;
    static int films, kind, over;
    static float at;
    static bool tried, in;
    static double begun, skipped;
    Obj f = get<Obj>(pc, "ControllingDirTrackInst"); // track, its group, the film
    for (int i = 0; f && i < 2; i++) f = (Obj)(uptr)f[10];
    bool cinema = mode == M_CINEMA && !menuOpen;
    static int again;
    if (cinema && !in && f && f == film && filmName(f).find("GodKing.") == std::string::npos) LOG("auto: the same film again, %d", ++again);
    if (cinema && f && f != film) again = 0;
    if (in && (!cinema || f != film)) {
        LOG("auto: film %d over after %.1f s, %s%s", films, t - begun, tried ? kinds[kind] : "not skippable or too short",
            tried && kind < 3 ? (", " + std::to_string(int((t - skipped) * 1000)) + " ms after the press").c_str() : "");
        in = false;
    }
    if (!cinema) return;
    float p = f ? get<float>(f, "Position") : 0;
    if (!in) {
        in = true;
        tried = false;
        film = f;
        begun = t;
        over = 0;
        kind = ++films % 4;
        LOG("auto: film %d %s", films, f ? filmName(f).c_str() : "-");
        if (std::string n = f ? filmName(f) : ""; n == "Battle_6ft_GodKing.SeqAct_Interp_5" || n == "Battle_6ft_GodKing.SeqAct_Interp_8") { // the end is tested by hand
            LOG("auto: off, last scene");
            autoOn = false;
            return;
        }
    } else if (p < at - 0.5f) LOG("auto: AGAIN %d: film %d %s", ++over, films, filmName(f).c_str());
    at = p;
    if (tried || !canSkip()) return;
    tried = true;
    skipped = t;
    bool bags = false;
    for (Target& g : targets) bags |= visible(g);
    int b = bags ? B : A;
    if (kind == 0) tapButton(b);
    if (kind == 1)
        for (int i = 0; i < 5; i++) tapButton(b, 0.08, i * 0.2);
    if (kind == 2) tapButton(b, 4);
}
static void autoplay() {
    static double next, block, changed, told;
    static int modeWas = -1, menuWas, sceneWas, blood;
    double t = nowSec();
    Obj pawn = get<Obj>(pc, "PlayerPawn"), boss = get<Obj>(pawn, "Enemy");
    autoFilm(t);
    int scene = 0;
    for (Target& g : targets) scene = scene * 31 + (int)(uptr)g.o;
    if (mode != modeWas || menuOpen != menuWas || scene != sceneWas) changed = t;
    if (t - changed > 90 && t - told > 90 && (mode != M_FIGHT || menuOpen)) {
        told = t;
        LOG("auto: STANDSTILL, mode %d, menu %d, %d targets", mode, menuOpen, (int)targets.size());
        answer("#menu");
    }
    if (mode != modeWas) LOG("auto: mode %d", mode);
    modeWas = mode;
    menuWas = menuOpen;
    sceneWas = scene;
    if (int g = get<int>(pawn, "GenerationCount"); g != blood) LOG("auto: bloodline %d", blood = g);
    auto pick = [&] {
        std::vector<const Target*> v;
        for (Target& g : targets)
            if (visible(g)) v.push_back(&g);
        if (v.size()) choose(v[rand() % v.size()]);
        return v.size() > 0;
    };
    if (t < next) return;
    if (menuOpen) {
        next = t + 0.9;
        const Target* yes = mode == M_CINEMA ? tagged({"Yes"}) : nullptr; // "skip the last scene?"
        if (yes) choose(yes), moved = true, tapButton(A, 0.1, 0.2);
        else if (tagged({"No", "Cancel"}) || rand() % 3 == 0 || !pick()) tapButton(B);
        else tapButton(A, 0.1, 0.2);
        if (rand() % 8 == 0) tapButton(A);
    } else if (mode == M_FIGHT || mode == M_RECOVER) {
        if (int h = get<int>(pawn, "HealthMax"); get<int>(pawn, "Health") < h / 2 && !(flag(boss, "bIsFinalBoss") && blood % 2)) *(int*)at(pawn, "Health") = h;
        if (int* h = (int*)at(boss, "Health")) {
            int s = get<int>(boss, "StageTransitionHealth");
            if (*h > s + 2 && t - block > 2) *h = std::max(s, 0) + 2;
        }
        const Target* weak = nullptr;
        for (Target& g : targets)
            if (className2(g.o) == "SwordBossTouchActor") weak = &g;
        next = t + 0.35;
        if (weak) tapButton(A);
        else if (rand() % 6 == 0) tapButton(rand() % 2 ? L1 : R1);
        else if (canSuper() && rand() % 4 == 0) tapButton(Y);
        else if (canMagic() && rand() % 4 == 0) tapButton(X);
        else if (t - block > 5) tapButton(B, 2, 0), block = t, next = t + 2.2;
        else slash(rand() % 360);
    } else if (mode == M_MAGIC) tapButton(A), next = t + 0.6;
    else if (mode == M_CLASH) tapButton(A, 0.05), next = t + 0.12;
    else if (mode == M_HIDDEN || mode == M_HIDDEN2) slash(rand() % 360), next = t + 0.35;
    else if (mode != M_CINEMA) {
        next = t + 1.3;
        int r = rand() % 24;
        if (r == 0) tapButton(START);
        else if (r == 1) tapButton(Y);
        else if (r == 2) tapButton(X);
        else if (pick()) tapButton(A, 0.1, 0.2);
        else if (!get<Obj>(pc, "ChoiceNode") && !pawn) tapButton(A);
    }
}
// Does the game run at the right speed? Every 20 seconds: real time, the clock of the game, and what this clock should show after slow motion and skipping
static void clockLog() {
    static double t0, last;
    static float g0, was = -1;
    static double should;
    double t = nowSec();
    Obj w = get<Obj>(pc, "WorldInfo");
    float g = get<float>(w, "TimeSeconds");
    if (g < was || t - last > 0.5 || !w) t0 = 0; // another map or a pause for loading
    if (t0 > 0) should += std::min((t - last) * get<float>(w, "TimeDilation", 1.f), 0.4);
    if (!t0) t0 = t, g0 = g, should = 0;
    was = g;
    last = t;
    if (t - t0 < 20) return;
    LOG("clock: %.2f s real, %.2f s in the game, %.2f s expected", t - t0, g - g0, should);
    t0 = 0;
}
