// The game's packages as the import stores them: without the textures, which are in a file of their own. The game sees the original file, what was
// left out reads as zeros. (Files with holes would do the same, but the file systems of USB drives do not know them.)
#pragma once
#include "hsa.h"
#include <string>
#include <sys/types.h>
struct Hole { // a stretch that is not stored
    uint32_t from, to;
};
// The file: what is left of the package, then the holes, then this
struct PackEnd {
    char m[8];
    uint64_t size; // of the original
    uint32_t holes, r;
    int64_t texFrom, texTo; // where most of its textures are in textures.bin
};
extern const char packMagic[9];
int64_t packSize(const char* path); // the original size, -1: a usual file
void packOpen(int fd, const char* path);
void packClose(int fd);
ssize_t packRead(int fd, void* p, size_t n);
ssize_t packReadAt(int fd, void* p, size_t n, int64_t at);
int64_t packSeek(int fd, int64_t to, int how);
int64_t packSize(int fd); // -1: a usual file
std::string packTimes(); // for the log: what reading cost since the last call
