// The converted textures lie in one file, "textures.bin": the slow part happens only once, during the import. In the game's packages a note takes
// the place of the original, the rest of it is a hole that needs no room on the disk. A texture that is not converted yet (data that was not
// imported by this app) is converted and added while playing.
#include "tex.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <unordered_map>
#include <condition_variable>
#include <deque>
#include <memory>
#include <pthread.h>
#include <time.h>
#include <zlib.h>
TexKind g_tex = TEX_NONE;
TexKind texKind(const char* e, bool es3, const std::string& dir) {
    if (es3 && !access((dir + "/etc2.on").c_str(), F_OK)) return TEX_ETC; // for tests on a chip that knows both
    if (!e || strstr(e, "GL_IMG_texture_compression_pvrtc")) return TEX_NONE;
    if (strstr(e, "texture_compression_s3tc") || strstr(e, "GL_EXT_texture_compression_dxt5") || strstr(e, "GL_NV_texture_compression_s3tc")) return TEX_DXT;
    return es3 ? TEX_ETC : TEX_NONE;
}
unsigned texFormat(int alpha) { return g_tex == TEX_ETC ? alpha ? 0x9278 : 0x9274 : alpha ? 0x83F3 : 0x83F0; }
size_t texSize(int w, int h, bool alpha) { return (size_t)((w + 3) / 4) * ((h + 3) / 4) * (alpha ? 16 : 8); }
// The file: 8 letters, then for each level Head and the data, packed with zlib when raw (the unpacked size) is not 0: that halves the file.
struct Head {
    uint64_t key;
    uint32_t size, alpha, raw, r;
};
struct Where {
    int64_t at;
    uint32_t size, raw;
};
struct Note {
    char m[8];
    uint64_t key;
    uint32_t alpha, r[3];
};
// the table of contents ("textures.idx"): this, then the entries up to the place `end` of the file
struct Index {
    char m[8];
    int64_t end;
    uint32_t n, r;
};
struct Line {
    uint64_t key;
    Where w;
};
static const char* magic() { return g_tex == TEX_ETC ? "IBTEXE1\n" : "IBTEXD1\n"; }
static std::unordered_map<uint64_t, Where> known;
static std::string name;
static int fd = -1;
static int64_t fend;
static std::mutex mx, km; // mx: the converter and its file, km: only the table of contents, for a moment
std::mutex& texLock() { return mx; }
void texUse(const std::string& f) {
    std::lock_guard<std::mutex> l(mx);
    if (fd >= 0) close(fd);
    fd = -1;
    known.clear();
    name = f;
}
static std::string indexName() { return name.substr(0, name.size() - 3) + "idx"; }
static bool openFile() {
    if (fd >= 0) return true;
    if (name.empty()) name = g_docs + "/../textures.bin";
    fd = open(name.c_str(), O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        static bool once;
        if (!once) LOG("no texture file: %s", strerror(errno));
        once = true;
        return false;
    }
    char m[8];
    struct stat s;
    fstat(fd, &s);
    if (pread(fd, m, 8, 0) != 8 || memcmp(m, magic(), 8)) {
        if (ftruncate(fd, 0)) LOG("texture file not emptied");
        pwrite(fd, magic(), 8, 0);
        fend = 8;
        return true;
    }
    int64_t p = 8;
    if (FILE* f = fopen(indexName().c_str(), "rb")) {
        Index x;
        if (fread(&x, sizeof x, 1, f) == 1 && !memcmp(x.m, magic(), 8) && x.end <= s.st_size) {
            std::vector<Line> l(x.n);
            if (fread(l.data(), sizeof(Line), x.n, f) == x.n) {
                known.reserve(x.n + 256);
                for (auto& i : l) known[i.key] = i.w;
                p = x.end;
            }
        }
        fclose(f);
    }
    Head h;
    while (pread64(fd, &h, sizeof h, p) == (ssize_t)sizeof h && p + (int64_t)sizeof h + h.size <= s.st_size) {
        known[h.key] = {p + (int64_t)sizeof h, h.size, h.raw};
        p += sizeof h + h.size;
    }
    fend = p;
    LOG("texture file: %d levels, %d MB", (int)known.size(), (int)(p >> 20));
    return true;
}
static uint64_t keyOf(const void* d, size_t n, int w, int h, bool two) {
    const uint8_t* p = (const uint8_t*)d;
    uint64_t k = (uint64_t)w << 32 | (uint32_t)h << 2 | (two ? 2 : 0) | 1;
    for (; n >= 8; n -= 8, p += 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        k = (k ^ v) * 0x9E3779B97F4A7C15ull;
        k ^= k >> 29;
    }
    for (; n; n--) k = (k ^ *p++) * 0x100000001b3ull;
    return k * 3;
}
// what one thread needs to convert
struct Work {
    std::vector<uint32_t> px;
    std::vector<uint8_t> o, z;
};
static void convert(const void* d, int w, int h, bool two, int& alpha, Work& k) {
    k.px.resize((size_t)w * h);
    pvrtcDecode(d, w, h, two, k.px.data());
    if (alpha < 0) {
        alpha = 0;
        for (uint32_t p : k.px)
            if ((p >> 24) < 250) {
                alpha = 1;
                break;
            }
    }
    k.o.resize(texSize(w, h, alpha));
    (g_tex == TEX_ETC ? etcEncode : dxtEncode)(k.px.data(), w, h, alpha, k.o.data());
}
static void pack(Work& k) {
    k.z.clear();
    if (k.o.size() < 512) return;
    uLongf n = compressBound(k.o.size());
    k.z.resize(n);
    if (compress2(k.z.data(), &n, k.o.data(), k.o.size(), 1) != Z_OK || n + n / 8 >= k.o.size()) n = 0;
    k.z.resize(n);
}
static bool store(uint64_t key, int a, const std::vector<uint8_t>& d, uint32_t full) { // under mx
    Head h = {key, (uint32_t)d.size(), (uint32_t)a, full, 0};
    if (pwrite64(fd, d.data(), d.size(), fend + sizeof h) != (ssize_t)d.size() || pwrite64(fd, &h, sizeof h, fend) != (ssize_t)sizeof h) return false;
    {
        std::lock_guard<std::mutex> l(km);
        known[key] = {fend + (int64_t)sizeof h, h.size, h.raw};
    }
    fend += sizeof h + d.size();
    return true;
}
static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static struct { // for the log: read, unpacked, waited for, found ready
    double read, zip, wait;
    int n, ready, late, lost;
    size_t bytes;
} cost;
static std::mutex rm; // the helpers read one after the other, a drive with a head or a slow bus likes that better
static int fdSoon = -1; // the helpers' own way to the file
static bool load(const Where& w, std::vector<uint8_t>& out, std::vector<uint8_t>& z, bool count) {
    std::vector<uint8_t>& to = w.raw ? z : out;
    double a = now();
    to.resize(w.size);
    {
        std::unique_lock<std::mutex> l(rm, std::defer_lock);
        if (!count) l.lock();
        if (pread64(count || fdSoon < 0 ? fd : fdSoon, to.data(), w.size, w.at) != (ssize_t)w.size) return false;
    }
    double b = now();
    bool ok = true;
    if (w.raw) {
        out.resize(w.raw);
        uLongf n = w.raw;
        ok = uncompress(out.data(), &n, z.data(), w.size) == Z_OK && n == w.raw;
    }
    if (count) cost.read += b - a, cost.zip += now() - b, cost.n++, cost.bytes += w.size;
    return ok;
}
// ---- reading ahead
struct Soon {
    std::vector<uint8_t> d;
    double t;
    enum { WANTED, READING, READY, FAILED } s;
};
static const size_t SOON = 40 << 20; // so much may lie ready
static std::unordered_map<uint64_t, std::shared_ptr<Soon>> soon;
static std::deque<uint64_t> wish, got;
static size_t soonSize;
static std::mutex sm;
static std::condition_variable sc, sd; // something to do, something done
static void* soonThread(void*) {
    pthread_setname_np(pthread_self(), "Textures");
    {
        std::lock_guard<std::mutex> l(mx);
        if (openFile() && fdSoon < 0) fdSoon = open(name.c_str(), O_RDONLY);
    }
    std::vector<uint8_t> z;
    for (;;) {
        std::shared_ptr<Soon> x;
        uint64_t key;
        {
            std::unique_lock<std::mutex> l(sm);
            for (;;) {
                // levels that the game leaves out do not block the place for ever
                while (!got.empty()) {
                    auto i = soon.find(got.front());
                    if (i != soon.end() && (now() - i->second->t < 20000 || i->second->s == Soon::READING)) break;
                    if (i != soon.end()) soonSize -= i->second->d.size(), soon.erase(i), cost.lost++;
                    got.pop_front();
                }
                if (!wish.empty() && soonSize < SOON) break;
                if (got.empty() && wish.empty()) sc.wait(l);
                else sc.wait_for(l, std::chrono::milliseconds(500));
            }
            key = wish.front();
            wish.pop_front();
            auto i = soon.find(key);
            if (i == soon.end() || i->second->s != Soon::WANTED) continue;
            x = i->second;
            x->s = Soon::READING;
            x->t = now();
            got.push_back(key);
        }
        Where w = {0, 0, 0};
        {
            std::lock_guard<std::mutex> l(km);
            auto i = known.find(key);
            if (i != known.end()) w = i->second;
        }
        bool ok = w.size && load(w, x->d, z, false);
        std::lock_guard<std::mutex> l(sm);
        x->s = ok ? Soon::READY : Soon::FAILED;
        x->t = now();
        soonSize += x->d.size();
        sd.notify_all();
    }
    return nullptr;
}
bool texSoon(const void* d) {
    static std::atomic<int> on{0}; // 1 yes, 2 no
    Note t;
    memcpy(&t, d, sizeof t);
    if (g_tex == TEX_NONE || memcmp(t.m, "IBTEXLVL", 8) || on == 2) return false;
    std::lock_guard<std::mutex> l(sm);
    if (!on) {
        char b[PROP_VALUE_MAX] = "";
        testProp("debug.ibl.ahead", b);
        int n = b[0] ? atoi(b) : 2;
        on = 2;
        for (pthread_t p; n > 0 && !pthread_create(&p, nullptr, soonThread, nullptr); n--) pthread_detach(p), on = 1;
        if (on == 2) return false;
    }
    auto& x = soon[t.key];
    if (x) return true;
    x = std::make_shared<Soon>();
    x->s = Soon::WANTED;
    x->t = now();
    wish.push_back(t.key);
    sc.notify_one();
    return true;
}
// Takes what lies ready. What is just being read is waited for, what is only on the list is read by the caller.
static bool take(uint64_t key, std::vector<uint8_t>& out) {
    std::unique_lock<std::mutex> l(sm);
    auto i = soon.find(key);
    if (i == soon.end()) return false;
    std::shared_ptr<Soon> x = i->second;
    if (x->s == Soon::WANTED) {
        soon.erase(i);
        cost.late++;
        return false;
    }
    double a = now();
    while (x->s == Soon::READING) sd.wait(l);
    cost.wait += now() - a;
    soon.erase(key);
    soonSize -= x->d.size();
    sc.notify_one();
    if (x->s != Soon::READY) return false;
    out.swap(x->d);
    cost.ready++;
    return true;
}
std::string texTimes() {
    char b[200];
    snprintf(b, sizeof b, "textures: %d ready (waited %.0f ms), %d read in the drawing thread (%d MB, read %.0f ms, unpacked %.0f ms, %d of them too late), %d not wanted", cost.ready,
        cost.wait, cost.n, (int)(cost.bytes >> 20), cost.read, cost.zip, cost.late, cost.lost);
    cost = {};
    return b;
}
static Note note(uint64_t key, int a) {
    Note t = {{0}, key, (uint32_t)a, {0, 0, 0}};
    memcpy(t.m, "IBTEXLVL", 8);
    return t;
}
bool texNote(const void* d, size_t n) { return n >= sizeof(Note) && !memcmp(d, "IBTEXLVL", 8); }
const void* texStored(const void* d, int& alpha, size_t& size) {
    Note t;
    memcpy(&t, d, sizeof t);
    static std::vector<uint8_t> out, z;
    auto i = openFile() ? known.find(t.key) : known.end();
    if (!take(t.key, out) && (i == known.end() || !load(i->second, out, z, true))) {
        LOG("texture level %llx missing", (unsigned long long)t.key);
        out.assign(out.size() ? out.size() : 16, 0);
    }
    // All levels and all sides of a texture need the same form. The colours are the same in both, the 8 bytes of the transparency before them are left
    // out or, for "opaque", added.
    if (alpha < 0) alpha = t.alpha;
    else if (alpha != (int)t.alpha) {
        static std::vector<uint8_t> x;
        static const uint8_t solid[2][8] = {{255, 255}, {255, 0x1D, 0x92, 0x49, 0x24, 0x92, 0x49, 0x24}};
        size_t n = out.size() / (t.alpha ? 16 : 8);
        x.resize(n * (alpha ? 16 : 8));
        for (size_t i = 0; i < n; i++)
            if (alpha) memcpy(&x[i * 16], solid[g_tex == TEX_ETC], 8), memcpy(&x[i * 16 + 8], &out[i * 8], 8);
            else memcpy(&x[i * 8], &out[i * 16 + 8], 8);
        size = x.size();
        return x.data();
    }
    size = out.size();
    return out.data();
}
// alpha: -1 decide by content, otherwise given
const void* texConvert(const void* d, size_t n, int w, int h, bool two, int& alpha, size_t& size) {
    static Work k;
    bool f = openFile();
    uint64_t key = keyOf(d, n, w, h, two);
    int a = alpha;
    if (a < 0) a = known.count(key + 1) ? 1 : known.count(key) ? 0 : -1;
    auto i = a < 0 ? known.end() : known.find(key + a);
    if (i == known.end() || !load(i->second, k.o, k.z, true)) {
        convert(d, w, h, two, a, k);
        if (f) {
            pack(k);
            store(key + a, a, k.z.empty() ? k.o : k.z, k.z.empty() ? 0 : (uint32_t)k.o.size());
        }
    }
    alpha = a;
    size = k.o.size();
    return k.o.data();
}
// ---- import
static uint32_t u32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static size_t bytes(int w, int h, bool two) { return (size_t)std::max(w, two ? 16 : 8) * std::max(h, 8) / (two ? 4 : 2); }
// A level is easy to find: flags, size, size again and its place in the file, which is right here. Its measures follow after the data.
int texPackage(uint8_t* p, size_t n, bool parts, std::vector<Hole>& holes, int64_t place[2], std::atomic<long long>& done, long long share) {
    if (g_tex == TEX_NONE || n < 64) return 0;
    Work k;
    struct New {
        uint64_t key;
        int alpha;
        bool raw;
        std::vector<uint8_t> d;
        uint32_t full;
    };
    std::vector<New> fresh;
    std::unordered_map<uint64_t, bool> mine;
    int count = 0, alpha = -1, lw = 0, lh = 0;
    size_t next = 0, told = 0;
    bool two = false, use = false;
    for (size_t q = 0; q + 24 < n; q++) {
        if (u32(p + q + 12) != q + 16) continue;
        size_t s = u32(p + q + 8), at = q + 16;
        if (s < 32 || s != u32(p + q + 4) || at + s + 8 > n) continue;
        int w = u32(p + at + s), h = u32(p + at + s + 4);
        if (w < 1 || h < 1 || w > 4096 || h > 4096 || (w & (w - 1)) || (h & (h - 1))) continue;
        if (q != next || w != std::max(lw / 2, 1) || h != std::max(lh / 2, 1)) { // the first level of a texture
            use = (s == bytes(w, h, false)) != (s == bytes(w, h, true)); // very small ones could be both, they stay as they are
            two = s == bytes(w, h, true);
            alpha = -1;
        }
        next = at + s + 8;
        lw = w, lh = h;
        if (use && s == bytes(w, h, two)) {
            uint64_t key = keyOf(p + at, s, w, h, two);
            bool have;
            {
                std::lock_guard<std::mutex> l(mx);
                if (!openFile()) return -1;
                if (alpha < 0) alpha = known.count(key + 1) || mine.count(key + 1) ? 1 : known.count(key) || mine.count(key) ? 0 : -1;
                have = alpha >= 0 && (known.count(key + alpha) || mine.count(key + alpha));
            }
            if (!have) {
                convert(p + at, w, h, two, alpha, k);
                pack(k);
                mine[key + alpha] = true;
                fresh.push_back({key + alpha, alpha, k.z.empty(), k.z.empty() ? k.o : k.z, (uint32_t)k.o.size()});
            }
            if (!parts) {
                Note t = note(key + alpha, alpha);
                memset(p + at, 0, s);
                memcpy(p + at, &t, sizeof t);
                if (s > 1024) holes.push_back({(uint32_t)(at + sizeof t), (uint32_t)(at + s)});
            }
            count++;
        }
        q = next - 1;
        done += (long long)((double)share * (next - told) / n);
        told = next;
    }
    std::lock_guard<std::mutex> l(mx);
    place[0] = fend;
    for (auto& i : fresh)
        if (!known.count(i.key) && !store(i.key, i.alpha, i.d, i.raw ? 0 : i.full)) return -1;
    place[1] = fend;
    return count;
}
bool texSync() {
    std::lock_guard<std::mutex> l(mx);
    return fd < 0 || !fsync(fd);
}
void texFinished() {
    std::lock_guard<std::mutex> l(mx);
    if (fd < 0) return;
    Index x = {{0}, fend, (uint32_t)known.size(), 0};
    memcpy(x.m, magic(), 8);
    std::vector<Line> v;
    for (auto& i : known) v.push_back({i.first, i.second});
    if (FILE* f = fopen(indexName().c_str(), "wb")) {
        bool ok = fwrite(&x, sizeof x, 1, f) == 1 && fwrite(v.data(), sizeof(Line), v.size(), f) == v.size();
        if (fclose(f) || !ok) unlink(indexName().c_str());
    }
    SAY("textures: %d levels, %d MB", (int)known.size(), (int)(fend >> 20));
}
