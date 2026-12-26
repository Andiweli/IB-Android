// OpenAL on OpenSL ES: a small mixer with the part of OpenAL that the game uses. The music is played by Android, see Ui.java.
#include "hsa.h"
#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <math.h>
#include <deque>
#include <memory>
#include <mutex>
#define A(...) alignThunk(F(+__VA_ARGS__))
enum {
    AL_SOURCE_RELATIVE = 0x202,
    AL_PITCH = 0x1003,
    AL_POSITION = 0x1004,
    AL_VELOCITY = 0x1006,
    AL_LOOPING = 0x1007,
    AL_BUFFER = 0x1009,
    AL_GAIN = 0x100A,
    AL_ORIENTATION = 0x100F,
    AL_SOURCE_STATE = 0x1010,
    AL_INITIAL = 0x1011,
    AL_PLAYING = 0x1012,
    AL_PAUSED = 0x1013,
    AL_STOPPED = 0x1014,
    AL_BUFFERS_QUEUED = 0x1015,
    AL_BUFFERS_PROCESSED = 0x1016,
};
static const int RATE = 44100, N = 1024, Q = 3;
struct Sound {
    std::vector<int16_t> d;
    uint32_t n = 0; // frames
    int ch = 1, rate = RATE;
};
typedef std::shared_ptr<Sound> SoundP;
struct Source {
    std::deque<std::pair<uint32_t, SoundP>> q;
    size_t at = 0; // the buffer of the queue that is playing
    uint32_t pos = 0, frac = 0;
    int state = AL_INITIAL;
    bool loop = false, rel = false;
    float gain = 1, pitch = 1, p[3] = {};
};
static std::mutex am;
static std::map<uint32_t, SoundP> sounds;
static std::map<uint32_t, std::unique_ptr<Source>> sources;
static uint32_t names;
static float ear[3], look[6] = {0, 0, -1, 0, 1, 0};
static int16_t pcm[Q][N * 2];
static int32_t sum[N * 2];
static int qi;
static SLObjectItf eng, mix, pl;
static SLEngineItf ie;
static SLPlayItf ip;
static SLAndroidSimpleBufferQueueItf iq;
static bool paused, suspended;
bool g_quiet;    // test runs can be silent, the level is still measured
int g_audioPeak; // since the last report
// How loud it is on the left and on the right (16384 = 1). The game calculates the distance itself, only the direction is left.
static void pan(const Source& s, int ch, int& l, int& r) {
    float g = s.gain < 0 ? 0 : s.gain > 1 ? 1 : s.gain, a = 1, b = 1;
    if (ch == 1) {
        float d[3], x = 0;
        for (int i = 0; i < 3; i++) d[i] = s.p[i] - (s.rel ? 0 : ear[i]);
        float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (n > 1e-4f) {
            if (s.rel) x = d[0] / n;
            else {
                const float *f = look, *u = look + 3;
                float c[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
                float m = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
                if (m > 1e-6f) x = (d[0] * c[0] + d[1] * c[1] + d[2] * c[2]) / (n * m);
            }
        }
        x = x < -1 ? -1 : x > 1 ? 1 : x;
        float t = (x + 1) * (float)M_PI / 4;
        a = cosf(t);
        b = sinf(t);
    }
    l = (int)(g * a * 16384);
    r = (int)(g * b * 16384);
}
static void mixSource(Source& s) {
    int left = N;
    int32_t* o = sum;
    while (left && s.state == AL_PLAYING) {
        if (s.at >= s.q.size()) {
            s.state = AL_STOPPED;
            break;
        }
        const Sound& b = *s.q[s.at].second;
        if (s.pos >= b.n) {
            s.pos = b.n ? s.pos - b.n : 0;
            if (!s.loop || !b.n) s.at++;
            else if (s.q.size() > 1) s.at = (s.at + 1) % s.q.size();
            continue;
        }
        int gl, gr;
        pan(s, b.ch, gl, gr);
        float st = s.pitch * b.rate / RATE;
        uint32_t step = (uint32_t)((st < 0.01f ? 0.01f : st > 16 ? 16 : st) * 65536), p = s.pos, fr = s.frac;
        const int16_t* d = b.d.data();
        // the last value has no neighbour: it is repeated
        if (b.ch == 1)
            while (left && p < b.n) {
                int x = d[p], y = p + 1 < b.n ? d[p + 1] : x, v = x + ((y - x) * (int)(fr >> 1) >> 15);
                o[0] += v * gl >> 14;
                o[1] += v * gr >> 14;
                o += 2;
                left--;
                fr += step;
                p += fr >> 16;
                fr &= 0xffff;
            }
        else
            while (left && p < b.n) {
                const int16_t *x = d + p * 2, *y = p + 1 < b.n ? x + 2 : x;
                o[0] += (x[0] + ((y[0] - x[0]) * (int)(fr >> 1) >> 15)) * gl >> 14;
                o[1] += (x[1] + ((y[1] - x[1]) * (int)(fr >> 1) >> 15)) * gr >> 14;
                o += 2;
                left--;
                fr += step;
                p += fr >> 16;
                fr &= 0xffff;
            }
        s.pos = p;
        s.frac = fr;
    }
}
static void fill(SLAndroidSimpleBufferQueueItf, void*) {
    int16_t* o = pcm[qi];
    qi = (qi + 1) % Q;
    memset(sum, 0, sizeof sum);
    if (!suspended) {
        std::lock_guard<std::mutex> l(am);
        for (auto& s : sources)
            if (s.second->state == AL_PLAYING) mixSource(*s.second);
    }
    int top = 0;
    for (int i = 0; i < N * 2; i++) {
        int v = sum[i];
        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        o[i] = (int16_t)v;
        if (abs(v) > top) top = abs(v);
    }
    if (top > g_audioPeak) g_audioPeak = top;
    if (g_quiet) memset(o, 0, sizeof pcm[0]);
    (*iq)->Enqueue(iq, o, sizeof pcm[0]);
}
static bool start() {
    if (pl) return true;
    if (slCreateEngine(&eng, 0, nullptr, 0, nullptr, nullptr)) return false;
    (*eng)->Realize(eng, SL_BOOLEAN_FALSE);
    (*eng)->GetInterface(eng, SL_IID_ENGINE, &ie);
    (*ie)->CreateOutputMix(ie, &mix, 0, nullptr, nullptr);
    (*mix)->Realize(mix, SL_BOOLEAN_FALSE);
    SLDataLocator_AndroidSimpleBufferQueue lq = {SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, Q};
    SLDataFormat_PCM pf = {SL_DATAFORMAT_PCM, 2, RATE * 1000, 16, 16, 3, SL_BYTEORDER_LITTLEENDIAN};
    SLDataSource src = {&lq, &pf};
    SLDataLocator_OutputMix lm = {SL_DATALOCATOR_OUTPUTMIX, mix};
    SLDataSink snk = {&lm, nullptr};
    const SLInterfaceID ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
    const SLboolean rq[] = {SL_BOOLEAN_TRUE};
    SLresult r = (*ie)->CreateAudioPlayer(ie, &pl, &src, &snk, 1, ids, rq);
    if (r) {
        SAY("audio player failed %d", (int)r);
        pl = nullptr;
        return false;
    }
    (*pl)->Realize(pl, SL_BOOLEAN_FALSE);
    (*pl)->GetInterface(pl, SL_IID_PLAY, &ip);
    (*pl)->GetInterface(pl, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &iq);
    (*iq)->RegisterCallback(iq, fill, nullptr);
    for (int i = 0; i < Q; i++) (*iq)->Enqueue(iq, pcm[i], sizeof pcm[0]);
    (*ip)->SetPlayState(ip, paused ? SL_PLAYSTATE_PAUSED : SL_PLAYSTATE_PLAYING);
    LOG("audio started");
    return true;
}
void audioPause(bool p) {
    paused = p;
    if (ip) (*ip)->SetPlayState(ip, p ? SL_PLAYSTATE_PAUSED : SL_PLAYSTATE_PLAYING);
}
static Source* src(uint32_t s) {
    auto i = sources.find(s);
    return i == sources.end() ? nullptr : i->second.get();
}
static size_t done(Source* s) { return s->state == AL_STOPPED ? s->q.size() : s->state == AL_INITIAL ? 0 : s->at; }
#define LOCK std::lock_guard<std::mutex> l(am)
static void set(uint32_t n, int p, const float* v, int i) {
    LOCK;
    Source* s = src(n);
    if (!s) return;
    switch (p) {
    case AL_GAIN: s->gain = v[0]; break;
    case AL_PITCH: s->pitch = v[0]; break;
    case AL_POSITION: memcpy(s->p, v, 12); break;
    case AL_LOOPING: s->loop = i; break;
    case AL_SOURCE_RELATIVE: s->rel = i; break;
    case AL_BUFFER:
        s->q.clear();
        s->at = s->pos = s->frac = 0;
        if (i && sounds.count(i)) s->q.push_back({(uint32_t)i, sounds[i]});
        break;
    }
}
void setupAudio() {
    static int dev, ctx;
    addSyms({{"_alcOpenDevice", A([](const char*) -> void* { return start() ? &dev : nullptr; })}, {"_alcCloseDevice", A([]() -> int { return 1; })},
        {"_alcCreateContext", A([](void*, const int*) -> void* { return &ctx; })}, {"_alcDestroyContext", F(hsa_ret0)},
        {"_alcMakeContextCurrent", A([]() -> int { return 1; })}, {"_alcProcessContext", A([](void*) { suspended = false; })},
        {"_alcSuspendContext", A([](void*) { suspended = true; })}, {"_alGetError", F(hsa_ret0)}, {"_alDistanceModel", F(hsa_ret0)},
        {"_alGetEnumValue", A([](const char* n) -> int {
             LOG("OpenAL value %s not known", n);
             return 0;
         })},
        {"_alGenBuffers", A([](int n, uint32_t* o) {
             LOCK;
             while (n-- > 0) sounds[*o++ = ++names] = std::make_shared<Sound>();
         })},
        {"_alDeleteBuffers", A([](int n, const uint32_t* o) {
             LOCK;
             while (n-- > 0) sounds.erase(*o++);
         })},
        {"_alGenSources", A([](int n, uint32_t* o) {
             LOCK;
             while (n-- > 0) sources[*o++ = ++names].reset(new Source);
         })},
        {"_alDeleteSources", A([](int n, const uint32_t* o) {
             LOCK;
             while (n-- > 0) sources.erase(*o++);
         })},
        {"_alBufferData", A([](uint32_t b, int f, const void* d, int size, int rate) {
             auto s = std::make_shared<Sound>();
             bool wide = f & 1;
             if (f < 0x1100 || f > 0x1103 || size < 0 || rate <= 0) {
                 LOG("sound format %x, %d bytes, %d Hz not known", f, size, rate);
                 rate = RATE;
                 size = 0;
             }
             s->ch = f >= 0x1102 ? 2 : 1;
             s->rate = rate;
             int n = wide ? size / 2 : size;
             s->n = n / s->ch;
             s->d.resize(n);
             if (wide) memcpy(s->d.data(), d, n * 2);
             else
                 for (int i = 0; i < n; i++) s->d[i] = (((const uint8_t*)d)[i] - 128) * 256;
             LOCK;
             sounds[b] = s;
         })},
        {"_alListenerfv", A([](int p, const float* v) {
             LOCK;
             if (p == AL_POSITION) memcpy(ear, v, 12);
             if (p == AL_ORIENTATION) memcpy(look, v, 24);
         })},
        {"_alSourcef", A([](uint32_t s, int p, float v) { set(s, p, &v, (int)v); })},
        {"_alSourcefv", A([](uint32_t s, int p, const float* v) { set(s, p, v, 0); })}, {"_alSourcei", A([](uint32_t s, int p, int v) {
                                                                                            float x = (float)v;
                                                                                            set(s, p, &x, v);
                                                                                        })},
        {"_alGetSourcei", A([](uint32_t n, int p, int* v) {
             LOCK;
             Source* s = src(n);
             *v = !s                          ? 0
                  : p == AL_SOURCE_STATE      ? s->state
                  : p == AL_BUFFERS_PROCESSED ? (int)done(s)
                  : p == AL_BUFFERS_QUEUED    ? (int)s->q.size()
                                              : 0;
         })},
        {"_alSourcePlay", A([](uint32_t n) {
             LOCK;
             Source* s = src(n);
             if (!s) return;
             if (s->state != AL_PAUSED) s->at = s->pos = s->frac = 0;
             s->state = AL_PLAYING;
         })},
        {"_alSourcePause", A([](uint32_t n) {
             LOCK;
             Source* s = src(n);
             if (s && s->state == AL_PLAYING) s->state = AL_PAUSED;
         })},
        {"_alSourceStop", A([](uint32_t n) {
             LOCK;
             Source* s = src(n);
             if (s && s->state != AL_INITIAL) s->state = AL_STOPPED;
         })},
        {"_alSourceQueueBuffers", A([](uint32_t n, int c, const uint32_t* b) {
             LOCK;
             Source* s = src(n);
             for (int i = 0; s && i < c; i++) {
                 auto f = sounds.find(b[i]);
                 if (f != sounds.end()) s->q.push_back({b[i], f->second});
             }
         })},
        {"_alSourceUnqueueBuffers", A([](uint32_t n, int c, uint32_t* b) {
             LOCK;
             Source* s = src(n);
             for (int i = 0; s && i < c && done(s) && !s->q.empty(); i++) {
                 b[i] = s->q.front().first;
                 s->q.pop_front();
                 if (s->at) s->at--;
             }
         })}});
    addSyms({{"_AudioSessionInitialize", F(hsa_ret0)}, {"_AudioSessionSetActive", F(hsa_ret0)}, {"_AudioSessionSetProperty", F(hsa_ret0)},
        {"_AudioSessionAddPropertyListener", F(hsa_ret0)}, {"_AudioSessionGetProperty", A([](uint32_t p, uint32_t* n, void* d) -> int {
                                                                if (p == 0x63687372 && *n >= 8) *(double*)d = RATE;
                                                                else if (p == 0x63686264 && *n >= 4) *(float*)d = (float)N / RATE;
                                                                else if ((p == 0x63686f63 || p == 0x63686e63) && *n >= 4) *(uint32_t*)d = 2;
                                                                else memset(d, 0, *n);
                                                                return 0;
                                                            })}});
}
