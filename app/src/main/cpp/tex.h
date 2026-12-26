// The game's PVRTC textures in a form the graphics chip of the device knows
#pragma once
#include "hsa.h"
#include "packs.h"
#include <atomic>
#include <mutex>
enum TexKind {
    TEX_NONE, // left as they are: PVRTC in hardware, or unpacked to 32 bits per pixel while playing
    TEX_DXT,  // DXT1/DXT5: Tegra, Adreno and most chips of TV boxes with Intel or Nvidia
    TEX_ETC   // ETC2: every other chip with OpenGL ES 3
};
extern TexKind g_tex;
TexKind texKind(const char* extensions, bool es3, const std::string& dir); // what suits this chip
unsigned texFormat(int alpha);
// encoders: 4 or, with alpha, 8 bits per pixel
size_t texSize(int w, int h, bool alpha);
void dxtEncode(const uint32_t* in, int w, int h, bool alpha, uint8_t* out);
void etcEncode(const uint32_t* in, int w, int h, bool alpha, uint8_t* out);
bool pvrtcDecode(const void* data, int w, int h, bool two, uint32_t* out);
// while playing: the caller holds texLock, the result is valid until the next call
std::mutex& texLock();
bool texNote(const void* d, size_t n);
const void* texStored(const void* d, int& alpha, size_t& size); // alpha: -1 as it is stored, otherwise the form that is wanted
const void* texConvert(const void* d, size_t n, int w, int h, bool two, int& alpha, size_t& size);
// The game has read a stretch of a package: the notes in it say which textures it wants next. They are fetched and unpacked beside its own work.
bool texSoon(const void* note); // false: this is no note
std::string texTimes(); // what the textures cost since the last call
// Import: converts the textures of one package in memory. Each leaves a note there and a hole after it that need not be written. place: from
// where to where they are in textures.bin, the ones of a package follow each other.
void texUse(const std::string& file); // where the converted textures are
// parts: the game puts the look of the player together from the textures of what he wears, so there the originals also stay.
int texPackage(uint8_t* p, size_t n, bool parts, std::vector<Hole>& holes, int64_t place[2], std::atomic<long long>& done, long long share); // how many
bool texSync();     // everything converted so far is on the disk
void texFinished(); // the table of contents for a quick start
