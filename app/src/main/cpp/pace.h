// Even pictures. The game limits itself to 35 pictures per second with a clock of its own, which does not fit any display: on 60 Hz some pictures stay for
// one refresh, some for two. Here a finished picture waits for the right refresh of the display instead, always the same number of them: two on 60 Hz,
// three on 90 Hz, four on 120 Hz. The game waits for the picture before it goes on, so its steps are even, too. It measures them in real time, nothing
// gets slower or faster. "fps=35" in options.txt brings the limit of the game back.
#pragma once
#include <condition_variable>
#include <mutex>
extern int g_fps; // main.cpp, from options.txt
static std::mutex paceM;
static std::condition_variable paceC;
static int64_t paceLast, pacePeriod = 16666667; // the newest refresh and the time between two of them, nanoseconds
static double paceMs, paceSlack;                // how long the last picture waited, and on average
static int64_t paceNow() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}
// from Java, Choreographer
void paceRefresh(int64_t t) {
    static int64_t d[8];
    static int n;
    std::lock_guard<std::mutex> l(paceM);
    int64_t x = t - paceLast;
    if (x > 3000000 && x < 60000000) {
        d[n++ & 7] = x; // a refresh may be left out, so the shortest of the last eight counts
        int64_t m = x;
        for (int64_t y : d)
            if (y) m = std::min(m, y);
        pacePeriod = m;
    }
    paceLast = std::max(paceLast, t);
    paceC.notify_one();
}
static void paceWait() {
    static int64_t shown;
    if (g_fps != 30) return;
    glFlush(); // the chip can start meanwhile
    int64_t t0 = paceNow();
    std::unique_lock<std::mutex> l(paceM);
    if (t0 - paceLast > 100000000) { // no news from the display: by the clock
        int64_t until = shown + 33333333;
        while (paceNow() < until && until - t0 < 40000000) paceC.wait_for(l, std::chrono::nanoseconds(until - paceNow()));
        shown = std::max(until, paceNow() - 5000000);
    } else {
        int64_t want = shown + 33333333 - pacePeriod * 45 / 100;
        while (paceLast < want && paceNow() - t0 < 60000000) paceC.wait_for(l, std::chrono::milliseconds(20));
        shown = paceLast;
    }
    paceMs = (paceNow() - t0) / 1e6;
    paceSlack += (paceMs - paceSlack) / 8;
}
