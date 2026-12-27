// Included inside namespace coop after the world journals are declared.
// Compare stable facts only. Movement, weapon effects and transient impulses
// belong to the normal simulation and must never be replayed as repairs.
namespace audit {
constexpr uint32_t Report=0x41554431, Repair=0x41554432;
struct Header {
    uint32_t magic,room,sequence,level,attempt,host,guest,area,authority;
};
struct Digest {
    uint32_t props[64],pickups[64],goals;
};
struct ReportPacket {
    Header h;
    Digest digest;
    uint32_t living[EnemyCount],deaths[24];
};
struct RepairPacket {
    Header h;
    uint32_t deaths[EnemyCount],pickups[64];
    PropState props[12];
};
static_assert(sizeof(ReportPacket)<=DatagramLimit && sizeof(RepairPacket)<=DatagramLimit);
static void trace(const char* action,const Header& h,unsigned records,unsigned props,unsigned pickups) {
    static const bool enabled=std::getenv("BLACK_COMBAT_TRACE")!=nullptr;
    if(!enabled) return;
    if(auto file=std::fopen("combat.log","a")) {
        std::fprintf(file,"audit %s %u area %u owner %u enemies %u props %u pickups %u\n",
                     action,h.sequence,h.area,h.authority,records,props,pickups);
        std::fclose(file);
    }
}
static uint32_t mix(uint32_t x) {
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu;
    return x^(x>>16);
}
static unsigned bucket(uint32_t key) {return mix(key)&63;}
static Digest digest() {
    Digest d{};
    for(unsigned i=0;i<worldProps.count;++i) {
        auto& p=worldProps.items[i];
        uint32_t hp;
        std::memcpy(&hp,&p.health,4);
        auto v=mix(p.key^mix(p.part));
        v=mix(v^p.stage);
        d.props[bucket(p.key)]+=mix(mix(v^p.transition)^hp);
    }
    for(auto key:collectedItems) d.pickups[bucket(key)]+=mix(key);
    d.goals=mix(progress.actionHash^progress.count);
    for(auto value:progress.collected) d.goals=mix(d.goals^value);
    for(unsigned i=0;i<progress.count && i<128;++i) {
        auto goal=progress.goals[i];
        d.goals=mix(d.goals^(unsigned(goal.state)<<8)^goal.step);
    }
    return d;
}
static uint32_t living[EnemyCount]{};
static std::unordered_set<uint64_t> confirmed;
static uint64_t identity(unsigned area,uint32_t key) {return (uint64_t(area)<<32)|key;}
static void record(unsigned area,uint32_t key) {
    if(area && key && confirmed.size()<8192) confirmed.insert(identity(area,key));
}
static void reset() {
    confirmed.clear();
    std::memset(living,0,sizeof(living));
}
static bool matches(const Header& h,unsigned room,unsigned host,unsigned guest) {
    return host && guest && h.room==room && h.host==host && h.guest==guest &&
        progress.level && progress.attempt && h.level==progress.level && h.attempt==progress.attempt;
}
struct Queue {
    Header h{};
    uint64_t props{},pickups{};
    unsigned propIndex{},pickupIndex{},propEnd{},pickupEnd{};
    uint32_t deaths[EnemyCount]{};
    bool pending{};
    bool compare(const ReportPacket& r) {
        auto d=digest();
        h=r.h; h.magic=Repair;
        propIndex=pickupIndex=0;
        propEnd=worldProps.count;
        pickupEnd=unsigned(collectedItems.size());
        props=pickups=0;
        for(int i=0;i<64;++i) {
            if(d.props[i]!=r.digest.props[i]) props|=uint64_t(1)<<i;
            if(d.pickups[i]!=r.digest.pickups[i]) pickups|=uint64_t(1)<<i;
        }
        pending=props || pickups;
        unsigned missing=0;
        for(unsigned i=0;i<EnemyCount;++i) {
            auto key=r.living[i];
            deaths[i]=key && confirmed.count(identity(h.area,key)) ? key : 0;
            if(deaths[i]) ++missing;
        }
        pending|=missing!=0;
        trace("compared",h,missing,props!=0,pickups!=0);
        return d.goals!=r.digest.goals;
    }
    bool take(RepairPacket& p) {
        if(!pending) return false;
        p={}; p.h=h;
        bool send=false;
        for(unsigned i=0;i<EnemyCount;++i) {
            p.deaths[i]=deaths[i];
            send|=deaths[i]!=0;
            deaths[i]=0;
        }
        unsigned n=0,m=0;
        while(props && propIndex<std::min(propEnd,worldProps.count) && n<12) {
            auto& item=worldProps.items[propIndex++];
            if(props&(uint64_t(1)<<bucket(item.key))) p.props[n++]=item;
        }
        while(pickups && pickupIndex<std::min(pickupEnd,unsigned(collectedItems.size())) && m<64) {
            auto key=pickupJournal[pickupIndex++];
            if(pickups&(uint64_t(1)<<bucket(key))) p.pickups[m++]=key;
        }
        pending=(props && propIndex<propEnd) || (pickups && pickupIndex<pickupEnd);
        return send || n || m;
    }
};
static void apply(const RepairPacket& p) {
    trace("received",p.h,unsigned(std::count_if(p.deaths,p.deaths+EnemyCount,[](auto k){return k!=0;})),
          p.props[0].key!=0,p.pickups[0]!=0);
    for(auto key:p.pickups) rememberPickup(key,false);
    for(auto item:p.props) {
        if(item.cue()) item.force=-1;
        rememberProp(worldProps,item);
    }
    if(p.h.area==areaId && p.h.authority==unsigned(enemyOwner()) && !controlsEnemies())
        for(auto key:p.deaths) record(areaId,key);
}
}
