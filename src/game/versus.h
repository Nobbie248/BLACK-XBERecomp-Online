#pragma once
#include "kernel/kernel.h"
#include <cmath>
#include <filesystem>
#include <fstream>

// Local arena test only. Redirect this unit in the Xbox virtual filesystem
// while it is playing. The disc, profile and normal campaign are unchanged.
namespace arena {
bool start(X86Context ctx);
inline constexpr char source[]=R"(\Device\CdRom0\levels\level_00\Unit_01.bin)";
inline constexpr char map[]=R"(\Device\Harddisk0\Partition3\Versus\pvp1.bin)";
inline bool active=false;
inline bool entered=false;
inline unsigned ticks=0;
inline bool customSpawn=false;
inline float spawn[3]{};

inline bool available() {
    std::error_code ec;
    return std::filesystem::file_size(kernel::ResolvePath(map,0),ec)==10526464 && !ec;
}
inline bool mount() {
    if(active || !available() || !kernel::QuerySymbolicLink(source).empty()) return false;
    if(!kernel::CreateSymbolicLink(source,map)) return false;
    if(kernel::ResolvePath(R"(D:\levels\level_00\Unit_01.bin)",0)!=kernel::ResolvePath(map,0)) {
        kernel::DeleteSymbolicLink(source);
        return false;
    }
    std::ifstream point(kernel::ResolvePath(map,0)+".spawn");
    customSpawn=bool(point>>spawn[0]>>spawn[1]>>spawn[2]);
    for(float value:spawn) {
        if(!std::isfinite(value) || std::abs(value)>=1000.f) customSpawn=false;
    }
    entered=false;
    ticks=0;
    active=true;
    return true;
}
inline void leave() {
    if(active) kernel::DeleteSymbolicLink(source);
    active=entered=false;
}
}
