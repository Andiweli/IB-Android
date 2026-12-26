#include "packs.h"
#include "tex.h"
#include <atomic>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <memory>
const char packMagic[9] = "IBPACK1\n";
struct Pack {
    int64_t size;
    std::vector<Hole> h;
    std::vector<uint32_t> gone; // how much is left out before hole i
};
typedef std::shared_ptr<Pack> PackP;
static std::mutex mx;
static std::map<std::string, PackP> known; // null: a usual file
struct Open {
    PackP p;
    int64_t at;
};
static Open* fds[1024];
static bool isPack(const char* n) {
    size_t l = strlen(n);
    return l > 4 && !strcasecmp(n + l - 4, ".xxx");
}
static PackP look(int fd) {
    struct stat s;
    PackEnd e;
    if (fstat(fd, &s) || s.st_size < (off_t)sizeof e || pread64(fd, &e, sizeof e, s.st_size - sizeof e) != (ssize_t)sizeof e || memcmp(e.m, packMagic, 8)) return nullptr;
    PackP p = std::make_shared<Pack>();
    p->size = e.size;
    p->h.resize(e.holes);
    size_t n = e.holes * sizeof(Hole);
    if (n + sizeof e > (size_t)s.st_size || pread64(fd, p->h.data(), n, s.st_size - sizeof e - n) != (ssize_t)n) return nullptr;
    uint32_t g = 0;
    for (auto& h : p->h) {
        p->gone.push_back(g);
        g += h.to - h.from;
    }
    return p;
}
static PackP find(const char* path, int fd) {
    std::lock_guard<std::mutex> l(mx);
    auto i = known.find(path);
    if (i != known.end()) return i->second;
    int f = fd >= 0 ? fd : open(path, O_RDONLY);
    if (f < 0) return nullptr;
    PackP p = look(f);
    if (fd < 0) close(f);
    return known[path] = p;
}
int64_t packSize(const char* path) {
    PackP p = isPack(path) ? find(path, -1) : nullptr;
    return p ? p->size : -1;
}
void packOpen(int fd, const char* path) {
    if (fd < 0 || fd >= 1024 || !isPack(path)) return;
    if (PackP p = find(path, fd)) fds[fd] = new Open{p, 0};
}
void packClose(int fd) {
    if (fd < 0 || fd >= 1024 || !fds[fd]) return;
    delete fds[fd];
    fds[fd] = nullptr;
}
static Open* of(int fd) { return fd >= 0 && fd < 1024 ? fds[fd] : nullptr; }
int64_t packSize(int fd) {
    Open* o = of(fd);
    return o ? o->p->size : -1;
}
static std::atomic<int> rn, rkb, rus;
static int64_t us() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
std::string packTimes() {
    char b[100];
    snprintf(b, sizeof b, "packages: %d reads, %d MB, %d ms; ", rn.exchange(0), rkb.exchange(0) >> 10, rus.exchange(0) / 1000);
    return b;
}
static ssize_t readAt(int fd, const Pack& p, char* d, size_t n, int64_t at) {
    if (at < 0) return errno = EINVAL, -1;
    if (at >= p.size) return 0;
    if ((int64_t)n > p.size - at) n = (size_t)(p.size - at);
    size_t got = 0;
    // the first hole that ends after this place
    size_t i = std::upper_bound(p.h.begin(), p.h.end(), (uint32_t)at, [](uint32_t a, const Hole& h) { return a < h.to; }) - p.h.begin();
    while (got < n) {
        uint32_t x = (uint32_t)(at + got);
        if (i < p.h.size() && x >= p.h[i].from) {
            size_t k = std::min(n - got, (size_t)(p.h[i].to - x));
            memset(d + got, 0, k);
            got += k;
            i++;
            continue;
        }
        size_t k = i < p.h.size() ? std::min(n - got, (size_t)(p.h[i].from - x)) : n - got;
        uint32_t gone = i < p.h.size() ? p.gone[i] : p.h.empty() ? 0 : p.gone.back() + p.h.back().to - p.h.back().from;
        int64_t t = us();
        ssize_t r = pread64(fd, d + got, k, x - gone);
        rn++, rkb += (int)(k >> 10), rus += (int)(us() - t);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && !got) return -1;
        if (r <= 0) break;
        got += r;
    }
    // before every hole lies the note of a texture (32 bytes, tex.cpp)
    for (auto h = std::lower_bound(p.h.begin(), p.h.end(), (uint32_t)at + 32, [](const Hole& h, uint32_t a) { return h.from < a; });
         h != p.h.end() && h->from <= at + (int64_t)got; h++) {
        texSoon(d + (h->from - 32 - at));
        // The small levels behind it have a note but no hole. A level: 8 bytes, its size, its place in the file, itself, width and height.
        static const bool small = [] {
            char b[PROP_VALUE_MAX] = "";
            testProp("debug.ibl.small", b);
            return b[0] != '0';
        }();
        for (int64_t q = (int64_t)h->to + 8 - at; small && q + 48 <= (int64_t)got;) {
            uint32_t v[2];
            memcpy(v, d + q + 8, 8);
            if (v[1] != q + at + 16 || v[0] < 32 || v[0] > 1024 || !texSoon(d + q + 16)) break;
            q += 16 + v[0] + 8;
        }
    }
    return got;
}
ssize_t packRead(int fd, void* p, size_t n) {
    Open* o = of(fd);
    if (!o) return read(fd, p, n);
    ssize_t r = readAt(fd, *o->p, (char*)p, n, o->at);
    if (r > 0) o->at += r;
    return r;
}
ssize_t packReadAt(int fd, void* p, size_t n, int64_t at) {
    Open* o = of(fd);
    return o ? readAt(fd, *o->p, (char*)p, n, at) : pread64(fd, p, n, at);
}
int64_t packSeek(int fd, int64_t to, int how) {
    Open* o = of(fd);
    if (!o) return lseek64(fd, to, how);
    int64_t x = to + (how == SEEK_CUR ? o->at : how == SEEK_END ? o->p->size : 0);
    if (x < 0) return errno = EINVAL, -1;
    return o->at = x;
}
