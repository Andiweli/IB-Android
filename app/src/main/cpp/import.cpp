// First start: reads the IPA (iOS 1.4.3), checks it and stores the game files. The packages are changed on the way: their textures get the form this
// device needs (tex.cpp).
#include "tex.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <algorithm>
#include <condition_variable>
#include <jni.h>
#include <zlib.h>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
typedef std::vector<uint8_t> Bytes;
// results, the texts are in strings.xml (import_error_<n>)
enum {
    OK = 0,
    RUNNING = 1,
    NOT_IPA = 2,
    OTHER_GAME = 3,
    OTHER_VERSION = 4,
    ENCRYPTED = 5,
    DAMAGED = 6,
    NO_SPACE = 7,
    WRITE_FAILED = 8,
    NOT_LOCAL = 9
};
static std::atomic<int> result{OK};
static std::atomic<long long> doneB, totalB;
struct Entry {
    std::string name;
    uint32_t crc, csize, size, off;
    int method;
};
static bool rd(int fd, void* p, size_t n, off64_t at) {
    uint8_t* b = (uint8_t*)p;
    while (n) {
        ssize_t r = pread64(fd, b, n, at);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return false;
        }
        b += r;
        n -= r;
        at += r;
    }
    return true;
}
static uint32_t u16(const uint8_t* p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t* p) { return u16(p) | u16(p + 2) << 16; }
static int listZip(int fd, std::vector<Entry>& v) {
    off64_t n = lseek64(fd, 0, SEEK_END);
    if (n < 0) return NOT_LOCAL;
    if (n < 100) return NOT_IPA;
    size_t t = n < 66000 ? (size_t)n : 66000;
    Bytes b(t);
    if (!rd(fd, b.data(), t, n - t)) return NOT_LOCAL;
    long e = -1;
    for (long i = (long)t - 22; i >= 0; i--)
        if (u32(&b[i]) == 0x06054b50) {
            e = i;
            break;
        }
    if (e < 0) return NOT_IPA;
    uint32_t cnt = u16(&b[e + 10]), sz = u32(&b[e + 12]), at = u32(&b[e + 16]);
    if (at == 0xffffffff || (off64_t)at + sz > n) return NOT_IPA;
    Bytes c(sz);
    if (!rd(fd, c.data(), sz, at)) return DAMAGED;
    size_t p = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        if (p + 46 > sz || u32(&c[p]) != 0x02014b50) return DAMAGED;
        uint32_t l = u16(&c[p + 28]);
        if (p + 46 + l > sz) return DAMAGED;
        v.push_back({std::string((char*)&c[p + 46], l), u32(&c[p + 16]), u32(&c[p + 20]), u32(&c[p + 24]), u32(&c[p + 42]), (int)u16(&c[p + 10])});
        p += 46 + l + u16(&c[p + 30]) + u16(&c[p + 32]);
    }
    return OK;
}
static int noWrite() { return errno == ENOSPC ? NO_SPACE : WRITE_FAILED; }
static int put(int o, const uint8_t* b, size_t n) {
    while (n) {
        ssize_t r = write(o, b, n);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return noWrite();
        }
        b += r;
        n -= r;
    }
    return OK;
}
static int writeFile(const std::string& f, const void* b, size_t n) {
    int o = open(f.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (o < 0) return noWrite();
    int r = put(o, (const uint8_t*)b, n);
    if (close(o) && !r) r = noWrite();
    return r;
}
// Unpacks one entry into the file o, or into mem when o is -1. quiet: does not count for the progress
static int unpack(int fd, const Entry& e, int o, Bytes* mem, bool quiet = false) {
    uint8_t h[30];
    if (!rd(fd, h, 30, e.off) || u32(h) != 0x04034b50) return DAMAGED;
    off64_t at = (off64_t)e.off + 30 + u16(h + 26) + u16(h + 28);
    if (e.method && e.method != 8) return DAMAGED;
    const size_t N = 256 << 10;
    Bytes in(N), out(e.method ? N : 0);
    uint32_t left = e.csize, crc = crc32(0, nullptr, 0), got = 0;
    z_stream z;
    memset(&z, 0, sizeof z);
    if (e.method && inflateInit2(&z, -15) != Z_OK) return DAMAGED;
    int r = OK, zr = Z_OK;
    auto give = [&](const uint8_t* b, size_t n) -> int {
        got += n;
        if (got > e.size) return DAMAGED;
        crc = crc32(crc, b, n);
        if (mem) {
            mem->insert(mem->end(), b, b + n);
            return OK;
        }
        return put(o, b, n);
    };
    while (left && !r) {
        size_t n = left < N ? left : N;
        if (!rd(fd, in.data(), n, at)) {
            r = DAMAGED;
            break;
        }
        at += n;
        left -= n;
        if (!e.method) r = give(in.data(), n);
        else {
            z.next_in = in.data();
            z.avail_in = n;
            while (!r && zr != Z_STREAM_END) {
                z.next_out = out.data();
                z.avail_out = N;
                zr = inflate(&z, Z_NO_FLUSH);
                if (zr != Z_OK && zr != Z_STREAM_END && zr != Z_BUF_ERROR) {
                    r = DAMAGED;
                    break;
                }
                size_t k = N - z.avail_out;
                if (k) r = give(out.data(), k);
                if (!z.avail_in && z.avail_out) break;
            }
        }
        if (!quiet) doneB += n;
    }
    if (e.method) inflateEnd(&z);
    if (!r && (got != e.size || crc != e.crc || (e.method && zr != Z_STREAM_END))) r = DAMAGED;
    return r;
}
// A file of an interrupted import that is already complete need not be unpacked again.
static bool there(const std::string& f, const Entry& e) {
    struct stat s;
    if (stat(f.c_str(), &s) || s.st_size != (off_t)e.size) return false;
    int fd = open(f.c_str(), O_RDONLY);
    if (fd < 0) return false;
    Bytes b(256 << 10);
    uint32_t c = crc32(0, nullptr, 0);
    ssize_t n;
    while ((n = read(fd, b.data(), b.size())) > 0) c = crc32(c, b.data(), n);
    close(fd);
    return !n && c == e.crc;
}
// The program itself: the half of the file for this kind of process, right version, not encrypted, code unchanged (the patches and addresses belong
// to exactly this code). Only that half is kept.
#ifdef __aarch64__
static const char PROGRAM[] = "SwordGame64"; // the 32 bit half has the plain name, both can lie side by side
static const uint32_t MACHO = 0xfeedfacf, CPU = 0x0100000c, HEAD = 32, SEGMENT = 0x19, SECTIONS = 72, SECTION = 80, SIZE = 40, PLACE = 48, LOCKED = 0x2c, CODE = 0xe2d3aca8;
#else
static const char PROGRAM[] = "SwordGame";
static const uint32_t MACHO = 0xfeedface, CPU = 12, HEAD = 28, SEGMENT = 1, SECTIONS = 56, SECTION = 68, SIZE = 36, PLACE = 40, LOCKED = 0x21, CODE = 0xb6428664;
#endif
static int checkBinary(Bytes& b) {
    if (b.size() < 4096) return OTHER_VERSION;
    auto be = [&](size_t p) { return (uint32_t)b[p] << 24 | b[p + 1] << 16 | b[p + 2] << 8 | b[p + 3]; };
    if (be(0) == 0xcafebabe) {
        uint32_t n = be(4);
        size_t at = 0, len = 0;
        for (uint32_t i = 0; i < n && i < 8; i++)
            if (be(8 + i * 20) == CPU) {
                at = be(16 + i * 20);
                len = be(20 + i * 20);
            }
        if (!len || at + len > b.size()) return OTHER_VERSION;
        memmove(b.data(), b.data() + at, len);
        b.resize(len);
    }
    if (u32(&b[0]) != MACHO || u32(&b[4]) != CPU) return OTHER_VERSION;
    size_t p = HEAD;
    uint32_t n = u32(&b[16]);
    int r = OTHER_VERSION;
    for (uint32_t i = 0; i < n && p + SECTIONS < b.size(); i++) {
        uint32_t c = u32(&b[p]), l = u32(&b[p + 4]);
        if (c == LOCKED && u32(&b[p + 16])) return ENCRYPTED;
        if (c == SEGMENT)
            for (size_t z = p + SECTIONS; z + SECTION <= p + l && z + SECTION <= b.size(); z += SECTION)
                if (!memcmp(&b[z], "__text\0", 7)) {
                    size_t f = u32(&b[z + PLACE]), s = u32(&b[z + SIZE]);
                    if (f + s > b.size()) return DAMAGED;
                    if ((uint32_t)crc32(crc32(0, nullptr, 0), &b[f], s) == CODE) r = OK;
                }
        p += l;
    }
    return r;
}
// What this graphics chip can read. It has to be asked: a small surface of our own, gone again afterwards.
static TexKind chip(const std::string& dir) {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(d, nullptr, nullptr)) return TEX_NONE;
    const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE}, size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE},
                 three[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, two[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLConfig c;
    EGLint n = 0;
    if (!eglChooseConfig(d, want, &c, 1, &n) || !n) return TEX_NONE;
    EGLSurface s = eglCreatePbufferSurface(d, c, size);
    EGLContext x = eglCreateContext(d, c, EGL_NO_CONTEXT, three);
    if (x == EGL_NO_CONTEXT) x = eglCreateContext(d, c, EGL_NO_CONTEXT, two);
    TexKind k = TEX_NONE;
    if (eglMakeCurrent(d, s, s, x)) {
        const char* v = (const char*)glGetString(GL_VERSION);
        k = texKind((const char*)glGetString(GL_EXTENSIONS), v && strstr(v, "OpenGL ES 3"), dir);
        SAY("import: %s, %s, textures %d", glGetString(GL_RENDERER), v, k);
    }
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (x != EGL_NO_CONTEXT) eglDestroyContext(d, x);
    if (s != EGL_NO_SURFACE) eglDestroySurface(d, s);
    return k;
}
// Several packages are in memory at once, but only as many as fit.
static struct Room {
    std::mutex m;
    std::condition_variable c;
    long long most, used = 0;
    void take(long long n) {
        std::unique_lock<std::mutex> l(m);
        while (used && used + n > most) c.wait(l);
        used += n;
    }
    void give(long long n) {
        std::lock_guard<std::mutex> l(m);
        used -= n;
        c.notify_all();
    }
} room;
static bool isPackage(const std::string& n) { return n.size() > 4 && !n.compare(n.size() - 4, 4, ".xxx"); }
// One package with its textures converted. It gets its name when it is complete, so what is there is never half a file.
static int package(int fd, const Entry& e, const std::string& to) {
    room.take(e.size);
    Bytes b;
    b.reserve(e.size);
    int r = unpack(fd, e, -1, &b);
    std::vector<Hole> holes;
    int64_t place[2] = {0, 0};
    if (!r) {
        int k = texPackage(b.data(), b.size(), !e.name.compare(0, 18, "CookedIPhone/B_Wp_"), holes, place, doneB, e.csize);
        if (k < 0) r = noWrite();
        if (k > 0 && !texSync()) r = noWrite();
    }
    std::string t = to + ".part";
    int o = r ? -1 : open(t.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (!r && o < 0) r = noWrite();
    size_t at = 0;
    for (size_t i = 0; !r && i <= holes.size(); i++) {
        size_t end = i < holes.size() ? holes[i].from : b.size();
        r = put(o, &b[at], end - at);
        if (i < holes.size()) at = holes[i].to;
    }
    if (!r && !holes.empty()) {
        PackEnd z = {{0}, b.size(), (uint32_t)holes.size(), 0, place[0], place[1]};
        memcpy(z.m, packMagic, 8);
        r = put(o, (const uint8_t*)holes.data(), holes.size() * sizeof(Hole));
        if (!r) r = put(o, (const uint8_t*)&z, sizeof z);
    }
    if (!r && fsync(o)) r = noWrite();
    if (o >= 0 && close(o) && !r) r = noWrite();
    if (!r && rename(t.c_str(), to.c_str())) r = noWrite();
    Bytes().swap(b);
    room.give(e.size);
    return r;
}
static bool skip(const std::string& n) {
    auto pre = [&](const char* s) { return n.compare(0, strlen(s), s) == 0; };
    auto suf = [&](const char* s) { return n.size() > strlen(s) && n.compare(n.size() - strlen(s), strlen(s), s) == 0; };
    // The shader file for the PC has to stay, the engine stops at the start without it.
    return pre("_CodeSignature") || pre("SC_Info") || n == "iTunesArtwork" || (pre("Icon") && suf(".png")) ||
           pre("Default-") || pre("AppIcon");
}
// Complete or not there at all: an update writes it into a finished import.
static int writeProgram(const std::string& to, const Bytes& b) {
    std::string t = to + ".part";
    int o = open(t.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (o < 0) return noWrite();
    int r = put(o, b.data(), b.size());
    if (!r && fsync(o)) r = noWrite();
    if (close(o) && !r) r = noWrite();
    if (!r && rename(t.c_str(), to.c_str())) r = noWrite();
    if (r) unlink(t.c_str());
    return r;
}
// more: the data are there already, only the program for this kind of process is missing
static int run(int fd, const std::string& dir, bool more) {
    std::vector<Entry> all, v;
    int r = listZip(fd, all);
    if (r) return r;
    std::string app;
    for (auto& e : all)
        if (e.name.compare(0, 8, "Payload/") == 0 && e.name.size() > 15 && e.name.compare(e.name.size() - 15, 15, ".app/Info.plist") == 0 &&
            e.name.find('/', 8) == e.name.size() - 11)
            app = e.name.substr(0, e.name.size() - 10);
    if (app.empty()) return NOT_IPA;
    long long total = 0, need = 0;
    const Entry* bin = nullptr;
    bool info = false;
    for (auto& e : all) {
        if (e.name.compare(0, app.size(), app) || e.name.back() == '/') continue;
        std::string n = e.name.substr(app.size());
        if (n.find("..") != n.npos || n[0] == '/') return NOT_IPA;
        if (skip(n)) continue;
        if (n == "Info.plist") {
            Bytes b;
            if (unpack(fd, e, -1, &b, true)) return DAMAGED;
            std::string s((char*)b.data(), b.size());
            if (s.find("com.chairentertainment.birthright") == s.npos) return OTHER_GAME;
            if (s.find("1.4.3") == s.npos) return OTHER_VERSION;
            info = true;
        }
        Entry x = e;
        x.name = n;
        v.push_back(x);
        total += isPackage(n) ? 2ll * e.csize : e.csize; // unpacking and converting
        need += e.size + 4096;
    }
    for (auto& e : v)
        if (e.name == "SwordGame") bin = &e;
    if (!info || !bin) return OTHER_GAME;
    Bytes code;
    code.reserve(bin->size);
    if (unpack(fd, *bin, -1, &code, true)) return DAMAGED;
    if ((r = checkBinary(code))) return r;
    std::string out = dir + "/SwordGame.app";
    if (more) return writeProgram(out + "/" + PROGRAM, code);
    unlink((dir + "/import.ok").c_str());
    mkdir(out.c_str(), 0777);
    // An import that was broken off goes on where it was, but only with files of the same kind.
    g_tex = chip(dir);
    std::string mark = dir + "/import.part", now = "6 " + std::to_string(g_tex);
    char was[16] = "";
    if (FILE* f = fopen(mark.c_str(), "rb")) {
        was[fread(was, 1, 15, f)] = 0;
        fclose(f);
    }
    bool resume = now == was;
    if (!resume) {
        unlink((dir + "/textures.bin").c_str());
        unlink((dir + "/textures.idx").c_str());
        // packages of an earlier import point into the old texture file and would later count as done
        for (auto& e : v)
            if (isPackage(e.name)) unlink((out + "/" + e.name).c_str());
        if ((r = writeFile(mark, now.data(), now.size()))) return r;
    }
    texUse(dir + "/textures.bin");
    // what is there already is replaced and counts as free
    long long have = 0;
    if (g_tex != TEX_NONE) need = 1080ll << 20; // the converted textures take less room than the originals
    need += 50ll << 20;
    struct stat s;
    for (auto& e : v)
        if (!stat((out + "/" + e.name).c_str(), &s)) have += s.st_size;
    if (!stat((dir + "/textures.bin").c_str(), &s)) have += s.st_size;
    struct statvfs f;
    if (!statvfs(dir.c_str(), &f)) {
        long long fr = (long long)f.f_bavail * f.f_frsize;
        SAY("import: %lld MB free, %lld MB there, %lld MB needed", fr >> 20, have >> 20, need >> 20);
        if (fr + have < need) return NO_SPACE;
    }
    if ((r = writeProgram(out + "/" + PROGRAM, code))) return r;
    Bytes().swap(code);
    totalB = total;
    std::set<std::string> dirs;
    for (auto& e : v)
        for (size_t p = 0; (p = e.name.find('/', p)) != e.name.npos; p++) {
            std::string d = out + "/" + e.name.substr(0, p);
            if (dirs.insert(d).second) mkdir(d.c_str(), 0777);
        }
    // the largest first, so that all threads are done at the same time
    std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) { return a.size > b.size; });
    long long ram = (long long)sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE);
    room.most = std::min(ram / 6, 400ll << 20);
    std::atomic<size_t> next{0};
    std::atomic<int> bad{OK};
    auto work = [&] {
        size_t k;
        while (!bad && (k = next++) < v.size()) {
            const Entry& e = v[k];
            if (e.name == "SwordGame") {
                doneB += e.csize;
                continue;
            }
            std::string to = out + "/" + e.name;
            bool pack = isPackage(e.name);
            struct stat s;
            if (resume && (pack ? !stat(to.c_str(), &s) && (s.st_size == (off_t)e.size || packSize(to.c_str()) == e.size) : there(to, e))) {
                doneB += pack ? 2ll * e.csize : e.csize;
                continue;
            }
            int r;
            if (pack) r = package(fd, e, to);
            else {
                int o = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
                r = o < 0 ? noWrite() : unpack(fd, e, o, nullptr);
                if (!r && e.size > 1 << 20 && fsync(o)) r = noWrite();
                if (o >= 0 && close(o) && !r) r = noWrite();
            }
            if (r) {
                SAY("import: %s failed (%d)", e.name.c_str(), r);
                int z = OK;
                bad.compare_exchange_strong(z, r);
            }
        }
    };
    std::vector<std::thread> others;
    long cores = sysconf(_SC_NPROCESSORS_CONF);
    for (long i = 1; i < std::min(std::max(cores, 2l), 8l); i++) others.emplace_back(work);
    work();
    for (auto& t : others) t.join();
    if (bad) return bad;
    texFinished();
    static const char ok[] = "1.4.3 2\n";
    if ((r = writeFile(dir + "/import.ok", ok, sizeof ok - 1))) return r;
    unlink(mark.c_str());
    return OK;
}
#define J(r, n) extern "C" JNIEXPORT r JNICALL Java_com_ast_infinityblade_ImportActivity_##n
J(void, nStart)(JNIEnv* e, jclass, jint fd, jstring dir, jboolean more) {
    if (result == RUNNING) {
        close(fd);
        return;
    }
    const char* c = e->GetStringUTFChars(dir, nullptr);
    std::string d = c;
    e->ReleaseStringUTFChars(dir, c);
    result = RUNNING;
    doneB = 0;
    totalB = 0;
    std::thread([fd, d, more] {
        timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        int r = run(fd, d, more);
        close(fd);
        clock_gettime(CLOCK_MONOTONIC, &b);
        SAY("import result %d after %ld s", r, (long)(b.tv_sec - a.tv_sec));
        result = r;
    }).detach();
}
J(jint, nResult)(JNIEnv*, jclass) { return result; }
J(jint, nPermille)(JNIEnv*, jclass) {
    long long t = totalB;
    return t ? (jint)(doneB * 1000 / t) : 0;
}
