#pragma once
#include <windows.h>
#include <array>
#include <chrono>
#include <string>

namespace hosting {
constexpr unsigned limit=4;
constexpr char full[]="4 LOBBIES ON THIS PC";

// Named events are lifetime tokens only. Windows atomically creates each
// slot and drops the handle even if the game exits without leaving EOS.
class Slot {
    HANDLE handle{};
public:
    Slot()=default;
    Slot(const Slot&)=delete;
    Slot& operator=(const Slot&)=delete;
    ~Slot(){release();}
    void release(){
        if(handle) CloseHandle(handle);
        handle=nullptr;
    }
    bool acquire(const char* prefix="Global\\BLCKONLINE-Host-v1-"){
        if(handle) return true;
        for(unsigned i=0;i<limit;++i){
            auto name=std::string(prefix)+std::to_string(i);
            HANDLE h=CreateEventA(nullptr,TRUE,FALSE,name.c_str());
            if(!h) continue;
            if(GetLastError()!=ERROR_ALREADY_EXISTS){handle=h;return true;}
            CloseHandle(h);
        }
        return false;
    }
};

// Bound discovery traffic independently of gameplay packets. Only short-lived
// counters in memory, with a cap even when many senders share the LAN.
struct Discovery {
    using Clock=std::chrono::steady_clock;
    struct Counter { unsigned address=0,count=0; };
    std::array<Counter,32> sources{};
    Clock::time_point end{};
    unsigned total=0;
    bool allow(unsigned address,Clock::time_point now){
        if(!address) return false;
        if(now>=end){sources={};total=0;end=now+std::chrono::seconds(1);}
        if(total>=64) return false;
        for(auto& s:sources){
            if(s.address && s.address!=address) continue;
            if(s.count>=8) return false;
            s.address=address;
            ++s.count;
            ++total;
            return true;
        }
        return false;
    }
};
}
