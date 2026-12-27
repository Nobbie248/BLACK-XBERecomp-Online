#include "../src/common/hosting.h"
#include <cassert>
#include <cstdio>
int main(int argc,char** argv){
    if(argc>1){
        hosting::Slot host;
        if(!host.acquire(argv[1]))return 4;
        assert(host.acquire(argv[1]));
        puts("READY");fflush(stdout);
        if(argc>2)Sleep(30000);
        return 0;
    }
    hosting::Discovery guard;
    auto now=hosting::Discovery::Clock::now();
    for(unsigned source=1;source<=8;source++){
        for(int i=0;i<8;i++)assert(guard.allow(source,now));
        assert(!guard.allow(source,now));
    }
    assert(!guard.allow(9,now));
    assert(guard.allow(9,now+std::chrono::seconds(1)));
    puts("PASS discovery limits and reset");
}
