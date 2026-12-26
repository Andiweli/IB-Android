// Reads and writes the variables of the game's script objects by name (Unreal Engine 3, layout of version 1.4.3). Game thread only.
#pragma once
#include "hsa.h"
typedef uint32_t* Obj; // any object of the engine
// Where the parts of an object lie, 32 and 64 bit
#ifdef __aarch64__
enum { AT_FLAGS = 20, AT_OUTER = 64, AT_NAME = 72, AT_CLASS = 80, AT_NEXT = 96, AT_SUPER = 104, AT_FIRST = 112, AT_SIZE = 108, AT_OFFSET = 124, AT_KIND = 184, PLAYERS = 1672 };
#else
enum { AT_FLAGS = 12, AT_OUTER = 40, AT_NAME = 44, AT_CLASS = 52, AT_NEXT = 60, AT_SUPER = 64, AT_FIRST = 68, AT_SIZE = 68, AT_OFFSET = 84, AT_KIND = 116, PLAYERS = 1148 };
#endif
template <class T> static inline T part(const uint32_t* o, int at) { return *(const T*)((const char*)o + at); }
// UObject
static inline uint32_t flagsOf(const uint32_t* o) { return part<uint32_t>(o, AT_FLAGS); } // the upper half
static inline Obj outerOf(const uint32_t* o) { return part<Obj>(o, AT_OUTER); }
static inline uint32_t nameOf(const uint32_t* o) { return part<uint32_t>(o, AT_NAME); }
static inline uint32_t numberOf(const uint32_t* o) { return part<uint32_t>(o, AT_NAME + 4); }
static inline Obj typeOf(const uint32_t* o) { return part<Obj>(o, AT_CLASS); }
static inline uptr* methodsOf(const uint32_t* o) { return *(uptr**)o; }
// UStruct: the one it is made from, its first member. UField: the next member
static inline Obj superOf(const uint32_t* o) { return part<Obj>(o, AT_SUPER); }
static inline Obj firstOf(const uint32_t* o) { return part<Obj>(o, AT_FIRST); }
static inline Obj nextOf(const uint32_t* o) { return part<Obj>(o, AT_NEXT); }
// UProperty: bytes it needs, place in the object, type of a structure or bit of a bool
static inline uint32_t sizeOf(const uint32_t* p) { return part<uint32_t>(p, AT_SIZE); }
static inline uint32_t placeOf(const uint32_t* p) { return part<uint32_t>(p, AT_OFFSET); }
static inline Obj structOf(const uint32_t* p) { return part<Obj>(p, AT_KIND); }
static inline uint32_t bitOf(const uint32_t* p) { return part<uint32_t>(p, AT_KIND); }
static inline char* gameEngine() { return *(char**)image(ADDR(0xa010b0, 0x100cc2bc8)); } // GEngine, the address is in UEngine::execGetEngine
static inline Obj firstPlayer() { // UEngine: the list of the players
    char* e = gameEngine();
    return e && *(int*)(e + PLAYERS + sizeof(void*)) > 0 ? **(Obj**)(e + PLAYERS) : nullptr;
}
std::string scriptName(uint32_t i, uint32_t n); // script.cpp
std::string objectName(const uint32_t* o);
std::string className2(const uint32_t* o);
// UProperty of a class or structure, null when there is none of this name
uint32_t* findProp(Obj type, const char* name);
struct Array {
    char* data;
    int num, max;
};
Obj player();     // the player controller SwordPC, null before the first map
bool playerExec(const char* command); // a console command of the player, at once
