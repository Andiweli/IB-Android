// Reads and writes the variables of the game's script objects by name (Unreal Engine 3, layout of version 1.4.3). Game thread only.
#pragma once
#include "hsa.h"
typedef uint32_t* Obj; // UObject: +40 outer, +44 name, +52 class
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
