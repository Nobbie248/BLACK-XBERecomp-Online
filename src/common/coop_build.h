#pragma once
#ifdef Black_EXPORTS
#include "build_info.h"
#else
// Standalone network tests do not use the game's CMake target.
#define BLACK_COOP_BUILD "54455354"
#define BLACK_COOP_ID 0x54455354u
#endif
namespace coopbuild {
constexpr unsigned id=BLACK_COOP_ID;
static_assert(id!=0);
constexpr char warning[]="VERSION MISMATCH";
}
