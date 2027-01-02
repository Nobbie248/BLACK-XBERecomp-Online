#define NOMINMAX
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <deque>
#include <atomic>
#include <memory>
#include <initializer_list>
#include <mutex>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "coop.h"
#include "../common/coop_build.h"
#include "../common/hosting.h"
#include <array>
#include <bitset>
#ifdef BLACK_ONLINE
#include "common/online.h"
#endif
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

namespace coop {
using Clock = std::chrono::steady_clock;
struct Packet {
    uint32_t magic, room, sequence;
    Pose pose;
    Pose guests[3];
    uint32_t members;
    Combat combat;
    // Keep the receive envelope fixed as the four pose records grow.
    // Sender milliseconds, including the original timestamps of relayed
    // guests. Reuse zero-filled padding so older peers keep the same layout.
    uint32_t stamps[4];
    uint8_t scratch[848-4*sizeof(Pose)-sizeof(stamps)];
};
// A presence bit per 32-bit word keeps sparsely populated snapshots small.
// A dense snapshot needs two LAN or three EOS datagrams. Never dispatch a partial
// update, even if the second half arrives first or a new tick overtakes it.
constexpr unsigned DatagramLimit=1404;
struct FrameHeader {
    uint32_t tag, serial;
    uint16_t total, original, offset, reserved;
};
constexpr uint32_t FrameTag=0x364b4c42;
constexpr unsigned EosLimit=1170;
constexpr unsigned MaxPacked=sizeof(Packet)+(sizeof(Packet)+31)/32;
constexpr unsigned Payload=DatagramLimit-sizeof(FrameHeader);
static_assert(sizeof(Packet)%4==0 && sizeof(Packet)+(sizeof(Packet)+31)/32<=2*Payload);

template<unsigned Limit=DatagramLimit,class Emit>
static void encode(const void* src,unsigned bytes,uint32_t serial,Emit emit,bool compact=false) {
    constexpr unsigned Payload=Limit-sizeof(FrameHeader);
    if(bytes<=Limit && (!compact || bytes<64 || bytes%4)) {emit(src,bytes);return;}
    if(bytes>sizeof(Packet) || bytes%4) return;
    unsigned char packed[MaxPacked]{};
    unsigned end=(bytes+31)/32;
    for(unsigned i=0;i<bytes/4;i++) {
        uint32_t word;
        std::memcpy(&word,static_cast<const char*>(src)+i*4,4);
        if(!word) continue;
        packed[i/8]|=1u<<(i%8);
        std::memcpy(packed+end,&word,4);
        end+=4;
    }
    if(bytes<=Limit && end+sizeof(FrameHeader)>=bytes){emit(src,bytes);return;}
    for(unsigned i=0;i<end;i+=Payload) {
        FrameHeader h{FrameTag,serial,uint16_t(end),uint16_t(bytes),uint16_t(i),0};
        unsigned n=std::min(Payload,end-i);
        char buf[Limit];
        std::memcpy(buf,&h,sizeof(h));
        std::memcpy(buf+sizeof(h),packed+i,n);
        emit(buf,sizeof(h)+n);
    }
}

template<unsigned Limit=DatagramLimit> struct PacketReader {
    static constexpr unsigned Payload=Limit-sizeof(FrameHeader);
    struct Pending {
        FrameHeader header{};
        unsigned mask{};
        unsigned char data[MaxPacked];
    };
    std::unique_ptr<Pending[]> window;
    int receive(Packet& out,int bytes,bool known) {
        if(bytes<int(sizeof(FrameHeader)) || bytes>int(Limit)) return 0;
        if(out.magic!=FrameTag) return bytes;
        FrameHeader h;
        std::memcpy(&h,&out,sizeof(h));
        unsigned pos=(h.original+31)/32;
        if(h.reserved || (h.original<=Limit && (Limit!=EosLimit || h.original<64 || h.total+sizeof(h)>=h.original)) || h.original>sizeof(Packet) || h.original%4 ||
           h.total<pos || h.total>MaxPacked || h.offset>=h.total ||
           h.offset%Payload!=0 ||
           bytes!=sizeof(h)+std::min<unsigned>(Payload,h.total-h.offset)) return 0;
        auto data=reinterpret_cast<const unsigned char*>(&out)+sizeof(h);
        if(h.total>Payload) {
            if(!known) return 0;
            if(!window) window=std::make_unique<Pending[]>(16);
            auto& slot=window[h.serial%16];
            auto& old=slot.header;
            if(!slot.mask || old.serial!=h.serial || old.total!=h.total || old.original!=h.original) {
                old=h;
                slot.mask=0;
            }
            std::memcpy(slot.data+h.offset,data,bytes-sizeof(h));
            slot.mask|=1u<<(h.offset/Payload);
            if(slot.mask!=(1u<<((h.total+Payload-1)/Payload))-1) return 0;
            slot.mask=0;
            data=slot.data;
        }
        Packet decoded{};
        for(unsigned i=0;i<h.original/4;i++) if(data[i/8]&(1u<<(i%8))) {
            if(pos+4>h.total) return 0;
            std::memcpy(reinterpret_cast<char*>(&decoded)+4*i,data+pos,4);
            pos+=4;
        }
        if(pos!=h.total) return 0;
        out=decoded;
        return h.original;
    }
};
using FrameReader=PacketReader<>;

static bool valid(const Pose &p) {
    float n = 0;
    for (float x : p.eye)
        if (!(std::abs(x) < 1000000))
            return false;
    for (float x : p.aim)
        n += x * x;
    return n > .8f && n < 1.2f && eyeDrop(p)<=600 && stance(p).lean>=-1.f;
}
static bool project(const float *eye, const float *v, const float *p, Marker &m) {
    float a[4] = {eye[0], eye[1], eye[2], 1}, b[4] = {}, c[4] = {};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            b[i] += a[j] * v[4 * j + i];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            c[i] += b[j] * p[4 * j + i];
    if (!(c[3] > .001f))
        return false;
    m.x = .5f + .5f * c[0] / c[3];
    m.y = .5f - .5f * c[1] / c[3];
    return m.x > .02f && m.x < .96f && m.y > .02f && m.y < .95f;
}
static Combat outgoing{};
struct FightPacket { uint32_t magic, room, sequence; Fight data; };
static_assert(sizeof(FightPacket)<sizeof(Packet));
static Fight fight{};
struct RocketPacket { uint32_t magic,room,sequence; Rockets data; };
static_assert(sizeof(RocketPacket)<sizeof(Packet));
static Rockets rockets{};
static unsigned rocketId;
static Clock::time_point launched[4];
struct MotionPacket { uint32_t magic,room,sequence; Motion states[EnemyCount]; };
static_assert(sizeof(MotionPacket)<sizeof(Packet));
static MotionPacket motion{};
struct Cast {uint32_t magic,room,sequence; Performance actors[EnemyCount]; uint32_t retired[16];};
static_assert(sizeof(Cast)<sizeof(Packet));
static Cast cast{};
struct EncounterPacket {
    uint32_t magic,room,sequence;
    Encounter entries[EnemyCount];
    uint32_t area,attempt,controller;
};
static_assert(sizeof(EncounterPacket)<=EosLimit);
static EncounterPacket encounters{};
static Clock::time_point requestedAt[EnemyCount];
static void releaseEncounter(uint32_t key) {
    for(auto& e:encounters.entries)
        if(e.spawn && (e.spawn^(e.wave*0x9e3779b9u))==key) e={};
}
struct BonesPacket { uint32_t magic,room,sequence,index; Skeleton pose; };
static_assert(sizeof(BonesPacket)<sizeof(Packet));
struct CachedBones {
    Skeleton pose{};
    uint32_t sequence{};
    Clock::time_point at{};
    Skeleton from{};
    float blendMs{};
    Skeleton sample(Clock::time_point now) const {
        if(!blendMs) return pose;
        float t=std::clamp(std::chrono::duration<float,std::milli>(now-at).count()/blendMs,0.f,1.f);
        if(t>=1.f) return pose;
        Skeleton out=pose;
        for(unsigned i=0;i<pose.count;i++) {
            auto a=from.matrix[i],b=pose.matrix[i];
            // Blend short rotations without shrinking the basis vectors.
            // Snap discontinuous rotations instead of folding a limb.
            for(int k=0;k<12;k+=3){
                float v[3],aa=0,bb=0,vv=0;
                for(int j=0;j<3;j++){
                    float x=a[k+j],y=b[k+j];
                    v[j]=x+t*(y-x);
                    aa+=x*x;bb+=y*y;vv+=v[j]*v[j];
                }
                float scale=1.f;
                if(k<9){
                    float len=aa+t*(bb-aa);
                    if(vv<1.f || vv<len*.5f) continue;
                    scale=std::sqrt(len/vv);
                }
                for(int j=0;j<3;j++) out.matrix[i][k+j]=int16_t(std::clamp(v[j]*scale,-32767.f,32767.f));
            }
        }
        return out;
    }
    void receive(const Skeleton& next,uint32_t seq,Clock::time_point now,bool smooth){
        auto age=std::chrono::duration<float,std::milli>(now-at).count();
        if(age<=2000 && sequence && int32_t(seq-sequence)<=0) return;
        if(smooth && pose.key==next.key && pose.count==next.count && age<400){
            from=sample(now);
            blendMs=std::clamp(float(seq-sequence)*(1000.f/60.f),16.f,150.f);
        }else blendMs=0;
        pose=next;sequence=seq;at=now;
    }
};
static CachedBones bones[EnemyCount];
static unsigned retireIndex=0;
static Clock::time_point castAt[EnemyCount];
static Clock::time_point motionAt[EnemyCount];
static unsigned deaths, blastId, deathId, shotId;
static Clock::time_point shotAt[VolleyCount];
struct BlastPacket { uint32_t magic, room, sequence; BlastBatch data; };
static_assert(sizeof(BlastPacket)<sizeof(Packet));
static BlastBatch blasts{};
struct PropPacket {
    uint32_t magic, room, sequence, page;
    uint32_t level, attempt;
    PropState items[16];
};
// Guests publish only their edits. The host publishes the merged mission
// history, which stays available even after the originating peer leaves.
static PropHistory localProps{}, worldProps{};
static void rememberProp(PropHistory& history,PropState state);
static_assert(sizeof(PropPacket)<sizeof(Packet));
static Clock::time_point blastAt[BlastCount];
// Cycle the mission pickup history through normal snapshots so a lost packet
// does not restore a collected item. Only hashes of local spawn data travel.
static uint32_t pickups[96]{};
static unsigned pickupCount;
// Retain receipt even if the item is unloaded or the collector is spectating.
static std::unordered_set<uint32_t> collectedItems;
static uint32_t pickupJournal[4096];
static void rememberPickup(uint32_t key,bool broadcast) {
    if(!key || collectedItems.size()>=4096 || !collectedItems.insert(key).second) return;
    pickupJournal[collectedItems.size()-1]=key;
    if(broadcast) pickups[pickupCount++%96]=key;
}
static Clock::time_point sentAt[RoundCount], sampledAt[EnemyCount];
// A MOV clip names a blend tree, not the gait being played. Only
// suppress its evaluated pose when all evidence says the actor is idle.
struct Gait {
    Enemy anchor{};
    Clock::time_point moved{};
    void observe(const Enemy& e,Clock::time_point now){
        float x=e.feet[0]-anchor.feet[0],z=e.feet[2]-anchor.feet[2];
        if(anchor.key!=e.key || x*x+z*z>=.0001f){
            anchor=e;
            moved=now;
        }
    }
    bool stationary(const Performance& clip,const Motion& m,Clock::time_point now) const {
        return anchor.key==clip.key && clip.key==m.key && (m.stance&LocalBlend) &&
               now-moved>=std::chrono::milliseconds(300) &&
               std::abs(m.speed)<.02f && ((m.stance>>8)&65535)<20 &&
               clip.lower[0] && !std::strstr(clip.lower,"MOV");
    }
};
static Gait gait[EnemyCount];
static uint32_t nextRound;
struct CampaignPacket {
    uint32_t magic,room,sequence,skip;
    Progress progress;
    uint32_t next;
    // Host advertises a playable mission independently of the title handshake.
    uint32_t mission, returning, items[96];
};
static JoinTarget joining{};
static std::atomic<bool> pauseOpen{}, ending{};
static std::atomic<unsigned> choice{},limit{},used{};
static std::atomic<unsigned> sessionSkill{1},sessionSeats{4};
unsigned difficulty() {return sessionSkill.load();}
void changeDifficulty(int step) {
    if(seat()!=1 || !step) return;
    sessionSkill=(difficulty()+(step<0?AgainstAllOdds:1))%(AgainstAllOdds+1);
}
bool againstAllOdds() {return seat()!=0 && difficulty()==AgainstAllOdds;}
unsigned playerLimit() {return sessionSeats.load();}
// Bit 23 follows the seven-bit respawn limit in a lobby hello. Use the
// same session flags for late joins and the map between missions.
static constexpr unsigned SilverWeaponsBit=1u<<23;
static std::atomic<bool> silver{};
bool silverWeapons(){return silver.load();}
void toggleSilverWeapons(){if(seat()==1) silver=!silver.load();}
static std::atomic<unsigned> sessionMovement{};
unsigned movementRules(){return sessionMovement.load();}
bool allowed(MovementRule rule,bool solo){return seat() ? (movementRules()&rule)!=0 : solo;}
void toggleMovement(MovementRule rule){if(seat()==1) sessionMovement.fetch_xor(rule);}

// Hellos use bits 8..11 for the selected mission and 16..22 for lives.
// Campaign packets use 0..3 for retry state and 8..14 for lives.
enum class RulePacket { Campaign, Hello };
static constexpr unsigned movementShift(RulePacket kind){return kind==RulePacket::Hello?12:4;}
static unsigned sessionFlags(RulePacket kind=RulePacket::Campaign) {
    // Bit 30 is unused in lobby hellos and campaign packets. Keep the
    // native two-bit skill separate from the adjacent player limit.
    auto skill=difficulty();
    return (1u<<28) | (skill==AgainstAllOdds?1u<<30:0u) |
           (nativeSkill(skill)<<24) | ((playerLimit()-2)<<26) |
           (movementRules()<<movementShift(kind)) | (silverWeapons()?SilverWeaponsBit:0u);
}
static void readSessionFlags(unsigned bits,RulePacket kind=RulePacket::Campaign) {
    unsigned seats=2+((bits>>26)&3);
    if((bits&(1u<<28)) && seats<=4) {
        sessionSkill=(bits&(1u<<30))?AgainstAllOdds:((bits>>24)&3);
        sessionSeats=seats;
        silver=(bits&SilverWeaponsBit)!=0;
        sessionMovement=(bits>>movementShift(kind))&MovementMask;
    }
}
static std::atomic<bool> nativePause{};
bool originalPause(){return nativePause.load();}
void originalPause(bool active){nativePause=active;}
// Bit 7 is free between the ready flags and area/mission number.
static constexpr unsigned FriendlyFireBit=1u<<7;
static std::atomic<bool> teamDamage{};
bool friendlyFire(){return teamDamage.load();}
void toggleFriendlyFire(){if(seat()==1) teamDamage=!teamDamage.load();}
unsigned respawnLimit(){return limit.load();}
void changeRespawns(int delta){
    if(seat()==1) limit=(int(limit.load())+delta+100)%100;
}
static std::atomic<bool> freeEntry{};
bool joiningInOrbit(){return freeEntry.load();}
bool canRespawn(){return joiningInOrbit() || !limit.load() || used.load()<limit.load();}
void usedRespawn(){if(!freeEntry.exchange(false)) ++used;}
static std::atomic<int> queued{-1};
unsigned missionChoice(){return choice.load();}
void queueMission(){if(seat()==1) queued=int(missionMaps[choice.load()]);}
int takeMission(){return queued.exchange(-1);}
constexpr uint32_t AdminNotice=0x41444d4e; // never transmitted
constexpr uint32_t BootTag=0x424f4f54;
struct BootPacket {uint32_t tag,room,client,identity,ban;};
static bool removedByHost=false,banNotice=false;
static std::unordered_set<uint64_t> kickedSessions;
static uint64_t connectionKey(uint32_t client,uint32_t identity){
    return (uint64_t(client)<<32)|identity;
}
static std::unordered_set<uint32_t> roomBans;
// LAN has no account. A process keeps its token across reconnects, including
// changes of player name and slot. No IP address or machine ID is stored.
static uint32_t clientKey(unsigned room) {
    static const uint32_t seed=uint32_t(Clock::now().time_since_epoch().count())^GetCurrentProcessId();
    uint32_t value=seed^room;
    value^=value>>16;value*=0x7feb352du;value^=value>>15;
    return value?value:1u;
}
constexpr uint32_t HealNotice=0x4845414c; // local display only
constexpr uint32_t DownNotice=0x444f574e;
constexpr uint32_t SquadText=0x43484154;
struct ChatPacket {
    uint32_t magic,room,sequence,level,attempt,source,identity;
    char text[ChatLimit+1];
    char name[12]; // A lobby has no soldier pose to supply the sender's name.
};
struct ChatEntry { ChatPacket msg; Clock::time_point at; };
static ChatEntry chat[4]{};
static unsigned chatSeq;
static std::atomic<bool> editing{};
static char draft[ChatLimit+1]{};
static Clock::time_point chatActivity;
struct PickupNotice { unsigned flags,done,total; };
static std::deque<PickupNotice> notices;
static Clock::time_point noticeUntil;
static void resetChat(bool sameRoom=false){
    notices.clear();
    noticeUntil={};
    ending=false;
    for(auto& e:chat) if(!sameRoom || e.msg.magic!=SquadText) e={};
    editing=false; draft[0]=0; setPausePage(false);
}
static bool chatChar(unsigned char c){return c>=32 && c<=126 && c!='%';}
static std::string cleanName(const char* data);
static void appendChat(ChatPacket m,Clock::time_point now){
    if(!m.text[0] || !m.sequence || m.source<1 || m.source>4 || m.text[ChatLimit]) return;
    for(char c:m.text) if(c && !chatChar(c)) return;
    for(auto& e:chat) if(e.msg.source==m.source && e.msg.identity==m.identity &&
        int32_t(m.sequence-e.msg.sequence)<=0) return;
    for(int i=0;i<3;i++) chat[i]=chat[i+1];
    chat[3]={m,now};chatActivity=now;
}
bool typing(){return editing.load();}

bool endScreen() { return ending.load(); }
void setEndScreen(bool active) {
    if(ending.exchange(active)==active || !active) return;
    pauseOpen=false;
    editing=false;
    setWatch(0);
}
void setPausePage(bool open) { pauseOpen=open && !endScreen(); }
bool pausePage() { return pauseOpen.load(); }
static bool needHostMap=false, mapLocked=false;
static unsigned committedMission=0;
// Keep the loader closed across Results, saves and the title lobby.
// Readiness packets expire during movies, so track authorization separately.
static bool awaitingBriefing=false;
static bool playable(const CampaignPacket& packet) {
    // Wire IDs are internal level IDs plus one. Town is 6, Foundry is 4.
    return packet.mission>=1 && packet.mission!=3 && packet.mission<=9 &&
           packet.progress.level && packet.progress.attempt && !packet.next;
}
static unsigned session=0;
static unsigned incarnation(const Pose& p) {return (p.equipped>>8)&0x3fffffu;}
static_assert(sizeof(CampaignPacket)<sizeof(Packet));
static Progress progress{};
struct FollowerPacket {
    uint32_t magic,room,sequence,level,attempt;
    Follower state;
};
static_assert(sizeof(FollowerPacket)<sizeof(Packet));
struct FollowerFrame { FollowerPacket packet{}; Clock::time_point at{}; };
static FollowerFrame followers[12];
enum : unsigned { AtSelect=1, AllHere=2, InitialSelect=4, Commit=8, Failed=16, Between=32, ReturnLobby=64 };
static unsigned nextState,participants;
// The host announces the next campaign index during results/save. A new
// guest echoes only the previous mission identity during the map handshake.
static unsigned upcoming=0;
struct BriefingEntry {unsigned page,level,attempt;};
static BriefingEntry entryMap{};
static unsigned startTicket,confirmedSeats;
static bool awaitingSeats;
static void clearStart() { awaitingSeats=false;confirmedSeats=0;startTicket=0; }
static bool missionFailed;
static Retry retryChoice{};
static unsigned retryLevel{},retryAttempt{};
static bool retryApplied{};
static unsigned retryFlags() {
    if(progress.level!=retryLevel || !retryAttempt) return 0;
    if(progress.attempt==retryAttempt && missionFailed) return unsigned(retryChoice);
    if(progress.attempt==retryAttempt+1 && !missionFailed) return unsigned(retryChoice)|8u;
    return 0;
}
static std::atomic<bool> scoreHeld{};
static Board board{};
static bool localScoreFallen=false;
static uint32_t localKills[4]{},localDeaths;
struct ScorePacket {
    uint32_t magic,room,sequence,level,attempt,session;
    Board totals;
    uint32_t kills[4],deaths;
};
struct Loot { uint32_t key; float pos[3]; };
struct LootPacket { uint32_t magic,room,sequence,level,attempt,area; Loot items[64]; };
static_assert(sizeof(LootPacket)<sizeof(Packet));
struct DropPacket { uint32_t magic,room,sequence,level,attempt; GunDrop drop; };
struct DropRecord { GunDrop drop; bool pending; };
static std::vector<DropRecord> gunDrops;
static unsigned dropSerial;
static void rememberDrop(const GunDrop& d,bool pending){
    if(!d.key || !d.area || d.area>65535 || d.weapon>=128 || d.ammo>65535 ||
       collectedItems.count(d.key)) return;
    for(unsigned i=0;i<16;++i)
        if(i%4!=3 && !(std::abs(d.transform[i])<(i<12?2.f:10000.f))) return;
    for(unsigned i=0;i<3;++i)
        if(!(std::abs(d.linear[i])<100.f && std::abs(d.spin[i])<100.f)) return;
    gunDrops.erase(std::remove_if(gunDrops.begin(),gunDrops.end(),
        [](const auto& r){return collectedItems.count(r.drop.key);}),gunDrops.end());
    for(auto& r:gunDrops) if(r.drop.key==d.key){if(!pending) r.pending=false;return;}
    if(gunDrops.size()<256){
        auto copy=d;
        // Only XYZ is data. Never import padding or native matrix flags.
        for(unsigned i=3;i<16;i+=4) copy.transform[i]=0;
        copy.linear[3]=copy.spin[3]=0;
        gunDrops.push_back({copy,pending});
    }
}
static Loot loot[64]{};
static uint32_t lootArea[64]{};
static Clock::time_point lootAt[64]{};

static Clock::time_point lastSelect{};
static unsigned dockFlags;
static uint32_t skipKey;
static Clock::time_point skipUntil{};
// Guest traffic forwarded by the host uses one independent sequence per
// sender and channel. Only packets from the configured host can carry tags.
struct PeerEvents {
    Combat combat{};
    BlastBatch blasts{};
    uint32_t seq[3]{};
    Clock::time_point at[3]{};
};
static PeerEvents relayed[3]{};
// Gameplay packets reserve the low byte for membership/readiness.
// P1 echoes the loaded area, its assigned simulator and the participant mask.
static std::atomic<int> slot{0},owner{1};
static std::atomic<unsigned> areaMask{15};
static unsigned areaId=0, streamState=0;
static EncounterPacket requests[4]{};
static Clock::time_point requestTimes[4]{};
int enemyOwner() {return owner.load();}
bool controlsEnemies() {return slot.load()!=0 && slot.load()==owner.load();}
bool sameArea(unsigned seat) {return seat>=1 && seat<=4 && (areaMask.load()&(1u<<(seat-1)));}
#include "coop_audit.inl"
// Read-only standby channel. These snapshots never enter gameplay dispatch.
struct StandbyPage {
    uint32_t magic,room,sequence,level,attempt,host,area,controller;
    Enemy enemies[EnemyCount];
    uint32_t dead[24];
};
struct StandbyTeam {
    uint32_t magic,room,sequence,level,attempt,host;
    Progress campaign;
    uint32_t transition;
    Board scores;
    Pose players[4];
    float health[4];
    uint32_t areas[4];
    Enemy allies[4];
    uint32_t addresses[4],ports[4],voters,successor,transfer;

};
static_assert(sizeof(StandbyPage)<sizeof(Packet) && sizeof(StandbyTeam)<sizeof(Packet));
struct StandbyCache {
    StandbyTeam team{};
    StandbyPage pages[32]{};
    Clock::time_point updated{};
    uint32_t journal[4096]{},count=0;
};
static StandbyCache backup;
static int basePort() {
    return std::getenv("BLACK_TEST_PAD")?(std::getenv("BLACK_TEST_RPG")?34910:33910):32910;
}
struct Election {
    uint32_t magic,room,host,level,attempt,voters,successor,sender,identity;
};
struct Handoff {
    Clock::time_point votes[4]{},next{},until{};
    Election commit{};
    sockaddr_in targets[4]{};
    bool accepted=false;
};
static Handoff handoff;
struct Transfer {
    unsigned target=0, ticket=0, voters=0, ready=0, identities[4]{};
    Clock::time_point deadline{};
};
static Transfer transfer;
static Clock::time_point promotedUntil{};
static std::string promotedName;
static unsigned candidate(unsigned voters) {
    for(unsigned i=1;i<4;i++) if(voters&(1u<<i)) return i+1;
    return 0;
}
static unsigned successor(const StandbyTeam& t) {
    if(t.transfer && t.successor>=2 && t.successor<=4 && (t.voters&(1u<<(t.successor-1))))
        return t.successor;
    return candidate(t.voters);
}
static sockaddr_in endpoint(const StandbyTeam& t,unsigned seat) {
    sockaddr_in dst{};
    dst.sin_family=AF_INET;
    dst.sin_addr.s_addr=t.addresses[seat-1];
    dst.sin_port=uint16_t(t.ports[seat-1]);
    return dst;
}
// A shared failure menu or an uncommitted next-map page is recoverable.
// Never turn a partly acknowledged load into an independent launch.
static bool samePhase(const StandbyTeam& t) {
    if(missionFailed) return t.transition==Failed && !retryApplied;
    if(!nextState) return !t.transition && areaId;
    return (nextState&AtSelect) && !(nextState&(Commit|InitialSelect)) &&
           (nextState>>8)>=1 && (nextState>>8)<=8 &&
           (t.transition&~AllHere)==(nextState&~AllHere);
}
static bool eligible(const StandbyTeam& t) {
    unsigned me=slot.load();
    return me>=2 && me<=4 && t.host && t.level==progress.level && t.attempt==progress.attempt &&
        t.voters<16 && (t.voters&(1u<<(me-1))) && incarnation(t.players[me-1])==session &&
        samePhase(t) && !joining.mission;
}
static void electionMessage(const Packet& in,const sockaddr_in& from,Clock::time_point now) {
    auto& t=backup.team;
    if(!eligible(t)) return;
    Election m{};
    std::memcpy(&m,&in,sizeof(m));
    unsigned chosen=successor(t);
    if(m.host!=t.host || m.level!=t.level || m.attempt!=t.attempt || m.voters!=t.voters ||
       m.successor!=chosen || m.sender<2 || m.sender>4 || !(t.voters&(1u<<(m.sender-1))) ||
       m.identity!=incarnation(t.players[m.sender-1]) || !m.identity) return;
    auto source=endpoint(t,m.sender);
    if(from.sin_addr.s_addr!=source.sin_addr.s_addr) return;
    if(m.magic==0x56424c4b && slot==chosen && from.sin_port==source.sin_port)
        handoff.votes[m.sender-1]=now;
    if(m.magic==0x48424c4b && m.sender==chosen && slot!=chosen &&
       from.sin_port==htons(basePort()+2*(slot-2))) handoff.accepted=true;
}
static Clock::time_point nextBackup;
static uint32_t backupSeq;
static void clearBackup() {
    transfer={};
    backup={};
    promotedUntil={};
    handoff={};
    nextBackup={};
}
static void acceptBackup(const Packet& wire,int n,unsigned host,Clock::time_point now) {
    if(!host || !progress.level || !progress.attempt) return;
    if(n==sizeof(StandbyTeam) && wire.magic==0x54424c4b) {
        StandbyTeam t{};
        std::memcpy(&t,&wire,sizeof(t));
        if(t.host!=host || t.level!=progress.level || t.attempt!=progress.attempt ||
           t.campaign.level!=t.level || t.campaign.attempt!=t.attempt) return;
        if(backup.team.host!=host || backup.team.level!=t.level || backup.team.attempt!=t.attempt)
            clearBackup();
        if(backup.team.host && int32_t(t.sequence-backup.team.sequence)<=0) return;
        backup.team=t;
        backup.updated=now;
        backup.count=unsigned(collectedItems.size());
        std::copy_n(pickupJournal,backup.count,backup.journal);
    } else if(n==sizeof(StandbyPage) && wire.magic==0x55424c4b) {
        StandbyPage page{};
        std::memcpy(&page,&wire,sizeof(page));
        if(page.host!=host || backup.team.host!=host || page.level!=progress.level ||
           page.attempt!=progress.attempt || page.sequence!=backup.team.sequence ||
           page.controller<1 || page.controller>4 || !page.area ||
           backup.team.areas[page.controller-1]!=page.area) return;
        auto* oldest=&backup.pages[0];
        for(auto& prev:backup.pages) {
            if(prev.area==page.area) {prev=page;return;}
            if(!prev.area || int32_t(prev.sequence-oldest->sequence)<0) oldest=&prev;
        }
        *oldest=page;
    }
}
// List and reserve on the existing P2 game socket. Listing never claims a seat.
static constexpr uint32_t LanList=0x314c414e, LanReserve=0x324c414e, LanReply=0x334c414e;
struct LanMessage {
    // Keep the 60-byte packet. Rules: friendly fire, silver weapons, ADS, lean, sprint.
    uint32_t kind,nonce,room,seat,count,map,respawns,rules,probe,difficulty,capacity;
    // The original 16-byte field only displayed 12 name bytes.
    char name[12];
    uint32_t build;
};
static_assert(sizeof(LanMessage)==60);
struct LanHold {uint32_t address,nonce; Clock::time_point until;};
static LanHold holds[3]{};
static hosting::Discovery discovery;
static hosting::Slot lanHost;
static const char* hostError="LAN UNAVAILABLE";
const char* lanHostError(){return hostError;}
static void answerLan(SOCKET sock,const sockaddr_in& from,const Packet& in,Clock::time_point now);
// Live encounter slots are recycled on death. Keep the native finite
// budget independently, including when a different PC takes over an area.
// Each side acknowledges a contiguous prefix, so a dropped page is retried.
namespace waves {
constexpr unsigned Limit=8192;
struct Page {
    uint32_t magic,level,attempt,source,recipient,ack,offset,total;
    WaveProgress entries[16];
};
static_assert(sizeof(Page)<=sizeof(Packet::scratch));
static std::vector<WaveProgress> journal,authored;
static std::unordered_map<uint64_t,WaveProgress> latest;
// Several script nodes can use the same soldier. Its network identity
// uses the spawn and wave, while each node has its own remaining count.
static std::unordered_map<unsigned,unsigned> nextBySpawn;
static uint64_t key(unsigned node,unsigned spawn){return uint64_t(node)<<32|spawn;}
static void reset(){journal.clear();authored.clear();latest.clear();nextBySpawn.clear();}
static unsigned nextWave(unsigned spawn){
    auto it=nextBySpawn.find(spawn);
    return it==nextBySpawn.end()?0u:it->second;
}
static void add(WaveProgress w,bool local){
    if(!w.node || !w.spawn || !w.next || w.next>1000000 || journal.size()>=Limit) return;
    auto& prior=latest[key(w.node,w.spawn)];
    if(prior.next>=w.next) return;
    prior=w;
    auto& next=nextBySpawn[w.spawn];
    next=std::max(next,w.next);
    journal.push_back(w);
    if(local) authored.push_back(w);
}
struct Cursor {
    unsigned peer{},sent{},received{},total{},cursor{};
    std::bitset<Limit> arrived{};
    void write(Packet& packet,bool host,unsigned remote){
        if(!progress.level || !progress.attempt || !remote) return;
        if(peer!=remote) *this={remote};
        auto& list=host?journal:authored;
        if(sent>list.size()) sent=0;
        Page page{0x57415631,progress.level,progress.attempt,session,remote,received,sent,unsigned(list.size()),{}};
        // Keep several pages in flight on high-latency routes. A hole in
        // the prefix causes retransmission without stalling later pages.
        if(cursor<sent || cursor>=list.size() || cursor>=sent+16*10) cursor=sent;
        page.offset=cursor;
        if(cursor<list.size()){
            auto n=std::min(16u,page.total-cursor);
            std::copy_n(list.data()+cursor,n,page.entries);
            cursor+=n;
        }
        std::memcpy(packet.scratch,&page,sizeof(page));
    }
    bool read(const Packet& packet,bool host,bool delegated){
        Page page{};
        std::memcpy(&page,packet.scratch,sizeof(page));
        if(page.magic!=0x57415631) return true; // pre-journal peer
        if(!progress.level || !progress.attempt || page.level!=progress.level ||
           page.attempt!=progress.attempt || page.source!=incarnation(packet.pose) ||
           page.recipient!=session || page.offset>page.total || page.total>Limit) return false;
        if(peer!=page.source) *this={page.source};
        if(page.ack<=(host?journal:authored).size()) sent=std::max(sent,page.ack);
        total=std::max(total,page.total);
        if(!host || delegated){
            auto n=std::min(16u,page.total-page.offset);
            for(unsigned i=0;i<n;i++) if(!arrived[page.offset+i]){
                add(page.entries[i],false);
                arrived.set(page.offset+i);
            }
            while(received<total && arrived[received]) ++received;
        }
        return received==total;
    }
};
}
// Permanent removals are independent of the finite damage/physics history.
// A group encodes up to 31 panels of one authored prop. Other stages use
// an explicit (part,stage) pair. Never send actor addresses or shard poses.
namespace breaks {
constexpr unsigned Limit=16384, Batch=112, Magic=0x314b5242, Explicit=0x80000000u;
struct Group {uint32_t key,bits;};
struct Page {
    uint32_t magic,room,level,attempt,source,target,ack,offset,count;
    Group groups[Batch];
};
constexpr unsigned Header=sizeof(Page)-sizeof(Page::groups);
static_assert(sizeof(Page)<=EosLimit);
struct History {
    std::vector<BrokenPart> all,local;
    std::unordered_set<uint64_t> seen;
    bool add(BrokenPart b,bool authored){
        auto id=(uint64_t(b.key)<<32)|(uint32_t(b.stage)<<8)|b.part;
        if(!b.key) return false;
        if(seen.count(id)) return true;
        if(all.size()>=Limit) return false;
        seen.insert(id);
        all.push_back(b);
        if(authored) local.push_back(b);
        return true;
    }
};
static History history;
static void reset(){history={};}
struct Cursor {
    unsigned peer{},acked{},received{},next{};
    bool reply{};
    Clock::time_point retry{};
    std::bitset<Limit> arrived;
    unsigned write(Page& p,bool host,unsigned remote,unsigned room,Clock::time_point now){
        if(!remote || !progress.level || !progress.attempt) return 0;
        if(peer!=remote) *this={remote};
        auto& list=host?history.all:history.local;
        if(next<acked) next=acked;
        if(acked<list.size() && now>=retry && (next>=list.size() || next>=acked+Batch*12)) next=acked;
        unsigned end=std::min({unsigned(list.size()),next+Batch,acked+Batch*12});
        if(next>=end && !reply) return 0;
        reply=false;
        p={Magic,room,progress.level,progress.attempt,session,peer,received,next,0};
        if(next==acked) retry=now+std::chrono::milliseconds(350);
        unsigned n=0;
        for(;next<end;++next){
            auto b=list[next];
            bool mask=b.remove && b.part==b.stage && b.part<31;
            if(mask && n && p.groups[n-1].key==b.key && !(p.groups[n-1].bits&Explicit))
                p.groups[n-1].bits|=1u<<b.part;
            else p.groups[n++]={b.key,mask?1u<<b.part:Explicit|(unsigned(b.remove)<<24)|(unsigned(b.part)<<16)|b.stage};
            ++p.count;
        }
        return Header+n*sizeof(Group);
    }
    void read(const Page& p,unsigned size,bool host,unsigned remote){
        if(!remote || p.source!=remote || p.target!=session || !progress.level || !progress.attempt ||
           p.level!=progress.level || p.attempt!=progress.attempt || p.offset>Limit ||
           p.count>Batch || p.count>Limit-p.offset || size<Header || size>sizeof(Page) ||
           (size-Header)%sizeof(Group)) return;
        BrokenPart decoded[Batch];
        unsigned n=0;
        for(unsigned j=0;j<(size-Header)/sizeof(Group);j++){
            auto g=p.groups[j];
            if(!g.key || !g.bits || n>=p.count) return;
            if(g.bits&Explicit){
                if(g.bits&0x7e000000u) return;
                decoded[n++]={g.key,uint16_t(g.bits),uint8_t(g.bits>>16),bool(g.bits&0x1000000u)};
            }else for(unsigned i=0;i<31;i++) if(g.bits&(1u<<i)){
                if(n>=p.count) return;
                decoded[n++]={g.key,uint16_t(i),uint8_t(i)};
            }
        }
        if(n!=p.count) return;
        if(peer!=remote) *this={remote};
        if(p.ack<=(host?history.all:history.local).size()) acked=std::max(acked,p.ack);
        if(!n) return;
        reply=true;
        for(unsigned i=0;i<n;i++) if(!arrived[p.offset+i]){
            if(!history.add(decoded[i],false)) break;
            arrived.set(p.offset+i);
        }
        while(received<Limit && arrived[received]) ++received;
    }
};
}
struct Link {
    uint32_t client=0;
    unsigned serverSeat=0;
    bool testProxy=false;
    bool internetRate() const {return serverSeat || testProxy;}
    FrameReader reader;
    PacketReader<EosLimit> eosReader;
    uint32_t serial=0;
    unsigned dropCursor=0;
    unsigned boneCursor=0;
    uint32_t lastBone[EnemyCount]{};
    bool compactPeer=false;
    unsigned acceptedPage=0,acceptedTicket=0;
    Clock::time_point lastAck{};
    void transmit(const void* data,unsigned size) {
#ifdef BLACK_ONLINE
        if(serverSeat) return encode<EosLimit>(data,size,++serial,[&](const void* bytes,unsigned n){
            online::send(serverSeat,bytes,n);
        },compactPeer);
#endif
        if(testProxy) return encode<EosLimit>(data,size,++serial,[&](const void* bytes,unsigned n){
            sendto(sock,static_cast<const char*>(bytes),n,0,(sockaddr*)&peer,sizeof(peer));
        },compactPeer);
        encode(data,size,++serial,[&](const void* bytes,unsigned n){
            sendto(sock,static_cast<const char*>(bytes),n,0,(sockaddr*)&peer,sizeof(peer));
        });
    }
    audit::Queue repairs{};
    Clock::time_point nextAudit{},lastAudit{};
    uint32_t auditSequence{};
    void syncWorld(Clock::time_point now) {
        auto other=incarnation(remote);
        if(!active(now) || !other || !session || !progress.level || !progress.attempt ||
           missionFailed || nextState || !areaId) return;
        if(hosting) {
            if(!repairs.pending) return;
            if(!audit::matches(repairs.h,room,session,other)) { repairs={}; return; }
            audit::RepairPacket p{};
            if(repairs.take(p)) transmit(&p,sizeof(p));
        } else if(now>=nextAudit && enemyOwner()) {
            audit::ReportPacket r{};
            r.h={audit::Report,room,++auditSequence,progress.level,progress.attempt,
                 other,session,areaId,unsigned(enemyOwner())};
            r.digest=audit::digest();
            if(controlsEnemies()) {
                for(unsigned i=0;i<24;++i) r.deaths[i]=fight.dead[i].key;
            } else std::copy_n(audit::living,EnemyCount,r.living);
            audit::trace("report",r.h,unsigned(std::count_if(r.living,r.living+EnemyCount,[](auto k){return k!=0;})),
                         worldProps.count,unsigned(collectedItems.size()));
            transmit(&r,sizeof(r));
            nextAudit=now+std::chrono::seconds(2);
        }
    }
    void receiveAudit(const Packet& in,int n,Clock::time_point now) {
        auto other=incarnation(remote);
        if(!active(now) || missionFailed || nextState || !areaId) return;
        if(hosting && in.magic==audit::Report && n==sizeof(audit::ReportPacket)) {
            audit::ReportPacket r{};
            std::memcpy(&r,&in,sizeof(r));
            if(!audit::matches(r.h,room,session,other) || !assigned || r.h.area!=area ||
               r.h.authority!=assigned || repairs.pending ||
               (lastAudit!=Clock::time_point{} && (now-lastAudit<std::chrono::seconds(1) ||
                int32_t(r.h.sequence-repairs.h.sequence)<=0))) return;
            lastAudit=now;
            if(assigned==peerSeat && peerSeat>=2 && peerSeat<=4)
                for(auto key:r.deaths) audit::record(area,key);
            bool goalsDiffer=repairs.compare(r);
            // Expedite the normal mission packet. Its merge validates the
            // objective layout and never rolls back a newer client action.
            if(goalsDiffer) nextCampaign={};
        } else if(!hosting && in.magic==audit::Repair && n==sizeof(audit::RepairPacket)) {
            audit::RepairPacket p{};
            std::memcpy(&p,&in,sizeof(p));
            if(!audit::matches(p.h,room,other,session) || !auditSequence ||
               uint32_t(auditSequence-p.h.sequence)>4) return;
            audit::apply(p);
        }
    }
    uint32_t standbyDead[24]{};
    Clock::time_point nextChat{};
    uint32_t chatSeen[4]{},chatIdentity[4]{},helloIdentity=0;
    unsigned deathArea=0;
    bool reportedOwner=false;
    unsigned area=0,peerUnit=0,assigned=1,group=15,peerSeat=0;
    Clock::time_point pingAt{},lootReceived{};
    unsigned pingSeq=0,lastReply=0,scoreSession=0,priorKills[4]{},priorDeaths=0;
    LootPacket receivedLoot{};
    void clearStats() {
        repairs={}; lastAudit=nextAudit={};
        pingAt=lootReceived={}; lastReply=scoreSession=priorDeaths=0;
        std::fill_n(priorKills,4,0u);
        deathArea=0; reportedOwner=false;
        receivedLoot={};
    }
    void routeEnemy(Packet packet,int bytes,Clock::time_point now);
    void forward(Packet packet,int bytes,Clock::time_point now);
    CampaignPacket campaign{};
    Clock::time_point campaignAt{},nextCampaign{};
    uint32_t campaignSeq=0;
    Combat combat{};
    Fight incoming{};
    MotionPacket movement{};
    waves::Cursor waveCursor{};
    EncounterPacket incomingEncounters{};
    Clock::time_point encounterAt{};
    Cast roster{}; Clock::time_point rosterAt{};
    Clock::time_point moveAt{};
    BlastBatch receivedBlasts{};
    struct RelayBlast {
        uint32_t id{};
        Clock::time_point first{};
    };
    std::array<RelayBlast,BlastCount> relayBlasts{};
    unsigned propCursor{}, sentProps{}, beforeJoin{};
    // A late join receives only the poses already settled at connection.
    // New impacts and subsequent motion stay in each local simulation.
    std::unordered_map<unsigned,PropState> joinPoses;
    Clock::time_point joinedAt{};
    struct PageStamp { uint32_t seq; Clock::time_point at; };
    std::array<PageStamp,PropCount/16> propPages{};
    unsigned catchupEnd{},catchupPage{};
    breaks::Cursor broken;
    void resetProps(){
        broken={};
        relayBlasts={};
        beforeJoin=0;joinPoses.clear();
        joinedAt={};
        propCursor=sentProps=catchupEnd=catchupPage=0;
        propPages={};
    }
    uint32_t blastSeq{};
    Clock::time_point receivedBlastsAt{};
    Rockets launches{};
    Clock::time_point rocketAt{};
    uint32_t rocketSeq{};
    uint32_t fightSeq{};
    Clock::time_point fightAt{};
    SOCKET sock = INVALID_SOCKET;
    sockaddr_in peer{};
    uint32_t room = 0, seq = 0, received = 0;
    Pose remote{};
    Pose relay[3]{};
    uint32_t stamps[4]{};
    uint32_t members = 1;
    uint32_t localReady=0, peerReady=0, peerPage=0;
    bool leftBriefing=false;
    Clock::time_point last{}, next{};
    bool discover=false,wasPlaying=false;
    unsigned probes=0;
    bool reconnecting(Clock::time_point now) const {
        return !removedByHost && !hosting && wasPlaying && !active(now) && now-seen>=std::chrono::seconds(2);
    }
    bool started = false, live = false, hosting = false, searching = false;
    Clock::time_point heartbeat{}, seen{}, frame{};
    bool connected(Clock::time_point now) const {
        return seen != Clock::time_point{} && now - seen < std::chrono::seconds(3);
    }
    Link() = default;
    Link(uint32_t address, int port, int target, uint32_t key) : room(key) {
        hosting = port < target;
        discover=searching=!address;
        peer.sin_family = AF_INET;
        // Paired test processes only. Route through tests/lag_proxy.py.
        testProxy=address==htonl(INADDR_LOOPBACK) && std::getenv("BLACK_TEST_PAD") &&
            std::getenv("BLACK_LOCAL_PAIR") && std::getenv("BLACK_TEST_LAG");
        peer.sin_port = htons(target+(testProxy?1000:0));
        WSADATA ws{};
        if (!key || WSAStartup(MAKEWORD(2, 2), &ws))
            return;
        started = true;
        peer.sin_addr.s_addr=searching?INADDR_BROADCAST:address;
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(port);
        if (ntohl(peer.sin_addr.s_addr) >> 24 == 127)
            local.sin_addr = peer.sin_addr;
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
            return;
        u_long on = 1;
        BOOL allow = TRUE;
        if (bind(s, (sockaddr *)&local, sizeof(local)) || ioctlsocket(s, FIONBIO, &on) ||
            (searching && !hosting && setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&allow, sizeof(allow)))) {
            closesocket(s);
            return;
        }
        int receiveBuffer=1024*1024;
        setsockopt(s,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<const char*>(&receiveBuffer),sizeof(receiveBuffer));
        sock = s;
    }
    ~Link() {
        if (sock != INVALID_SOCKET)
            closesocket(sock);
        if (started)
            WSACleanup();
    }
    bool active(Clock::time_point now) const { return live && now - last < std::chrono::seconds(2); }
    void tick(const Pose &local, Clock::time_point now) {
        if (removedByHost || (!serverSeat && sock == INVALID_SOCKET))
            return;
        if(hosting && peerSeat>playerLimit()) return;
        bool playing = valid(local);
        if (playing)
            frame = now;
        if (!searching && now >= next && playing) {
            if(useAlly()) syncWorld(now);
            bool simulator=areaId ? controlsEnemies() : hosting;
            Packet out{0x344e4c42, room, ++seq, local};
            if(internetRate()){
                out.stamps[0]=uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
                if(hosting) for(int j=1;j<4;j++) out.stamps[j]=stamps[j];
            }
            if(!hosting) out.stamps[3]=clientKey(room);
            if (useAlly()) {
                out.combat = outgoing;
                for (unsigned i=0;i<12;++i)
                    out.combat.consumed[i]=pickups[(out.sequence%8)*12+i];
                for (unsigned i=0; i<RoundCount; ++i)
                    if (now-sentAt[i] > std::chrono::milliseconds(400)) out.combat.rounds[i]={};
                for (unsigned i=0; i<EnemyCount; ++i)
                    if (simulator && now-sampledAt[i] > std::chrono::milliseconds(500)) out.combat.enemies[i]={};
            }
            if (hosting) {
                std::memcpy(out.guests, relay, sizeof(relay));
                out.members = members | (friendlyFire()?FriendlyFireBit:0u);
            }
            out.members|=hosting ? (area<<8)|(assigned<<24)|(group<<27) : areaId<<8;
            // Client packets have no authority grant in bits 24..30.
            if(!hosting && (streamState&255u)<64) {
                out.members|=(streamState&63u)<<24;
                if(streamState&256u) out.members|=1u<<30;
            }
            if(simulator && areaId) out.members|=0x80000000u;
            if(useAlly()) waveCursor.write(out,hosting,incarnation(remote));
            transmit(&out,sizeof(out));
            // Guests retry until the host echoes the drop. Hosts rotate live
            // records for rejoining players, independent of AI area ownership.
            if(progress.level && progress.attempt && out.sequence%6==1 && !gunDrops.empty()){
                for(unsigned j=0;j<gunDrops.size();++j){
                    auto& r=gunDrops[dropCursor++%gunDrops.size()];
                    if((!hosting && !r.pending) || collectedItems.count(r.drop.key)) continue;
                    DropPacket page{0x57444c42,room,out.sequence,progress.level,progress.attempt,r.drop};
                    transmit(&page,sizeof(page));
                    break;
                }
            }
            if(hosting && peerSeat>=2 && peerSeat<=4 && progress.level &&
               now-pingAt>=std::chrono::milliseconds(500)) {
                pingAt=now;
                board.seats[0].respawnsUsed=used.load();
                ScorePacket probe{0x53424c4b,room,++pingSeq,progress.level,progress.attempt,session,board};
                transmit(&probe,sizeof(probe));
            }
            if(simulator && (!hosting || assigned==1) && progress.level && out.sequence%3==0) {
                LootPacket page{0x4c424c4b,room,out.sequence,progress.level,progress.attempt,areaId};
                bool any=false;
                for(unsigned i=0;i<64;i++) if(lootArea[i]==areaId && loot[i].key && now-lootAt[i]<std::chrono::milliseconds(350)) {
                    page.items[i]=loot[i]; any=true;
                }
                if(any) transmit(&page,sizeof(page));
            }
            if (useAlly()) {
                // Campaign allies always belong to P1, even in a split party.
                if(hosting && progress.level && (!internetRate() || out.sequence%2)) for(auto& f:followers) {
                    if(!f.packet.state.actor.key || now-f.at>std::chrono::milliseconds(300)) continue;
                    FollowerPacket msg{0x464b4c42,room,out.sequence,progress.level,progress.attempt,f.packet.state};
                    transmit(&msg,sizeof(msg));
                }
                EncounterPacket list=encounters;
                list.magic=simulator?0x434b4c42:0x444b4c42;
                list.room=room; list.sequence=out.sequence;
                // Only a complete pass over the current owner's native soldiers
                // can establish absence. Startup and takeover clear this stamp.
                bool needed=simulator && list.area && list.area==areaId &&
                    list.attempt==progress.attempt && list.controller==unsigned(slot.load());
                if(!simulator) for(unsigned i=0;i<EnemyCount;i++) {
                    if(now-requestedAt[i]>std::chrono::seconds(2)) list.entries[i]={};
                    needed|=list.entries[i].node!=0;
                }
                if(hosting && !simulator && peerSeat==assigned) list.magic=0x52455101;
                if(needed && (!internetRate() || out.sequence%6==1) && (!hosting || assigned==1 || (peerSeat==assigned && assigned==unsigned(enemyOwner())))) transmit(&list,sizeof(list));
                breaks::Page page;
                if(auto bytes=broken.write(page,hosting,incarnation(remote),room,now)) transmit(&page,bytes);
                auto& props=hosting?worldProps:localProps;
                if(props.count) {
                    unsigned pages=(props.count+15)/16;
                    auto sendPage=[&](unsigned index){
                        PropPacket page{0x394b4c42,room,out.sequence,index,progress.level,progress.attempt,{}};
                        auto count=std::min(16u,props.count-16*index);
                        std::memcpy(page.items,props.items+16*index,count*sizeof(PropState));
                        // Page boundaries can straddle the join. Mark individual
                        // cues on the outbound copy, never the shared journal.
                        if(hosting) for(unsigned j=0;j<count;j++){
                            auto& item=page.items[j];
                            if(item.transition==SettledProp){
                                auto it=joinPoses.find(index*16+j);
                                item=it==joinPoses.end()?PropState{}:it->second;
                            }else if(item.cue() && (!active(now) || index*16+j<beforeJoin))
                                item.force=-1;
                        }
                        transmit(&page,sizeof(page));
                    };
                    // Once the guest is playing, prime its journal twice. Bound
                    // bursts so movement still has room on a relayed connection.
                    if(catchupEnd && catchupEnd<=pages && active(now)){
                        for(unsigned i=0;i<3 && catchupEnd;++i){
                            sendPage(catchupPage%catchupEnd);
                            if(++catchupPage==2*catchupEnd) catchupEnd=0;
                        }
                    }
                    const bool internet=internetRate();
                    if(!internet || !(out.sequence&3)){
                        unsigned turn=internet?out.sequence/4:out.sequence;
                        if(sentProps<props.count && (turn&1)){
                            unsigned index=sentProps/16;
                            sentProps=std::min(props.count,16*(index+1));
                            sendPage(index);
                        }else if(!catchupEnd) sendPage(propCursor++%pages);
                    }
                }
                FightPacket f{0x374b4c42,room,out.sequence,fight};
                // Loopback fixture: lose every ordinary death notification.
                static const bool omitDeaths=std::getenv("BLACK_TEST_PAD") &&
                    std::getenv("BLACK_TEST_FIGHT") && std::getenv("BLACK_TEST_MISS_DEATH");
                if(omitDeaths) for(auto& d:f.data.dead) d={};
                if(simulator && (!hosting || assigned==1)) {
                    RocketPacket rp{0x524b4c42,room,out.sequence,{}};
                    bool firing=false;
                    for(unsigned j=0;j<4;j++) if(rockets.items[j].id && now-launched[j]<std::chrono::milliseconds(1000)) {
                        rp.data.items[j]=rockets.items[j];
                        firing=true;
                    }
                    if(firing) transmit(&rp,sizeof(rp));
                    Cast c=cast;
                    c.magic=0x414b4c42;c.room=room;c.sequence=out.sequence;
                    for(unsigned i=0;i<EnemyCount;i++)
                        if(now-castAt[i]>std::chrono::milliseconds(300)) c.actors[i]={};
                    transmit(&c,sizeof(c));
                    // Schedule full poses per receiver. Three per tick bounds
                    // bursts. Overdue distant actors still get a turn in crowds.
                    static const bool baseline=std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_FULL_BONES");
                    struct Due { unsigned index,priority; };
                    Due due[EnemyCount];
                    unsigned count=0;
                    for(unsigned j=0;j<EnemyCount;j++) {
                        unsigned i=(boneCursor+j)%EnemyCount;
                        if(!c.actors[i].key || bones[i].pose.key!=c.actors[i].key ||
                           now-bones[i].at>std::chrono::milliseconds(150)) continue;
                        unsigned interval=1;
                        if(internetRate() && compactPeer && !baseline){
                            const auto& e=outgoing.enemies[i];
                            float x=e.feet[0]-remote.eye[0],y=e.feet[1]-remote.eye[1],z=e.feet[2]-remote.eye[2];
                            bool idle=now-motionAt[i]<std::chrono::milliseconds(200) &&
                                now-sampledAt[i]<std::chrono::milliseconds(200) &&
                                gait[i].stationary(c.actors[i],motion.states[i],now);
                            interval=idle || (e.key==c.actors[i].key && x*x+y*y+z*z>30.f*30.f)?6:2;
                        }
                        unsigned age=out.sequence-lastBone[i];
                        if(lastBone[i] && age<interval) continue;
                        due[count++]={i,lastBone[i]?age-interval:~0u};
                    }
                    if(internetRate() && count>3){
                        std::partial_sort(due,due+3,due+count,[](Due a,Due b){return a.priority>b.priority;});
                        count=3;
                    }
                    for(unsigned j=0;j<count;++j){
                        unsigned i=due[j].index;
                        lastBone[i]=out.sequence;
                        BonesPacket packet{0x424b4c42,room,out.sequence,i,bones[i].pose};
                        transmit(&packet,sizeof(packet));
                        boneCursor=(i+1)%EnemyCount;
                    }
                    MotionPacket m=motion;
                    m.magic=0x384b4c42; m.room=room; m.sequence=out.sequence;
                    for(unsigned i=0;i<EnemyCount;i++)
                        if(now-motionAt[i]>std::chrono::milliseconds(500)) m.states[i]={};
                    transmit(&m,sizeof(m));
                }
                BlastPacket batch{0x354b4c42,room,out.sequence,{}};
                bool pending=false;
                for(unsigned i=0;i<BlastCount;i++)
                    if(blasts.events[i].id && (!hosting || (active(now) && blastAt[i]>=joinedAt)) && now-blastAt[i]<std::chrono::milliseconds(1500)) {
                        batch.data.events[i]=blasts.events[i];
                        pending=true;
                    }
                if(pending) transmit(&batch,sizeof(batch));
                for(unsigned i=0;i<VolleyCount;i++)
                    if(now-shotAt[i]>std::chrono::milliseconds(750)) f.data.shots[i]={};
                if(!areaId || (simulator && (!hosting || assigned==1))) transmit(&f,sizeof(f));
            }
            const auto period = std::chrono::microseconds(16667);
            next = now - next >= period ? now + period : next + period;
        }
        bool lost=playing && reconnecting(now);
        // Text belongs to the room. The two endpoints can be on different
        // pages, or one can still be saving while the other is in the lobby.
        if(!searching && (playing || connected(now)) && now>=nextChat &&
           now-chatActivity<std::chrono::milliseconds(1200)) {
            nextChat=now+std::chrono::milliseconds(140);
            for(auto& e:chat) {
                auto m=e.msg;
                if(m.magic!=SquadText && !(m.magic==DownNotice && playing && progress.level)) continue;
                if(!m.sequence || now-e.at>=std::chrono::milliseconds(1200) ||
                   (hosting ? m.source==peerSeat : m.source!=unsigned(slot.load()))) continue;
                m.room=room;
                transmit(&m,sizeof(m));
            }
        }
        if ((!searching || !hosting) && now >= heartbeat && (!playing || upcoming || searching || lost || (!hosting && !active(now)))) {
            Packet hello{0x354e4c42, room, 0, {}};
            hello.stamps[0]=coopbuild::id;
            if(!hosting){hello.stamps[3]=clientKey(room);hello.stamps[2]=session;}
            hello.members = (1u<<29) | (members&15) | localReady | (hosting ? ((choice.load()+1)<<8) : ((localReady&64)?((choice.load()+1)<<8):0));
            // The title hello reserves bits 16-22 for the host's respawn limit.
            if(hosting) hello.members|=(respawnLimit()<<16)|sessionFlags(RulePacket::Hello);
            if(hosting && friendlyFire()) hello.members|=FriendlyFireBit;
            transmit(&hello,sizeof(hello));
            if(lost) ++probes;
            heartbeat = now + std::chrono::milliseconds(lost?1000:350);
        }
        if(!searching && now>=nextCampaign && (progress.level || nextState || upcoming || now<skipUntil)) {
            CampaignPacket packet{0x454b4c42,room,++campaignSeq,now<skipUntil?skipKey:0,progress,missionFailed?unsigned(Failed):nextState};
            if(missionFailed && nextState==ReturnLobby) packet.next|=ReturnLobby;
            if(hosting && upcoming && !packet.next)
                packet.next=Between|(upcoming<<8);
            if(!hosting && entryMap.page && (packet.next&AtSelect)){
                packet.progress.level=entryMap.level;
                packet.progress.attempt=entryMap.attempt;
            }
            if(hosting && playing && areaId && progress.level && !packet.next) {
                packet.mission=1+(areaId>>8);
                packet.returning=unsigned(wasPlaying);
                auto pages=(collectedItems.size()+95)/96;
                if(pages) {
                    auto first=(packet.sequence%pages)*96;
                    std::copy_n(pickupJournal+first,std::min<size_t>(96,collectedItems.size()-first),packet.items);
                }
            }
            if(hosting) packet.returning|=retryFlags()|(limit.load()<<8)|sessionFlags();
            if((areaId>>8)==6 && !packet.next) packet.returning|=dockFlags;
            if(packet.next&Commit) packet.items[0]=hosting?startTicket:acceptedTicket;
            transmit(&packet,sizeof(packet));
            nextCampaign=now+std::chrono::milliseconds(50);
        }
        for (int i = 0; i < 192; i++) {
            Packet in{};
            sockaddr_in from{};
            int size = sizeof(from);
            int n;
#ifdef BLACK_ONLINE
            if(serverSeat) {
                from=peer;
                n=online::receive(serverSeat,&in,sizeof(in));
            } else
#endif
            n=recvfrom(sock, (char *)&in, sizeof(in), 0, (sockaddr *)&from, &size);
            if (n == SOCKET_ERROR)
                break;
            if(n==sizeof(LanMessage) && (in.magic==LanList || in.magic==LanReserve)) {
                if(hosting && !serverSeat) answerLan(sock,from,in,now);
                continue;
            }
            bool known=!searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr;
            n=internetRate()?eosReader.receive(in,n,known):reader.receive(in,n,known);
            if(!n) continue;
            if(in.magic==BootTag && n==sizeof(BootPacket)){
                BootPacket notice{};
                std::memcpy(&notice,&in,sizeof notice);
                if(!hosting && known && notice.room==room && notice.client==clientKey(room) &&
                   notice.identity==session && session){
                    banNotice=notice.ban!=0;
                    removedByHost=true;
                    return;
                }
                continue;
            }
            if(hosting && (!roomBans.empty() || !kickedSessions.empty())){
                bool hello=in.magic==0x354e4c42 && !in.sequence;
                if(n==sizeof(Packet) && in.room==room && (hello || in.magic==0x344e4c42)){
                    auto key=in.stamps[3];
                    auto id=hello?in.stamps[2]:incarnation(in.pose);
                    bool banned=roomBans.count(key)!=0;
                    if(!key || banned || kickedSessions.count(connectionKey(key,id))){
                        if(key && (known || searching)){
                            BootPacket reply{BootTag,room,key,id,unsigned(banned)};
                            if(serverSeat) transmit(&reply,sizeof reply);
                            else sendto(sock,(char*)&reply,sizeof reply,0,(sockaddr*)&from,sizeof from);
                        }
                        continue;
                    }
                }else if(!client)continue;
            }
            if(in.magic==breaks::Magic){
                if(known && useAlly() && in.room==room && n>=int(breaks::Header) && n<=int(sizeof(breaks::Page))){
                    breaks::Page page{};
                    std::memcpy(&page,&in,n);
                    broken.read(page,n,hosting,incarnation(remote));
                }
                continue;
            }
            if(in.magic==audit::Report || in.magic==audit::Repair) {
                if(!searching && useAlly() && from.sin_port==peer.sin_port &&
                   from.sin_addr.s_addr==peer.sin_addr.s_addr)
                    receiveAudit(in,n,now);
                continue;
            }
            if(n==sizeof(Election) && in.magic==0x41424c4b){
                Election ack{};
                std::memcpy(&ack,&in,sizeof ack);
                if(hosting && known && !serverSeat && transfer.target && ack.room==room &&
                   ack.host==session && ack.level==progress.level && ack.attempt==progress.attempt &&
                   ack.successor==transfer.target && ack.voters==transfer.ticket &&
                   peerSeat>=2 && peerSeat<=4 && ack.sender==peerSeat &&
                   ack.identity==transfer.identities[peerSeat-1])
                    transfer.ready|=1u<<(peerSeat-1);
                continue;
            }
            if(n==sizeof(Election) && (in.magic==0x56424c4b || in.magic==0x48424c4b)) {
                if(!hosting && in.room==room && wasPlaying && now-seen>std::chrono::seconds(3))
                    electionMessage(in,from,now);
                continue;
            }
            if(in.magic==0x54424c4b || in.magic==0x55424c4b) {
                if(!hosting && !searching && (active(now) || (wasPlaying && connected(now) && (missionFailed || nextState))) && in.room==room &&
                   from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr){
                    acceptBackup(in,n,incarnation(remote),now);
                    auto& t=backup.team;
                    if(!serverSeat && t.transfer && t.successor==successor(t) && eligible(t) &&
                       backup.updated==now && t.host==incarnation(remote)){
                        Election ack{0x41424c4b,room,t.host,t.level,t.attempt,t.transfer,t.successor,unsigned(slot.load()),session};
                        transmit(&ack,sizeof ack);
                    }
                }
                continue;
            }
            if(!hosting && !searching && in.room==room && from.sin_port==peer.sin_port &&
               from.sin_addr.s_addr==peer.sin_addr.s_addr && (in.magic&0xfffffff0u)==0x524c5900u) {
                unsigned id=in.magic&15, channel=id/3;
                if(channel>=3) continue;
                auto& events=relayed[id%3];
                if(now-events.at[channel]<std::chrono::seconds(2) && int32_t(in.sequence-events.seq[channel])<=0) continue;
                if(channel==0 && n==sizeof(Packet)) {
                    events.combat=in.combat;
                    for(auto key:events.combat.consumed) rememberPickup(key,false);
                }
                else if(channel==1 && n==sizeof(BlastPacket)) {
                    BlastPacket b{};
                    std::memcpy(&b,&in,sizeof(b));
                    events.blasts=b.data;
                } else if(channel==2 && n==sizeof(PropPacket)) {
                    PropPacket page{};
                    std::memcpy(&page,&in,sizeof(page));
                    if(page.page>=PropCount/16 || page.level!=progress.level || page.attempt!=progress.attempt) continue;
                    for(auto& item:page.items) if(item.transition!=SettledProp && item.transition!=ScriptProp) rememberProp(worldProps,item);
                } else continue;
                events.seq[channel]=in.sequence;
                events.at[channel]=now;
                continue;
            }
            if(n==sizeof(CampaignPacket) && in.magic==0x454b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-campaignAt>std::chrono::seconds(2) || int32_t(in.sequence-campaign.sequence)>0)) {
                std::memcpy(&campaign,&in,sizeof(campaign));
                campaignAt=now;
                // A lost reply must not strand P1 once this client leaves
                // the briefing. Echo only this previously accepted launch.
                if(!hosting && acceptedTicket && campaign.items[0]==acceptedTicket &&
                   campaign.next==acceptedPage && now-lastAck>=std::chrono::milliseconds(80)){
                    CampaignPacket ack=campaign;
                    ack.sequence=++campaignSeq;ack.next&=~AllHere;
                    transmit(&ack,sizeof(ack));lastAck=now;
                }
                if(!hosting && (campaign.returning&(1u<<28))) {
                    readSessionFlags(campaign.returning);
                    limit=((campaign.returning>>8)&127)%100;
                }
                if(!hosting && campaign.mission && campaign.progress.level==progress.level &&
                   campaign.progress.attempt==progress.attempt)
                    for(auto key:campaign.items) rememberPickup(key,false);
                continue;
            }
            if(n==sizeof(FollowerPacket) && in.magic==0x464b4c42) {
                if(hosting || searching || in.room!=room || from.sin_port!=peer.sin_port ||
                   from.sin_addr.s_addr!=peer.sin_addr.s_addr) continue;
                FollowerPacket msg{};
                std::memcpy(&msg,&in,sizeof(msg));
                if(!msg.level || msg.level!=progress.level || msg.attempt!=progress.attempt ||
                   !msg.state.actor.key || msg.state.bones.count>32) continue;
                auto* dest=&followers[0];
                for(auto& f:followers) {
                    if(f.packet.state.actor.key==msg.state.actor.key) {dest=&f;break;}
                    if(f.at<dest->at) dest=&f;
                }
                if(now-dest->at>std::chrono::seconds(1) || dest->packet.state.actor.key!=msg.state.actor.key ||
                   int32_t(msg.sequence-dest->packet.sequence)>0) *dest={msg,now};
                continue;
            }
            if(n==sizeof(ChatPacket) && (in.magic==SquadText || in.magic==DownNotice)) {
                if(!known || in.room!=room || (!active(now) && !connected(now))) continue;
                ChatPacket m{};
                std::memcpy(&m,&in,sizeof(m));
                if(m.magic==DownNotice && (!active(now) || !progress.level ||
                   m.level!=progress.level || m.attempt!=progress.attempt)) continue;
                auto sender=active(now)?incarnation(remote):helloIdentity;
                if(m.source<1 || m.source>4 || m.source==unsigned(slot.load()) || !m.identity ||
                   (hosting && (m.source!=peerSeat || m.identity!=sender))) continue;
                if(hosting && m.magic==DownNotice) {
                    auto name=cleanName(remote.name);
                    if(name.empty()) name="P"+std::to_string(m.source);
                    std::snprintf(m.text,sizeof m.text,"%s",name.c_str());
                }
                auto j=m.source-1;
                if(chatIdentity[j]==m.identity && int32_t(m.sequence-chatSeen[j])<=0) continue;
                chatIdentity[j]=m.identity; chatSeen[j]=m.sequence;
                appendChat(m,now);
                continue;
            }
            if(n==sizeof(ScorePacket) && in.magic==0x53424c4b) {
                if(searching || in.room!=room || from.sin_port!=peer.sin_port ||
                   from.sin_addr.s_addr!=peer.sin_addr.s_addr || !active(now)) continue;
                ScorePacket m{};
                std::memcpy(&m,&in,sizeof(m));
                if(!progress.level || m.level!=progress.level || m.attempt!=progress.attempt) continue;
                if(!hosting) {
                    if(scoreSession==m.session && int32_t(m.sequence-lastReply)<=0) continue;
                    scoreSession=m.session; lastReply=m.sequence;
                    board=m.totals;
                    m.session=session;
                    std::copy_n(localKills,4,m.kills);
                    m.deaths=localDeaths;
                    m.totals.seats[slot-1].respawnsUsed=used.load();
                    transmit(&m,sizeof(m));
                } else if(peerSeat>=2 && peerSeat<=4 && m.sequence==pingSeq && m.sequence!=lastReply &&
                          m.session==incarnation(remote)) {
                    lastReply=m.sequence;
                    auto& row=board.seats[peerSeat-1];
                    row.respawnsUsed=std::min(m.totals.seats[peerSeat-1].respawnsUsed,99u);
                    row.ping=unsigned(std::clamp<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(now-pingAt).count(),1,9999));
                    if(scoreSession!=m.session) {
                        scoreSession=m.session; priorDeaths=0;
                        std::fill_n(priorKills,4,0u);
                    }
                    if(m.deaths>=priorDeaths && m.deaths<=65535) {
                        row.deaths+=m.deaths-priorDeaths; priorDeaths=m.deaths;
                    }
                    for(int j=0;j<4;j++) if(m.kills[j]>=priorKills[j] && m.kills[j]<=65535) {
                        board.seats[j].kills+=m.kills[j]-priorKills[j]; priorKills[j]=m.kills[j];
                    }
                }
                continue;
            }
            if(n==sizeof(DropPacket) && in.magic==0x57444c42){
                if(known && in.room==room && active(now)){
                    DropPacket page{};
                    std::memcpy(&page,&in,sizeof(page));
                    if(page.level==progress.level && page.attempt==progress.attempt &&
                       (!hosting || (page.drop.key&3u)==peerSeat-1))
                        rememberDrop(page.drop,false);
                }
                continue;
            }
            if(n==sizeof(EncounterPacket) && in.magic==0x434b4c42) {
                EncounterPacket list;
                std::memcpy(&list,&in,sizeof(list));
                // The host can forward a remote area's roster without loading it.
                if(!list.area || list.area!=(hosting?area:areaId) ||
                   list.controller!=(hosting?assigned:unsigned(enemyOwner())) ||
                   list.attempt!=progress.attempt) continue;
            }
            bool enemyPacket=(n==sizeof(LootPacket) && in.magic==0x4c424c4b) ||
                (n==sizeof(EncounterPacket) && in.magic==0x434b4c42) ||
                (n==sizeof(Cast) && in.magic==0x414b4c42) ||
                (n==sizeof(BonesPacket) && in.magic==0x424b4c42) ||
                (n==sizeof(MotionPacket) && in.magic==0x384b4c42) ||
                (n==sizeof(RocketPacket) && in.magic==0x524b4c42) ||
                (n==sizeof(FightPacket) && in.magic==0x374b4c42);
            if(areaId && hosting && (enemyPacket || (n==sizeof(EncounterPacket) && in.magic==0x444b4c42 && assigned!=1))) {
                if(active(now) && in.room==room && from.sin_port==peer.sin_port &&
                   from.sin_addr.s_addr==peer.sin_addr.s_addr && assigned>=2 &&
                   ((assigned==peerSeat)==enemyPacket)) {
                    routeEnemy(in,n,now);
                    if(!enemyPacket || area!=areaId || assigned!=unsigned(enemyOwner())) continue;
                } else continue;
            }
            if(n==sizeof(LootPacket) && in.magic==0x4c424c4b) {
                if(!searching && in.room==room && from.sin_port==peer.sin_port &&
                   from.sin_addr.s_addr==peer.sin_addr.s_addr && !controlsEnemies()) {
                    LootPacket m{};
                    std::memcpy(&m,&in,sizeof(m));
                    if(m.area==areaId && m.level==progress.level && m.attempt==progress.attempt &&
                       (now-lootReceived>std::chrono::milliseconds(600) || int32_t(m.sequence-receivedLoot.sequence)>0)) {
                        receivedLoot=m; lootReceived=now;
                    }
                }
                continue;
            }
            if(!hosting && n==sizeof(EncounterPacket) && in.magic>=0x52455101 && in.magic<=0x52455104 &&
               in.room==room && !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr) {
                unsigned j=in.magic-0x52455101;
                if(controlsEnemies() && sameArea(j+1) && (now-requestTimes[j]>std::chrono::seconds(2) ||
                   int32_t(in.sequence-requests[j].sequence)>0)) {
                    std::memcpy(&requests[j],&in,sizeof(EncounterPacket));
                    requestTimes[j]=now;
                }
                continue;
            }
            if(n==sizeof(EncounterPacket) && in.magic==((hosting && controlsEnemies())?0x444b4c42u:0x434b4c42u) &&
               in.room==room && !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-encounterAt>std::chrono::seconds(2) || int32_t(in.sequence-incomingEncounters.sequence)>0)) {
                std::memcpy(&incomingEncounters,&in,sizeof(incomingEncounters));
                encounterAt=now;
                continue;
            }
            if((areaId || !hosting) && n==sizeof(BonesPacket) && in.magic==0x424b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr) {
                BonesPacket b{};
                std::memcpy(&b,&in,sizeof(b));
                if(b.index<EnemyCount && b.pose.count<=32 && b.pose.key) {
                    auto& prev=bones[b.index];
                    if(b.pose.count) prev.receive(b.pose,b.sequence,now,internetRate());
                }
                continue;
            }
            if((areaId || !hosting) && n==sizeof(Cast) && in.magic==0x414b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-rosterAt>std::chrono::seconds(2) || int32_t(in.sequence-roster.sequence)>0)) {
                std::memcpy(&roster,&in,sizeof(roster));
                rosterAt=now;
                continue;
            }
            if((areaId || !hosting) && n==sizeof(MotionPacket) && in.magic==0x384b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-moveAt>std::chrono::seconds(2) || int32_t(in.sequence-movement.sequence)>0)) {
                std::memcpy(&movement,&in,sizeof(movement));
                moveAt=now;
                continue;
            }
            if(n==sizeof(PropPacket) && in.magic==0x394b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr) {
                PropPacket page{};
                std::memcpy(&page,&in,sizeof(page));
                if(page.page>=PropCount/16 || page.level!=progress.level || page.attempt!=progress.attempt) continue;
                // Reordering across different pages is harmless.
                auto& stamp=propPages[page.page];
                if(stamp.at!=Clock::time_point{} && now-stamp.at<=std::chrono::seconds(2) &&
                   int32_t(in.sequence-stamp.seq)<=0) continue;
                stamp={in.sequence,now};
                for(auto& item:page.items) if(!hosting || (item.transition!=SettledProp && item.transition!=ScriptProp)) rememberProp(worldProps,item);
                if(hosting) forward(in,n,now);
                continue;
            }
            if(n==sizeof(BlastPacket) && in.magic==0x354b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-receivedBlastsAt>std::chrono::seconds(2) || int32_t(in.sequence-blastSeq)>0)) {
                BlastPacket batch{};
                std::memcpy(&batch,&in,sizeof(batch));
                receivedBlasts=batch.data;
                blastSeq=in.sequence;
                receivedBlastsAt=now;
                if(hosting) forward(in,n,now);
                continue;
            }
            if(n==sizeof(RocketPacket) && in.magic==0x524b4c42 && in.room==room &&
               !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
               (now-rocketAt>std::chrono::seconds(2) || int32_t(in.sequence-rocketSeq)>0)) {
                RocketPacket rp{};
                std::memcpy(&rp,&in,sizeof(rp));
                launches=rp.data;
                rocketSeq=in.sequence;
                rocketAt=now;
                continue;
            }
            if (n==sizeof(FightPacket) && in.magic==0x374b4c42 && in.room==room &&
                !searching && from.sin_port==peer.sin_port && from.sin_addr.s_addr==peer.sin_addr.s_addr &&
                (now-fightAt>std::chrono::seconds(2) || int32_t(in.sequence-fightSeq)>0)) {
                FightPacket f{};
                std::memcpy(&f,&in,sizeof(f));
                incoming=f.data;
                fightSeq=in.sequence;
                fightAt=now;
                continue;
            }
            // A NAT can rewrite the guest source port. Learn the return endpoint
            // only from a valid hello on a vacant seat, never from gameplay data.
            bool hello=n==sizeof(in) && in.magic==0x354e4c42 && !in.sequence;
            if (n != sizeof(in) || (from.sin_port!=peer.sin_port && !(hosting && searching && hello)) || in.room != room ||
                (!searching && from.sin_addr.s_addr != peer.sin_addr.s_addr))
                continue;
            if (in.magic == 0x354e4c42 && !in.sequence) {
                if(in.stamps[0]!=coopbuild::id) continue;
                if(hosting) helloIdentity=in.stamps[2];
                if(hosting && !live) client=in.stamps[3];
                if (searching) {
                    peer = from;
                    searching = false;
                    heartbeat = {};
                }
                if (!hosting)
                    members = in.members & 15;
                if(!hosting) {
                    teamDamage=(in.members&FriendlyFireBit)!=0;
                    readSessionFlags(in.members,RulePacket::Hello);
                    unsigned lives=(in.members>>16)&127;
                    if(lives<=99) limit=lives;
                }
                peerReady=in.members&0x70;
                compactPeer=(in.members&(1u<<29))!=0;
                unsigned selected=(in.members>>8)&15;
                peerPage=selected>=1 && selected<=8?selected:0;
                // Sending the acknowledgement also pumps incoming hellos. A
                // delayed pre-launch selection must not change the accepted page.
                if(!hosting && !entryMap.page && !(localReady&64) && peerPage) choice=peerPage-1;
                seen = now;
                continue;
            }
            if (in.magic != 0x344e4c42 || !valid(in.pose) || (searching && hosting))
                continue;
            if (active(now) && int32_t(in.sequence - received) <= 0)
                continue;
            if (searching) {
                peer = from;
                searching = false;
            }
            if(!active(now) && incarnation(remote)!=incarnation(in.pose)) {
                repairs={}; lastAudit=nextAudit={};
                campaignAt=receivedBlastsAt=encounterAt=rosterAt=moveAt=fightAt=rocketAt={};
                resetProps(); receivedBlasts={}; incomingEncounters={}; incoming={};
                movement={}; roster={}; launches={}; assigned=0;
            }
            if(hosting && (!active(now) || incarnation(remote)!=incarnation(in.pose))){
                beforeJoin=worldProps.count;
                joinPoses.clear();
                for(unsigned j=0;j<beforeJoin;j++)
                    if(worldProps.items[j].transition==SettledProp) joinPoses.emplace(j,worldProps.items[j]);
                joinedAt=now;
                catchupPage=0;
                catchupEnd=(worldProps.count+15)/16;
                sentProps=worldProps.count;
            }
            wasPlaying=true;
            probes=0;
            last = seen = now;
            live = true;
            received = in.sequence;
            if(!hosting) teamDamage=(in.members&FriendlyFireBit)!=0;
            bool wavesReady=waveCursor.read(in,hosting,assigned==peerSeat && area==((in.members>>8)&65535));
            if(hosting)client=in.stamps[3];
            remote = in.pose;
            stamps[0]=in.stamps[0];
            if(!hosting) for(int j=1;j<4;j++) stamps[j]=in.stamps[j];
            combat = in.combat;
            for(auto key:combat.consumed) rememberPickup(key,false);
            if(hosting) {
                unsigned reported=(in.members>>8)&65535;
                if(area!=reported) {assigned=0; encounterAt={};}
                area=reported;
                peerUnit=((in.members>>24)&63u)|((in.members>>22)&256u);
                reportedOwner=bool(in.members>>31);
                // Health and accumulated damage share the same wire field.
                // During a handoff never interpret a former controller's HP as a hit.
                if(areaId && (assigned==0 || bool(in.members>>31)!=(assigned==peerSeat))) {
                    for(auto& e:in.combat.enemies) e={};
                    combat=in.combat;
                }
                forward(in,n,now);
            } else if(((in.members>>8)&65535)==areaId) {
                unsigned grant=(in.members>>24)&7,mask=(in.members>>27)&15;
                // A newly arrived area owner must see the spent triggers
                // before it is allowed to run its fresh local spawners.
                if(grant==unsigned(slot.load()) && owner.load()!=slot.load() && !wavesReady) grant=0;
                if(slot>=1 && grant>=1 && grant<=4 && (mask&(1u<<(grant-1))) && (mask&(1u<<(slot-1)))) {
                    areaMask=mask;
                    if(bool(in.members>>31)!=(grant==1))
                        for(auto& e:combat.enemies) e={};
                    if(owner.exchange(grant)!=int(grant)) {
                        encounterAt=rosterAt=moveAt=fightAt=rocketAt={};
                        incomingEncounters={}; incoming={}; movement={}; roster={}; launches={};
                        encounters={}; fight={}; cast={}; motion={}; rockets={};
                        for(auto& t:requestTimes) t={};
                        for(auto& peer:relayed) for(auto& e:peer.combat.enemies) e={};
                        for(auto& b:bones) b={};
                        for(auto& e:outgoing.enemies) e={};
                    }
                }
            }
            if (!hosting) {
                members = in.members & 15;
                for (int i = 0; i < 3; i++)
                    relay[i] = valid(in.guests[i]) ? in.guests[i] : Pose{};
            }
        }
        // A slow level load can stall the game thread while valid packets
        // are waiting in Winsock. Check expiry only after draining the socket.
        // Release a silent LAN endpoint so a restarted guest can reclaim its
        // fixed seat even after a DHCP change. Never replace an active peer.
        if(discover && !searching && seen!=Clock::time_point{} && !connected(now) &&
           now-seen>std::chrono::seconds(5)) {
            searching=true;
            peer.sin_addr.s_addr=INADDR_BROADCAST;
            peerReady=helloIdentity=0;compactPeer=false;
            live=false;
            campaignAt={};
            heartbeat={};
        }
    }
};
static std::atomic<bool> ally{false};
static Clock::time_point driven{};

bool useAlly() { return ally.load(); }
void useAlly(bool on) { ally = on; }
static std::mutex gate;
static std::atomic<bool> packOnY{};
void setPackLayout(unsigned nativeButton){packOnY=nativeButton==19;}
PackLayout packLayout(){return {packOnY.load()};}
static std::atomic<PackAction> packState{},packEvent{};
void packInput(bool down,bool allowed) {
    static PackButton button;
    auto action=button.poll(down,allowed,GetTickCount64());
    if(!allowed || action==PackAction::Self || action==PackAction::Give) packEvent=action;
    packState=action==PackAction::Holding?action:PackAction::Idle;
}
PackAction packAction() {
    auto event=packEvent.exchange(PackAction::Idle);
    return event==PackAction::Idle?packState.load():event;
}
static Pose roster[4]{};
static std::string cleanName(const char* data) {
    std::string name;
    for(int i=0;i<12 && data[i];++i) {
        char c=data[i];
        if(c>='a' && c<='z') c-=32;
        if((c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' ||
           (c==' ' && !name.empty() && name.back()!=' ')) name+=c;
    }
    if(!name.empty() && name.back()==' ') name.pop_back();
    return name;
}
static std::string myName=[] {
    char buf[13]{};
    if(auto f=std::fopen("coop-name.txt","rb")) {
        std::fread(buf,1,12,f); std::fclose(f);
    }
    return cleanName(buf);
}();
std::string configuredName() { std::lock_guard lock(gate); return myName; }
void setName(std::string name) {
    std::lock_guard lock(gate);
    myName=cleanName(name.c_str());
    if(auto f=std::fopen("coop-name.txt","wb")) {
        std::fputs(myName.c_str(),f); std::fclose(f);
    }
}
static std::string label(int seat) {
    auto name=seat==slot?myName:seat>=1 && seat<=4?cleanName(roster[seat-1].name):std::string{};
    return name.empty()?"P"+std::to_string(seat):name;
}
std::string playerName(int seat) { std::lock_guard lock(gate); return label(seat); }
void collectibleProgress(unsigned flags,unsigned done,unsigned total) {
    if(!done || done>total || !(flags&0x3c)) return;
    std::lock_guard lock(gate);
    if(notices.size()>=16) notices.pop_front();
    notices.push_back({flags,done,total});
}
bool collectibleNotice(char (&line)[32]) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(noticeUntil!=Clock::time_point{} && now>=noticeUntil) {
        if(!notices.empty()) notices.pop_front();
        noticeUntil={};
    }
    if(notices.empty()) return false;
    if(noticeUntil==Clock::time_point{}) noticeUntil=now+std::chrono::seconds(4);
    auto n=notices.front();
    auto label=n.flags&4?"BLACKMAIL":n.flags&8?"INTEL":n.flags&16?"RECON":"ARMAMENT";
    std::snprintf(line,sizeof line,"%s  %u/%u",label,n.done,n.total);
    return true;
}
void healedBy(int seat) {
    std::lock_guard lock(gate);
    if(!slot || seat==slot || seat<1 || seat>4) return;
    ChatPacket m{HealNotice,0,++chatSeq,progress.level,progress.attempt,unsigned(slot.load()),session};
    std::snprintf(m.text,sizeof m.text,"%s",label(seat).c_str());
    appendChat(m,Clock::now());
}
ChatView chatView(){
    std::lock_guard lock(gate);
    ChatView v{};v.editing=typing();
    if(slot && !localScoreFallen) for(int i=0;i<4;++i) {
        const auto& p=roster[i];
        if(i+1==slot || !valid(p) || !(p.equipped&Fallen) || !(p.trigger&Down) ||
           watchedSeat(p)!=unsigned(slot.load())) continue;
        if(!v.spectators.empty()) v.spectators+=", ";
        v.spectators+=label(i+1);
    }
    if(!v.spectators.empty()) v.spectators+=" spectating you";
    std::memcpy(v.draft,draft,sizeof(draft));
    for(int i=0;i<4;i++) if(chat[i].msg.sequence &&
       (v.editing || Clock::now()-chat[i].at<std::chrono::seconds(9))) {
        const auto& msg=chat[i].msg;
        v.down[i]=msg.magic==DownNotice;
        v.healed[i]=msg.magic==HealNotice;
        if(msg.magic==AdminNotice) std::snprintf(v.lines[i],sizeof v.lines[i],"%s",msg.text);
        else if(v.healed[i]) std::snprintf(v.lines[i],sizeof v.lines[i],"%.12s healed you",msg.text);
        else if(v.down[i]) std::snprintf(v.lines[i],sizeof v.lines[i],"%.12s down",msg.text);
        else {
            auto name=cleanName(msg.name);
            if(name.empty()) name="P"+std::to_string(msg.source);
            std::snprintf(v.lines[i],sizeof v.lines[i],"%s  %s",name.c_str(),msg.text);
        }
    }
    return v;
}
static bool moderationCommand(const char* text);
void chatKey(int key){
    std::lock_guard lock(gate);
    if(!slot) return;
    if(!editing){if(key=='Y'){draft[0]=0;editing=true;}return;}
    auto n=std::strlen(draft);
    if(key==13 || key==27){
        if(key==13 && n && !moderationCommand(draft)) {
            ChatPacket m{SquadText,0,++chatSeq,0,0,unsigned(slot.load()),session};
            std::memcpy(m.text,draft,n);
            std::memcpy(m.name,myName.data(),std::min(myName.size(),sizeof m.name));
            appendChat(m,Clock::now());
        }
        draft[0]=0;editing=false;
    } else if(key==8 && n) draft[n-1]=0;
    else if(key>=32 && key<=126 && chatChar(key) && n<ChatLimit) {
        draft[n]=char(key);draft[n+1]=0;
    }
}
void soldierActive() { std::lock_guard lock(gate); driven=Clock::now(); }
static std::unique_ptr<Link> links[3];
void chooseMission(int delta){
    std::lock_guard lock(gate);
    if(seat()!=1) return;
    // The first guest may already have opened this map while others acknowledge.
    for(auto& l:links) if(l && (l->localReady&32)) return;
    choice=(int(choice.load())+delta+8)%8;
}
void beginResults(unsigned mission,bool passed){
    std::lock_guard lock(gate);
    if(!slot || mission>=8) return;
    // Retire the previous launch before anyone can acknowledge another one.
    // Keep the attempt identity while teammates finish their own save prompts.
    clearStart();
    awaitingBriefing=true;
    queued=-1;
    committedMission=0;
    nextState=upcoming=0;
    entryMap={};
    for(auto& l:links) if(l){
        l->localReady=l->peerReady=0;
        l->heartbeat=l->nextCampaign={};
    }
    if(slot!=1) return;
    unsigned map=passed?resultsBriefing(mission):mission;
    if(passed) upcoming=map+1;
    else nextState=ReturnLobby;
    choice=map;
#ifdef BLACK_ONLINE
    if(online::active()) online::updateLobby(map,respawnLimit(),friendlyFire(),silverWeapons(),movementRules(),difficulty());
#endif
}
static void answerLan(SOCKET sock,const sockaddr_in& from,const Packet& in,Clock::time_point now) {
    if(!links[0] || links[0]->sock!=sock || slot!=1) return;
    if(!discovery.allow(from.sin_addr.s_addr,now))return;
    LanMessage q{};
    std::memcpy(&q,&in,sizeof(q));
    bool reserve=q.kind==LanReserve && q.build==coopbuild::id;
    if(reserve && q.room!=links[0]->room) return;
    LanMessage reply{LanReply,q.nonce,links[0]->room,0,1,choice.load(),respawnLimit(),
                     unsigned(friendlyFire())|(unsigned(silverWeapons())<<1)|(movementRules()<<2),q.probe,difficulty(),playerLimit()};
    reply.build=coopbuild::id;
    auto label=myName.empty()?std::string("BLACK"):myName;
    std::memcpy(reply.name,label.data(),std::min(sizeof(reply.name),label.size()));
    int available=-1;
    // One pending reservation per address. Once linked, another client
    // behind the same router can still take the next available seat.
    bool pending=false;
    for(int i=0;i<int(reply.capacity)-1;i++) {
        if(!links[i] || !links[i]->searching) {++reply.count;continue;}
        auto& h=holds[i];
        if(now<h.until) {
            pending|=h.address==from.sin_addr.s_addr;
            if(h.address==from.sin_addr.s_addr && h.nonce==q.nonce) reply.seat=i+2;
            else ++reply.count;
        } else if(available<0) available=i;
    }
    if(reserve && !pending && !reply.seat && available>=0) {
        holds[available]={from.sin_addr.s_addr,q.nonce,now+std::chrono::seconds(3)};
        reply.seat=available+2;
    }
    if(!reserve) reply.seat=0;
    sendto(sock,reinterpret_cast<const char*>(&reply),sizeof(reply),0,
           reinterpret_cast<const sockaddr*>(&from),sizeof(from));
}

struct LocalBrowser {
    SOCKET sock=INVALID_SOCKET;
    uint32_t nonce=0,target=0,room=0,probe=0;
    Clock::time_point sent{};
    Clock::time_point next{},deadline{};
    std::vector<LanGame> games;
    ~LocalBrowser(){close();}
    void close() {
        if(sock!=INVALID_SOCKET) {closesocket(sock);WSACleanup();}
        sock=INVALID_SOCKET;target=room=nonce=0;next=deadline={};games.clear();
    }
    bool open() {
        WSADATA ws{};
        if(WSAStartup(MAKEWORD(2,2),&ws)) return false;
        sock=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        if(sock==INVALID_SOCKET) {WSACleanup();return false;}
        BOOL allow=TRUE;
        u_long on=1;
        if(ioctlsocket(sock,FIONBIO,&on) || setsockopt(sock,SOL_SOCKET,SO_BROADCAST,
            reinterpret_cast<char*>(&allow),sizeof(allow))) {close();return false;}
        nonce=uint32_t(Clock::now().time_since_epoch().count());
        return true;
    }
};
static LocalBrowser browser;
void closeLanList(){browser.close();}
void selectLan(const LanGame& game) {
    browser.target=game.address;browser.room=game.room;browser.next={};
    browser.deadline=Clock::now()+std::chrono::seconds(4);
}
bool directLan(const std::string& text) {
    in_addr ip{};
    if(text.empty() || text.size()>15 || text.find_first_not_of("0123456789.")!=std::string::npos ||
       inet_pton(AF_INET,text.c_str(),&ip)!=1) return false;
    auto first=ntohl(ip.s_addr)>>24;
    if(!first || first>=224) return false;
    // Probe only this host for its current room, then use normal LAN reservation.
    browser.close();
    browser.target=ip.s_addr;
    browser.deadline=Clock::now()+std::chrono::seconds(4);
    return true;
}
const std::vector<LanGame>& pollLan(std::string& status) {
    auto& b=browser;
    if(b.sock==INVALID_SOCKET && !b.open()) {status="LAN UNAVAILABLE";return b.games;}
    auto now=Clock::now();
    if(b.target && now>=b.deadline) {status="HOST UNAVAILABLE";b.target=0;return b.games;}
    if(now>=b.next) {
        sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_port=htons(basePort());
        dest.sin_addr.s_addr=b.target?b.target:INADDR_BROADCAST;
        LanMessage q{b.target && b.room?LanReserve:LanList,b.nonce,b.room,0,0,0,0,0,++b.probe};
        q.build=coopbuild::id;
        b.sent=now;
        sendto(b.sock,reinterpret_cast<const char*>(&q),sizeof(q),0,
               reinterpret_cast<sockaddr*>(&dest),sizeof(dest));
        b.next=now+std::chrono::milliseconds(b.target?350:1000);
    }
    for(int i=0;i<128;i++) {
        LanMessage r{};sockaddr_in from{};int size=sizeof(from);
        int n=recvfrom(b.sock,reinterpret_cast<char*>(&r),sizeof(r),0,reinterpret_cast<sockaddr*>(&from),&size);
        if(n==SOCKET_ERROR) break;
        if(n!=sizeof(r) || r.probe!=b.probe || (r.rules>>2)>MovementMask || r.kind!=LanReply || r.nonce!=b.nonce || !r.room || r.count<1 ||
           r.capacity<2 || r.capacity>4 || r.difficulty>AgainstAllOdds || r.count>r.capacity || r.respawns>99 || r.map>=8 || from.sin_port!=htons(basePort())) continue;
        auto address=from.sin_addr.s_addr;
        if(b.target) {
            if(b.target!=address) continue;
            if(r.build!=coopbuild::id){status=coopbuild::warning;b.target=0;break;}
            if(!b.room) {
                if(r.seat) continue;
                if(r.count==r.capacity) {status="GAME FULL";b.target=0;break;}
                b.room=r.room;b.next={};
                break;
            }
            if(r.room!=b.room) continue;
            if(!r.seat) {if(r.count==r.capacity) {status="GAME FULL";b.target=0;} continue;}
            if(r.seat<2 || r.seat>r.capacity) continue;
            if(begin(false,address,r.room,r.seat,Route::Lan,r.difficulty,r.capacity)) {
                b.close();return b.games;
            }
            b.target=0;status="CANNOT JOIN";break;
        }
        if(r.seat) continue;
        auto it=std::find_if(b.games.begin(),b.games.end(),[&](auto& g){return g.address==address;});
        auto ping=std::chrono::duration_cast<std::chrono::milliseconds>(now-b.sent).count();
        LanGame game{cleanName(r.name),address,r.room,r.count,r.map,r.respawns,r.rules&1u,
                     unsigned(std::clamp<long long>(ping,1,9999)),now,r.difficulty,r.capacity,r.build==coopbuild::id,bool(r.rules&2u),r.rules>>2};
        if(game.name.empty()) game.name="BLACK";
        if(it!=b.games.end()) *it=game;
        else if(b.games.size()<99) b.games.push_back(game);
    }
    if(b.target) status="JOINING";
    else {
        b.games.erase(std::remove_if(b.games.begin(),b.games.end(),[&](auto& g){return now-g.seen>std::chrono::seconds(4);}),b.games.end());
        std::sort(b.games.begin(),b.games.end(),[](auto& a,auto& b){
            return a.name==b.name?a.address<b.address:a.name<b.name;
        });
    }
    return b.games;
}

// Only the assigned connection can originate AI snapshots. Keep them
// off links for other areas, including P1's own local simulation.
void Link::routeEnemy(Packet packet,int bytes,Clock::time_point now) {
    bool request=assigned!=peerSeat;
    if(!request && bytes==sizeof(FightPacket) && packet.magic==0x374b4c42) {
        FightPacket f{};
        std::memcpy(&f,&packet,sizeof(f));
        deathArea=area;
        for(int i=0;i<24;i++) standbyDead[i]=f.data.dead[i].key;
    }
    if(request) packet.magic=0x52455100+peerSeat;
    for(auto& dest:links) if(dest && dest.get()!=this && dest->active(now) &&
       dest->area==area && dest->assigned==assigned && (!request || dest->peerSeat==assigned))
        dest->transmit(&packet,bytes);
}
// In a connecting corridor the next odd unit can finish loading long
// before its activation trigger. Stay with the previous controller until
// that trigger fires so its live authorizations survive the prefetch.
static unsigned simulationArea(unsigned resident,unsigned stream) {
    const unsigned unit=stream&255u;
    if(unit>=2 && !(unit&1) && unit+1==(resident&255u) && !(stream&256u))
        return resident-2;
    return resident;
}
// The spectator and late-join loaders need the actual resident pair.
static unsigned terrainSnapshot(unsigned area,unsigned stream) {
    const unsigned unit=stream&255u;
    if(area && unit>=2 && !(unit&1) && unit==(area&255u)+1 && !(stream&256u))
        area+=2;
    return area|(stream<<16);
}
unsigned streamingArea(unsigned resident,unsigned stream) {
    std::lock_guard lock(gate);
    const auto area=simulationArea(resident,stream);
    streamState=stream;
    if(!slot || area==areaId || area>65535) return areaId;
    std::memset(audit::living,0,sizeof(audit::living));
    // Native spawners can run before the first camera sample. Keep the
    // host's opening authorizations through that first area registration.
    const bool opening=slot==1 && !areaId && area && owner==1;
    areaId=area;
    owner=opening?1:0;
    for(auto& l:links) if(l) {
        l->encounterAt=l->rosterAt=l->moveAt=l->fightAt=l->rocketAt={};
        l->incomingEncounters={}; l->incoming={}; l->movement={}; l->roster={}; l->launches={};
    }
    areaMask=1u<<(slot-1);
    if(!opening) encounters={};
    fight={}; cast={}; motion={}; rockets={};
    for(auto& e:outgoing.enemies) e={};
    for(auto& b:bones) b={};
    for(auto& t:requestTimes) t={};
    return area;
}
void Link::forward(Packet packet,int bytes,Clock::time_point now) {
    unsigned channel=bytes==sizeof(Packet)?0:bytes==sizeof(BlastPacket)?1:2;
    for(unsigned i=0;i<3;i++) if(links[i].get()==this) {
        packet.magic=0x524c5900u+channel*3+i;
        // Guest prop pages rotate forever. Deliver their cues only via
        // the merged host journal, which knows each recipient's join point.
        if(channel==2){
            PropPacket page{};
            std::memcpy(&page,&packet,sizeof(page));
            for(auto& item:page.items) if(item.cue() || item.transition==SettledProp || item.transition==ScriptProp) item={};
            std::memcpy(&packet,&page,sizeof(page));
        }
        if(channel==1){
            BlastPacket batch{};
            std::memcpy(&batch,&packet,sizeof(batch));
            for(auto& event:batch.data.events) if(event.id){
                auto& stamp=relayBlasts[event.id%BlastCount];
                if(stamp.id!=event.id) stamp={event.id,now};
            }
            for(auto& dest:links) if(dest && dest.get()!=this && dest->active(now)){
                auto copy=batch;
                bool any=false;
                for(auto& event:copy.data.events) if(event.id){
                    if(relayBlasts[event.id%BlastCount].first<dest->joinedAt) event={};
                    else any=true;
                }
                if(any) dest->transmit(&copy,sizeof(copy));
            }
            return;
        }
        for(auto& dest:links) if(dest && dest.get()!=this && dest->active(now))
            dest->transmit(&packet,bytes);
        return;
    }
}
static Marker markers[4]{};

// Sample once per rendered frame. Two cascaded low-pass stages soften
// repeated packets followed by double steps without predicting past a stop.
struct SoldierMotion {
    Pose filtered{}, shown{};
    float filteredDrop=0,shownDrop=0;
    Stance filteredStance{},shownStance{};
    float velocity[3]{};
    Clock::time_point last{};
    // Play movement on the sender's timeline. Clock origins can differ and
    // wrap. Only relative sample times matter. Never extrapolate past a stop.
    struct Sample { uint32_t stamp; Pose pose; };
    Sample history[8]{};
    unsigned count=0;
    float behind=0;
    void advance(Pose raw,Clock::time_point now,uint32_t stamp=0) {
        shiftLean(raw,-1);
        shiftLean(shown,-1);
        advanceBody(raw,now,stamp);
        shiftLean(shown,1);
    }
    void advanceBody(const Pose& raw,Clock::time_point now,uint32_t stamp) {
        float elapsed=std::chrono::duration<float>(now-last).count();
        Pose input=raw;
        if(!stamp || !valid(raw) || elapsed<=0 || elapsed>.15f) count=0;
        if(stamp && valid(raw)){
            if(count){
                auto& prev=history[count-1];
                unsigned gap=stamp-prev.stamp;
                float d2=0;
                for(int j=0;j<3;j++){
                    float d=raw.eye[j]-prev.pose.eye[j];
                    d2+=d*d;
                }
                if(gap>250 || d2>1.f || incarnation(raw)!=incarnation(prev.pose) ||
                   raw.aid.life!=prev.pose.aid.life || ((raw.trigger^prev.pose.trigger)&Down)){
                    count=0;shown={};
                }else{
                    behind+=float(gap)-elapsed*1000.f;
                    if(gap) behind+=std::clamp((65.f-behind)*.12f,-3.f,3.f);
                    behind=std::clamp(behind,0.f,110.f);
                }
            }
            if(!count) behind=65.f;
            if(!count || history[count-1].stamp!=stamp){
                if(count==8){
                    for(unsigned i=1;i<count;i++) history[i-1]=history[i];
                    --count;
                }
                history[count++]={stamp,raw};
            }
            unsigned i=0;
            while(i+1<count && float(stamp-history[i+1].stamp)>behind) ++i;
            auto& a=history[i];
            auto& b=history[std::min(i+1,count-1)];
            float t=i+1==count?0.f:std::clamp((float(stamp-a.stamp)-behind)/float(b.stamp-a.stamp),0.f,1.f);
            stance(a.pose).toward(stance(b.pose),t).write(input);
            float drop=float(eyeDrop(a.pose))*(1-t)+float(eyeDrop(b.pose))*t;
            input.trigger=(input.trigger&~0x3ff0u)|(uint32_t(drop+.5f)<<4);
            float n=0;
            for(int j=0;j<3;j++){
                input.eye[j]=a.pose.eye[j]+t*(b.pose.eye[j]-a.pose.eye[j]);
                input.aim[j]=a.pose.aim[j]+t*(b.pose.aim[j]-a.pose.aim[j]);
                n+=input.aim[j]*input.aim[j];
            }
            if(n>.01f) for(auto& v:input.aim)v/=std::sqrt(n);
            else std::memcpy(input.aim,raw.aim,sizeof(input.aim));
        }
        float dt=std::chrono::duration<float>(now-last).count();
        last=now;
        float distance2=0,dot=0;
        for(int j=0;j<3;j++) {
            float d=input.eye[j]-shown.eye[j];
            distance2+=d*d;
            dot+=input.aim[j]*shown.aim[j];
        }
        if(!valid(input) || !valid(shown) || dt<=0 || dt>.15f || distance2>1.f ||
           ((input.trigger^shown.trigger)&Down)) {
            filtered=shown=input;
            filteredDrop=shownDrop=float(eyeDrop(input));
            filteredStance=shownStance=stance(input);
            for(auto& v:velocity) v=0;
            return;
        }
        float alpha=1.f-std::exp(-dt/(count?.015f:.024f));
        float blend=1.f-std::exp(-dt/.045f);
        auto old=shown;
        shown=input; // Never delay weapon events, reloads or life state.
        filteredDrop+=alpha*(float(eyeDrop(input))-filteredDrop);
        shownDrop+=alpha*(filteredDrop-shownDrop);
        shown.trigger=(shown.trigger&15u)|(uint32_t(shownDrop+.5f)<<4);
        filteredStance=filteredStance.toward(stance(input),alpha);
        shownStance=shownStance.toward(filteredStance,alpha);
        shownStance.write(shown);
        float norm=0;
        for(int j=0;j<3;j++) {
            filtered.eye[j]+=alpha*(input.eye[j]-filtered.eye[j]);
            shown.eye[j]=old.eye[j]+alpha*(filtered.eye[j]-old.eye[j]);
            if(std::abs(input.eye[j]-shown.eye[j])<.0001f &&
               std::abs(input.eye[j]-filtered.eye[j])<.0001f)
                shown.eye[j]=filtered.eye[j]=input.eye[j];
            float step=(shown.eye[j]-old.eye[j])/dt;
            velocity[j]+=blend*(step-velocity[j]);
            if(dot<.25f) filtered.aim[j]=input.aim[j];
            else {
                filtered.aim[j]+=alpha*(input.aim[j]-filtered.aim[j]);
                shown.aim[j]=old.aim[j]+alpha*(filtered.aim[j]-old.aim[j]);
            }
            norm+=shown.aim[j]*shown.aim[j];
        }
        if(norm>.01f) for(auto& v:shown.aim) v/=std::sqrt(norm);
        else std::memcpy(shown.aim,input.aim,sizeof(input.aim));
    }
};
static int primary = 0;
static SoldierMotion motionView[4];
bool seatPose(int seat,Pose& pose,float* velocity) {
    std::lock_guard lock(gate);
    if(!slot || seat<1 || seat>4 || !valid(roster[seat-1])) return false;
    auto& motion=motionView[seat-1];
    pose=motion.shown;
    if(velocity) std::memcpy(velocity,motion.velocity,sizeof(motion.velocity));
    return valid(pose);
}
// Sample simulation positions once per script frame, before render interpolation.
// The two streaming slots can overlap even when the odd area IDs differ.
unsigned triggerPoses(Pose (&poses)[4]) {
    std::lock_guard lock(gate);
    unsigned mask=0;
    if(!slot || !areaId || missionFailed) return 0;
    auto now=Clock::now();
    for(int i=0;i<4;i++) {
        if(i+1==slot) continue;
        auto& link=links[slot==1?i-1:0];
        if(!link || !link->active(now) || now-link->last>std::chrono::milliseconds(500)) continue;
        const auto& p=roster[i];
        if(!valid(p) || (p.trigger&Down) || (p.equipped&Fallen)) continue;
        if(!sameArea(i+1)) {
            unsigned area=link->area;
            if(slot!=1) {
                if(!backup.team.host || backup.team.level!=progress.level ||
                   backup.team.attempt!=progress.attempt || now-backup.updated>std::chrono::seconds(2)) continue;
                area=backup.team.areas[i];
            }
            if(!area || (area>>8)!=(areaId>>8) || std::abs(int(area)-int(areaId))!=2) continue;
        }
        poses[i]=p;
        mask|=1u<<i;
    }
    return mask;
}
bool remoteSoldierReady(int seat) {
    std::lock_guard lock(gate);
    if(!slot || seat<1 || seat>4 || seat==slot) return false;
    // A death takes effect on receipt, even during visual interpolation.
    const auto& pose=roster[seat-1];
    return valid(pose) && !(pose.trigger&Down) && !(pose.equipped&Fallen) &&
        valid(motionView[seat-1].shown);
}
bool soldierPose(Pose& pose,float* velocity) {
    return seatPose(slot==1?2:1,pose,velocity);
}
static Clock::time_point flash[4]{};

int seat() { return slot.load(); }
// BLACK uses Y up. The camera's screen-right axis is (-forward.z,0,forward.x).
bool offset(int player, const float *f, float &x, float &z) {
    x = z = 0;
    float n = std::hypot(f[0], f[2]);
    if (player == 1)
        return true;
    if (!(n > .01f) || player < 2 || player > 4)
        return false;
    float side = player == 2 ? 1.f : -1.f;
    x = 1.5f * (player == 4 ? f[0] : side * f[2]) / n;
    z = 1.5f * (player == 4 ? f[2] : -side * f[0]) / n;
    return true;
}
bool begin(bool host, uint32_t address, uint32_t room, int guest, Route route,unsigned skill,unsigned seats) {
    if(skill>AgainstAllOdds || seats<2 || seats>4 || guest>int(seats)) return false;
    std::lock_guard lock(gate);
    if (slot || guest < 2 || guest > 4)
        return false;
#ifdef BLACK_ONLINE
    if(route==Route::Server && (!online::configured() || room<100000000 || room>999999999)) return false;
#else
    if(route!=Route::Lan) return false;
#endif
    hostError="LAN UNAVAILABLE";
    for(auto& h:holds) h={};
    std::unique_ptr<Link> fresh[3];
    for (int i = 0; i < (host ? 3 : 1); i++) {
        int base = basePort() + 2 * (host ? i : guest - 2);
        if(route==Route::Server) {
            auto& l=fresh[i];
            l=std::make_unique<Link>();
            l->hosting=host; l->room=room;
            l->serverSeat=host?i+2:guest;
            l->peer.sin_family=AF_INET;
            l->peer.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            l->peer.sin_port=htons(base+host);
            continue;
        }
        fresh[i] = std::make_unique<Link>(address, base + !host, base + host, room);
        if (fresh[i]->sock == INVALID_SOCKET)
            return false;
    }
    if(host && route==Route::Lan && !lanHost.acquire()){
        hostError=hosting::full;
        return false;
    }
    discovery={};
    for (int i = 0; i < 3; i++)
        links[i] = std::move(fresh[i]);
    for (int i = 0; i < 4; i++) {
        markers[i] = {};
        roster[i] = {};
        flash[i] = {};
    }
    removedByHost=banNotice=false;roomBans.clear();kickedSessions.clear();
    resetChat();
    retryChoice=Retry::None; retryLevel=retryAttempt=0; retryApplied=false;
    upcoming=0;entryMap={};clearStart();nextState=participants=0; lastSelect={}; missionFailed=false; dockFlags=0;
    clearBackup();
    board={}; localDeaths=0; scoreHeld=false; localScoreFallen=false;
    std::fill_n(localKills,4,0u);
    for(auto& entry:loot) entry={};
    for(auto& l:links) if(l) l->clearStats();
    for(auto& f:followers) f={};
    setPackLayout(1);
    sessionSkill=skill;sessionSeats=seats;
    teamDamage=false;silver=false;sessionMovement=0;used=0;limit=0;nativePause=false;
    progress={}; skipUntil={}; skipKey=0;
    primary = 0;
    outgoing = {};
    for(auto& events:relayed) events={};
    std::memset(pickups,0,sizeof(pickups));
    pickupCount=0;
    audit::reset(); waves::reset(); breaks::reset();
    for(auto& l:links) if(l) l->waveCursor={};
    collectedItems.clear();gunDrops.clear();
    fight={};
    rockets={};
    areaId=0; owner=1; areaMask=15;
    motion={}; cast={}; encounters={};
    for(auto& l:links) if(l) {
        l->incomingEncounters={};l->encounterAt={};
        l->area=l->peerUnit=0;l->assigned=1;l->group=15;
        l->reportedOwner=false;
    }
    for(auto& b:bones) b={};
    for(auto& p:roster) p={};
    for(auto& v:motionView) v={};
    setWatch(0);
    blasts={};
    localProps.count=worldProps.count=0;
    deaths=0;
    for(auto& link:links) if(link) { link->roster={}; link->movement={}; link->incoming={}; link->launches={}; link->receivedBlasts={}; link->resetProps(); }
    driven={};
    useAlly(true);
    joining={};
    session=(unsigned(Clock::now().time_since_epoch().count())&0x3fffffu)|1u;
    committedMission=0; pauseOpen=false; needHostMap=!host; mapLocked=false;
    choice=0;queued=-1;awaitingBriefing=false;
#ifdef BLACK_ONLINE
    if(route==Route::Server) online::start(host,guest);
#endif
    slot = host ? 1 : guest;
    return true;
}
bool enabled() {
    static const bool boot = [] {
        // The automated multi-instance launcher is local to this machine.
        const char *key=std::getenv("BLACK_ROOM");
        auto number=std::getenv("BLACK_SLOT");
        auto testSkill=std::getenv("BLACK_TEST_PAD")?std::getenv("BLACK_TEST_SKILL"):nullptr;
        unsigned skill=testSkill && testSkill[0]>='0' && testSkill[0]<='4' && !testSkill[1]?unsigned(testSkill[0]-'0'):1;
        if(!key || !std::getenv("BLACK_LOCAL_PAIR") ||
           !begin(std::getenv("BLACK_HOST")!=nullptr,htonl(INADDR_LOOPBACK),
                  std::strtoul(key,nullptr,10),number?std::atoi(number):2,Route::Lan,skill)) return false;
        // A lobby already committed the map for a simultaneous start. Let
        // the local harness exercise that path with a faster-loading guest.
        const char* early=std::getenv("BLACK_TEST_EARLY_GUEST");
        if(std::getenv("BLACK_TEST_PAD") && early && *early>='1' && *early<='8' && !early[1]){
            choice=unsigned(*early-'1');
            if(slot==1) queueMission();
            else committedMission=missionMaps[choice.load()]+1;
        }
        return true;
    }();
    (void)boot;
    return seat() != 0;
}
void leave() {
    std::lock_guard lock(gate);
    setWatch(0);
    joining={};
    clearBackup();
    removedByHost=banNotice=false;roomBans.clear();kickedSessions.clear();
    resetChat();queued=-1;awaitingBriefing=false;
    slot = 0;
    lanHost.release();
    discovery={};
    for(auto& h:holds) h={};
    useAlly(false);
    for (auto &link : links)
        link.reset();
#ifdef BLACK_ONLINE
    online::stop();
#endif
}
void sendFollower(unsigned index,const Follower& state) {
    std::lock_guard lock(gate);
    if(slot!=1 || index>=std::size(followers)) return;
    followers[index].packet.state=state;
    followers[index].at=Clock::now();
}
bool receiveFollower(uint32_t key,Follower& state) {
    std::lock_guard lock(gate);
    if(slot<2 || !key) return false;
    for(auto& f:followers) if(f.packet.state.actor.key==key &&
        Clock::now()-f.at<std::chrono::milliseconds(400)) {
        state=f.packet.state;
        return true;
    }
    return false;
}
void resetPickups() {
    std::lock_guard lock(gate);
    retryApplied=false;
    resetChat(true);
    upcoming=0;entryMap={};clearStart();nextState=participants=0; lastSelect={}; missionFailed=false; dockFlags=0;
    clearBackup();
    board={}; localDeaths=0; scoreHeld=false; localScoreFallen=false;
    std::fill_n(localKills,4,0u);
    for(auto& entry:loot) entry={};
    for(auto& l:links) if(l) l->clearStats();
    for(auto& f:followers) f={};
    used=0;nativePause=false;
    progress={};
    outgoing = {};
    for(auto& events:relayed) events={};
    std::memset(pickups,0,sizeof(pickups));
    pickupCount=0;
    audit::reset(); waves::reset(); breaks::reset();
    for(auto& l:links) if(l) l->waveCursor={};
    collectedItems.clear();gunDrops.clear();
    fight={};
    rockets={};
    areaId=0; owner=1; areaMask=15;
    motion={}; cast={}; encounters={};
    for(auto& l:links) if(l) {
        l->incomingEncounters={};l->encounterAt={};
        l->area=l->peerUnit=0;l->assigned=1;l->group=15;
        l->reportedOwner=false;
    }
    for(auto& b:bones) b={};
    for(auto& p:roster) p={};
    for(auto& v:motionView) v={};
    setWatch(0);
    blasts={};
    localProps.count=worldProps.count=0;
    deaths=0;
    for(auto& link:links) if(link) { link->roster={}; link->movement={}; link->incoming={}; link->launches={}; link->receivedBlasts={}; link->resetProps(); }
}
void consume(uint32_t key) {
    std::lock_guard lock(gate);
    rememberPickup(key,true);
}
bool collected(uint32_t key) {
    std::lock_guard lock(gate);
    return collectedItems.count(key)!=0;
}
void equipment(uint32_t weapon, float health, uint16_t heavyHitSerial, bool suppressed) {
    std::lock_guard lock(gate);
    outgoing.armed=1 | (suppressed?SuppressorAttached:0);
    outgoing.heavyHitSerial=heavyHitSerial;
    outgoing.weapon=weapon;
    outgoing.health=health;
}
void fire(Round shot) {
    std::lock_guard lock(gate);
    shot.id = ++nextRound;
    outgoing.rounds[shot.id%RoundCount]=shot;
    sentAt[shot.id%RoundCount]=Clock::now();
}
// Absolute damage floors survive packet loss and cannot repair a broken part.
void recordBreak(BrokenPart part){
    std::lock_guard lock(gate);
    if(slot) breaks::history.add(part,slot!=1);
}
void readBreaks(std::vector<BrokenPart>& out){
    std::lock_guard lock(gate);
    if(slot) out=breaks::history.all;
    else out.clear();
}

void damageProp(PropState state) {
    std::lock_guard lock(gate);
    rememberProp(worldProps,state);
    if(slot!=1) rememberProp(localProps,state);
}
static void rememberProp(PropHistory& history,PropState state) {
    if(!state.key || state.stage>65535 || !(state.health>=0 && state.health<=1000000)) return;
    if(state.transition==ScriptProp){
        if(state.part!=0x20002 && state.part!=0x20004) return;
        for(unsigned i=0;i<history.count;i++){
            auto& old=history.items[i];
            if(old.key==state.key && old.part==state.part && old.stage==state.stage) return;
        }
        if(history.count<PropCount) history.items[history.count++]=state;
        return;
    }
    // Host-only final transform. Reuse the existing prop page and replace
    // in place, keeping the journal bounded to one pose per placement.
    if(state.transition==SettledProp){
        if(state.part!=TransformPart) return;
        float norm=state.force*state.force;
        for(int i=0;i<3;i++){
            if(!(std::abs(state.point[i])<10000.f)) return;
            norm+=state.direction[i]*state.direction[i];
        }
        if(!(norm>.999f && norm<1.001f)) return;
        for(unsigned i=0;i<history.count;i++){
            auto& old=history.items[i];
            if(old.key!=state.key || old.transition!=SettledProp) continue;
            if(int16_t(state.stage-old.stage)>0) old=state;
            return;
        }
        if(history.count<PropCount) history.items[history.count++]=state;
        return;
    }
    bool whole=state.part==0xffffffffu && state.transition>=3 && state.transition<=5;
    bool effect=state.transition==6 && state.part>=0x8000 && state.part<0x8100;
    bool trigger=state.transition==7 && state.part==0x10000;
    if(!whole && !effect && !trigger && !(state.part<256 && state.transition<=2)) return;
    for(unsigned i=0;i<history.count;i++) {
        auto& item=history.items[i];
        if(item.key!=state.key || item.part!=state.part || item.stage!=state.stage) continue;
        // A delayed trigger and a door impulse share the whole-object ID.
        if((state.transition==3)!=(item.transition==3)) continue;
        // Repeated pages and repairs cannot turn spent cues back into live ones.
        if(effect || trigger) return;
        if(whole) { item=state; return; }
        if(state.transition) item.transition=state.transition;
        item.health=std::min(item.health,state.health);
        return;
    }
    if(history.count<PropCount) history.items[history.count++]=state;
}
bool readProps(PropHistory& out) {
    std::lock_guard lock(gate);
    out.count=slot?worldProps.count:0;
    std::memcpy(out.items,worldProps.items,out.count*sizeof(PropState));
    return out.count!=0;
}
bool readBlasts(BlastBatch& out,int source) {
    std::lock_guard lock(gate);
    if(!source) source=slot==1?2:1;
    if(!slot || source==slot || source<1 || source>4) return false;
    auto now=Clock::now();
    if(slot!=1 && source!=1) {
        auto& data=relayed[source-2];
        if(now-data.at[1]>std::chrono::milliseconds(500) || !valid(roster[source-1])) return false;
        out=data.blasts;
    } else {
        auto& link=links[slot==1?source-2:0];
        if(!link || !link->active(now) || now-link->receivedBlastsAt>std::chrono::milliseconds(500)) return false;
        out=link->receivedBlasts;
    }
    return true;
}
// Scripted map triggers have no stable actor. Match their authored position
// and parameters within the current attempt, independently of local pointers.
static uint32_t triggerKey(const Blast& b) {
    uint32_t h=b.kind;
    for(float v:b.pos) {
        uint32_t bits;
        std::memcpy(&bits,&v,sizeof(bits));
        h=(h^bits)*16777619u;
    }
    return h?h:1;
}
bool priorTrigger(const Blast& b) {
    if(!b.objectTrigger) return false;
    std::lock_guard lock(gate);
    auto key=triggerKey(b);
    for(unsigned i=0;i<worldProps.count;i++){
        const auto& p=worldProps.items[i];
        if(p.transition==7 && p.historical() && p.key==key && p.stage==b.area &&
           p.point[0]==b.damage && p.point[1]==b.radius) return true;
    }
    return false;
}
void reportBlast(Blast b) {
    std::lock_guard lock(gate);
    if(b.kind==2 && b.rocketTag) {
        for(auto& r:rockets.items) if(r.id && 1+r.id%255==b.rocketTag) r={};
    }
    if(b.objectTrigger){
        PropState trigger{triggerKey(b),0x10000,0,b.area,7,{b.damage,b.radius}};
        rememberProp(worldProps,trigger);
        if(slot!=1) rememberProp(localProps,trigger);
    }
    b.id=++blastId;
    blasts.events[b.id%BlastCount]=b;
    blastAt[b.id%BlastCount]=Clock::now();
}
void enemyVictims(unsigned mask,const TeamHits (&hits)[4]) {
    std::lock_guard lock(gate);
    std::copy_n(hits,4,fight.impacts);
    fight.hitMask=mask;
    fight.hitVersion=0x48495431;
}
uint32_t enemyShot(uint32_t key,unsigned,const float* aim) {
    std::lock_guard lock(gate);
    if(!++shotId) ++shotId;
    auto& shot=fight.shots[shotId%VolleyCount];
    shot={key,shotId,{}};
    if(aim) std::copy_n(aim,3,shot.aim);
    shotAt[shotId%VolleyCount]=Clock::now();
    return shotId;
}
void recordWave(WaveProgress wave){
    std::lock_guard lock(gate);
    if(controlsEnemies()) waves::add(wave,true);
}
WaveProgress waveProgress(uint32_t node,uint32_t spawn,unsigned* nextWave){
    std::lock_guard lock(gate);
    if(nextWave) *nextWave=waves::nextWave(spawn);
    auto it=waves::latest.find(waves::key(node,spawn));
    return it==waves::latest.end()?WaveProgress{}:it->second;
}
void authorize(unsigned index,Encounter value) {
    std::lock_guard lock(gate);
    if(controlsEnemies() && index<EnemyCount) encounters.entries[index]=value;
}
void publishEncounters(const Encounter (&live)[EnemyCount]) {
    std::lock_guard lock(gate);
    if(!controlsEnemies() || !areaId) return;
    std::copy_n(live,EnemyCount,encounters.entries);
    encounters.area=areaId;
    encounters.attempt=progress.attempt;
    encounters.controller=slot.load();
}
void requestEncounter(Encounter value) {
    std::lock_guard lock(gate);
    if(!slot || controlsEnemies()) return;
    auto it=waves::latest.find(waves::key(value.node,value.spawn));
    if(it!=waves::latest.end() && value.wave<it->second.next) return;
    // A late client may never have instantiated an earlier node's soldier.
    // Reject stale repeats above before matching a new node to the owner.
    value.wave=std::max(value.wave,waves::nextWave(value.spawn));
    unsigned pick=0;
    for(unsigned i=0;i<EnemyCount;i++) {
        if(encounters.entries[i].node==value.node) {pick=i;break;}
        if(requestedAt[i]<requestedAt[pick]) pick=i;
    }
    encounters.entries[pick]=value;
    requestedAt[pick]=Clock::now();
}
int requestingSeat(Encounter expected) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(!controlsEnemies()) return 0;
    for(int seat=1;seat<=4;seat++) {
        if(!sameArea(seat) || seat==slot) continue;
        auto* list=&requests[seat-1];
        auto at=requestTimes[seat-1];
        if(slot==1) {
            auto& link=links[seat-2];
            if(!link || !link->active(now)) continue;
            list=&link->incomingEncounters;
            at=link->encounterAt;
        }
        if(now-at>std::chrono::milliseconds(500)) continue;
        for(auto& e:list->entries)
            if(e.node==expected.node && e.spawn==expected.spawn && e.wave==expected.wave) return seat;
    }
    return 0;
}
static int enemyLink() {
    return slot==1 && owner>=2 ? owner-2 : 0;
}
bool encounter(uint32_t node,Encounter& value,const std::function<bool(const Encounter&)>& accept) {
    value={};
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(!slot || !enemyOwner() || controlsEnemies() || !links[enemyLink()] || !links[enemyLink()]->active(now) ||
       now-links[enemyLink()]->encounterAt>std::chrono::milliseconds(500)) return false;
    for(auto& e:links[enemyLink()]->incomingEncounters.entries)
        if(e.node==node && e.spawn && e.wave<1000000 && (!accept || accept(e))) {value=e;break;}
    return true;
}
// Use reception times, never render ticks. Re-reading a single empty
// roster or losing contact must not remove an enemy.
bool MissingEnemy::expired(const Encounter& actor) {
    std::lock_guard lock(gate);
    auto* link=links[enemyLink()].get();
    auto now=Clock::now();
    if(slot && enemyOwner() && !controlsEnemies() && link && link->active(now) &&
       now-link->encounterAt<=std::chrono::milliseconds(500)) {
        auto& list=link->incomingEncounters;
        if(list.magic==0x434b4c42 && list.area && list.area==areaId &&
           list.attempt==progress.attempt && list.controller==unsigned(enemyOwner())) {
            for(auto& e:list.entries) if(e.node==actor.node && e.spawn==actor.spawn && e.wave==actor.wave) {
                *this={};
                return false;
            }
            auto at=link->encounterAt;
            if(!first.time_since_epoch().count() || at<last || at-last>std::chrono::milliseconds(500))
                first=at;
            last=at;
            return last-first>=std::chrono::milliseconds(500);
        }
    }
    *this={};
    return false;
}
void checkLiving(uint32_t (&keys)[EnemyCount]) {
    std::lock_guard lock(gate);
    for(unsigned i=0;i<EnemyCount;++i) {
        audit::living[i]=keys[i];
        if(!audit::confirmed.count(audit::identity(areaId,keys[i]))) keys[i]=0;
    }
}
void reportDeath(Death d) {
    std::lock_guard lock(gate);
    releaseEncounter(d.key);
    audit::record(areaId,d.key);
    d.id=++deathId;
    fight.dead[deaths++%24]=d;
}
// Reuse the death record to carry the actual landing point. Keep local
// physics until the controller has a matching drop for this exact wave.
void holdScores(bool held) { scoreHeld=held; }
bool showingScores() { return scoreHeld.load() && inMission(); }
Board scores(unsigned* fallenMask) {
    std::lock_guard lock(gate);
    // The board is sent over the wire. Read deaths from the live poses
    // separately so a joiner waiting in orbit isn't marked as dead.
    if(fallenMask) {
        *fallenMask=0;
        for(int i=0;i<4;i++){
            bool dead=i+1==slot ? localScoreFallen : (roster[i].equipped&Fallen)!=0;
            if(dead && (i+1==slot || (board.mask&(1u<<i)))) *fallenMask|=1u<<i;
        }
    }
    auto result=board;
    if(slot>=1 && slot<=4) result.seats[slot-1].respawnsUsed=used.load();
    return result;
}
void playerDeath() {
    std::lock_guard lock(gate);
    if(slot==1) ++board.seats[0].deaths;
    else if(slot>1) ++localDeaths;
    if(slot && progress.level) {
        ChatPacket m{DownNotice,0,++chatSeq,progress.level,progress.attempt,unsigned(slot.load()),session};
        std::snprintf(m.text,sizeof m.text,"%s",label(m.source).c_str());
        appendChat(m,Clock::now());
    }
}
void enemyKill(unsigned seat) {
    if(seat<1 || seat>4) return;
    std::lock_guard lock(gate);
    if(slot==1) ++board.seats[seat-1].kills;
    else if(slot>1) ++localKills[seat-1];
}
uint32_t publishDrop(GunDrop d){
    std::lock_guard lock(gate);
    if(!slot || !areaId) return 0;
    d.area=areaId;
    d.key=((session*0x9e3779b9u + ++dropSerial*0x85ebca6bu)<<2)|(slot-1);
    if(!d.key) d.key=4;
    rememberDrop(d,slot!=1);
    return d.key;
}
unsigned currentDrops(GunDrop* out,unsigned capacity){
    std::lock_guard lock(gate);
    unsigned n=0;
    for(auto& r:gunDrops)
        if(n<capacity && r.drop.area==areaId && !collectedItems.count(r.drop.key)) out[n++]=r.drop;
    return n;
}
void syncLoot(unsigned index,uint32_t key,float* pos) {
    if(index>=64 || !key) return;
    std::lock_guard lock(gate);
    if(!slot || !enemyOwner()) return;
    auto now=Clock::now();
    if(controlsEnemies()) {
        loot[index]={key,{pos[0],pos[1],pos[2]}};
        lootArea[index]=areaId;
        lootAt[index]=now;
        return;
    }
    auto* l=links[enemyLink()].get();
    if(!l || l->receivedLoot.area!=areaId || now-l->lootReceived>std::chrono::milliseconds(600)) return;
    for(auto& item:l->receivedLoot.items) if(item.key==key) {
        for(int i=0;i<3;i++) if(!(std::abs(item.pos[i])<10000)) return;
        std::memcpy(pos,item.pos,12);
        return;
    }
}
void syncHealthPack(uint32_t enemy,float* pos) {
    std::lock_guard lock(gate);
    if(!slot || !enemyOwner()) return;
    bool local=controlsEnemies();
    auto* link=links[enemyLink()].get();
    if(!local && (!link || Clock::now()-link->fightAt>std::chrono::milliseconds(500))) return;
    auto& source=local ? fight : link->incoming;
    for(auto& d:source.dead) if(d.key==enemy && d.id) {
        auto& target=d.healthPack;
        if(local) std::memcpy(target,pos,sizeof(target));
        else if(target[0] || target[1] || target[2]) {
            for(int j=0;j<3;j++) if(!(std::abs(pos[j]-target[j])<12.f)) return;
            std::memcpy(pos,target,sizeof(target));
        }
        return;
    }
}
void retireEnemy(uint32_t key) {
    std::lock_guard lock(gate);
    releaseEncounter(key);
    cast.retired[retireIndex++%16]=key;
    for(auto& a:cast.actors) if(a.key==key) a={};
}
bool retiredEnemy(uint32_t key) {
    std::lock_guard lock(gate);
    if(!slot || controlsEnemies() || !links[enemyLink()]->active(Clock::now())) return false;
    for(auto id:links[enemyLink()]->roster.retired) if(id==key) return true;
    return false;
}
void shareSkeleton(unsigned index,Skeleton& pose) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(controlsEnemies() && index<EnemyCount) bones[index]={pose,0,now};
    else if(slot) for(auto& b:bones)
        if(b.pose.key==pose.key && now-b.at<std::chrono::milliseconds(b.blendMs?400:200)) {pose=b.sample(now); break;}
}
void publishPerformance(unsigned i,Performance state) {
    std::lock_guard lock(gate);
    if(i>=EnemyCount) return;
    cast.actors[i]=state;
    castAt[i]=Clock::now();
}
bool readPerformance(uint32_t key,uint32_t spawn,Performance& out) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(!slot || controlsEnemies() || !links[enemyLink()]->active(now) || now-links[enemyLink()]->rosterAt>std::chrono::milliseconds(500)) return false;
    for(auto& a:links[enemyLink()]->roster.actors) if(a.key && a.spawn==spawn && a.key==(spawn^(a.wave*0x9e3779b9u))) {
        if(a.key==key) {out=a; return true;}
        if(!out.key || a.wave>out.wave) out=a;
    }
    return true;
}
void publishMotion(unsigned index,Motion state) {
    std::lock_guard lock(gate);
    if(index>=EnemyCount) return;
    motion.states[index]=state;
    motionAt[index]=Clock::now();
}
bool readMotion(uint32_t key,Motion& state) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(!slot || !links[enemyLink()]->active(now) ||
       now-links[enemyLink()]->moveAt>std::chrono::milliseconds(500)) return false;
    for(auto& m:links[enemyLink()]->movement.states) if(m.key==key) { state=m; break; }
    return true;
}
void publishIntent(unsigned index, Intent intent) {
    std::lock_guard lock(gate);
    if(index<EnemyCount) fight.aim[index]=intent;
}
uint8_t launchRocket(Rocket r) {
    std::lock_guard lock(gate);
    if(!++rocketId) ++rocketId;
    r.id=rocketId;
    rockets.items[r.id%4]=r;
    launched[r.id%4]=Clock::now();
    return 1+r.id%255;
}
bool readRockets(Rockets& out) {
    std::lock_guard lock(gate);
    if(!slot || controlsEnemies() || !links[enemyLink()] || Clock::now()-links[enemyLink()]->rocketAt>std::chrono::milliseconds(350)) return false;
    out=links[enemyLink()]->launches;
    return true;
}
bool readFight(Fight& out) {
    std::lock_guard lock(gate);
    auto now=Clock::now();
    if(!slot || !links[enemyLink()]->active(now) ||
       now-links[enemyLink()]->fightAt>std::chrono::milliseconds(500)) return false;
    out=links[enemyLink()]->incoming;
    return true;
}
void publishEnemy(unsigned index, Enemy enemy) {
    std::lock_guard lock(gate);
    if (index>=EnemyCount) return;
    outgoing.enemies[index]=enemy;
    sampledAt[index]=Clock::now();
    gait[index].observe(enemy,sampledAt[index]);
}
bool readCombat(Combat& out,int source) {
    std::lock_guard lock(gate);
    if(!source) source=slot==1?2:1;
    if(!slot || source==slot || source<1 || source>4) return false;
    auto now=Clock::now();
    if(slot!=1 && source!=1) {
        auto& data=relayed[source-2];
        if(now-data.at[0]>std::chrono::milliseconds(2000) || !valid(roster[source-1])) return false;
        out=data.combat;
    } else {
        auto& link=links[slot==1?source-2:0];
        if(!link || !link->active(now) || now-link->last>std::chrono::milliseconds(2000)) return false;
        out=link->combat;
    }
    return true;
}
bool remotePose(Pose &pose, int model) {
    std::lock_guard lock(gate);
    if (!slot || !links[primary]->active(Clock::now()))
        return false;
    if(model==0) {
        pose=roster[slot==1?1:0];
        return valid(pose);
    }
    for (int i : {0, 1, 2, 3}) {
        if (!valid(roster[i]))
            continue;
        if (model-- == 0) {
            pose = roster[i];
            return true;
        }
    }
    return false;
}
static void publishBackup(const Pose& sample,Clock::time_point now) {
    const bool menu=missionFailed || (nextState&AtSelect);
    if(!progress.level || !progress.attempt || (!valid(sample) && !menu) || now<nextBackup) return;
    nextBackup=now+std::chrono::milliseconds(500);
    StandbyTeam t{0x54424c4b,0,++backupSeq,progress.level,progress.attempt,session,
                  progress,missionFailed?unsigned(Failed):nextState,board};
    t.successor=transfer.target;
    t.transfer=transfer.ticket;
    t.players[0]=sample;
    t.health[0]=outgoing.health;
    t.areas[0]=areaId;
    // Endpoint ports occupy only the low 16 bits. Keep area IDs unchanged
    // for legacy standby pages and simulation authority.
    t.ports[0]=streamState<<16;
    for(int i=0;i<4;i++) if(now-followers[i].at<std::chrono::seconds(1))
        t.allies[i]=followers[i].packet.state.actor;
    for(int i=1;i<4;i++) {
        auto& l=*links[i-1];
        if(!l.active(now) && !(menu && l.wasPlaying && l.connected(now))) continue;
        t.voters|=1u<<i;
        // Only LAN elections need peer routes. Server sessions use lobby seats.
        if(!l.serverSeat) t.addresses[i]=l.peer.sin_addr.s_addr;
        // The proxy only carries gameplay. Votes must address the actual
        // guest socket, otherwise they go back to the disconnected host.
        auto port=l.testProxy?htons(basePort()+2*(i-1)+1):l.peer.sin_port;
        t.ports[i]=(l.serverSeat?0:port)|(l.peerUnit<<16);
        t.players[i]=l.remote;
        t.health[i]=l.combat.health;
        t.areas[i]=l.area;
    }
    auto broadcast=[&](auto& msg) {
        for(auto& dest:links) if(dest->active(now)) {
            msg.room=dest->room;
            dest->transmit(&msg,sizeof(msg));
        }
    };
    if(menu) {
        for(auto& dest:links) if(dest && dest->connected(now) && dest->wasPlaying) {
            t.room=dest->room;
            dest->transmit(&t,sizeof(t));
        }
        return;
    }
    broadcast(t);
    for(unsigned i=0;i<4;i++) {
        if(!t.areas[i]) continue;
        StandbyPage page{0x55424c4b,0,t.sequence,t.level,t.attempt,session,t.areas[i],i+1};
        if(!i) {
            if(!controlsEnemies()) continue;
            for(int j=0;j<EnemyCount;j++) if(now-sampledAt[j]<std::chrono::milliseconds(500))
                page.enemies[j]=outgoing.enemies[j];
            for(int j=0;j<24;j++) page.dead[j]=fight.dead[j].key;
        } else {
            auto& l=*links[i-1];
            if(l.assigned!=i+1 || !l.reportedOwner) continue;
            std::copy_n(l.combat.enemies,EnemyCount,page.enemies);
            if(l.deathArea==l.area) std::copy_n(l.standbyDead,24,page.dead);
        }
        broadcast(page);
    }
}
// A promoted guest may never have simulated the old host's other areas.
// Preserve confirmed deaths for audit replies without replaying combat.
static void restoreStandbyDeaths(const StandbyCache& cache) {
    const auto& t=cache.team;
    if(slot!=1 || !t.host || !t.level || !t.attempt ||
       t.level!=progress.level || t.attempt!=progress.attempt) return;
    for(const auto& page:cache.pages) {
        if(!page.area || page.host!=t.host || page.level!=t.level ||
           page.attempt!=t.attempt) continue;
        for(auto key:page.dead) audit::record(page.area,key);
    }
}
static void finishHandoff(Clock::time_point now,unsigned chosen) {
    if(!(nextState&Commit)) {
        nextState&=~AllHere;
        clearStart();
    }
    promotedUntil=now+std::chrono::seconds(6);
    promotedName=chosen?label(chosen):"A TEAMMATE";
    primary=0;
    areaMask=1u<<(slot-1);
    for(auto& p:roster) p={};
    for(auto& v:motionView) v={};
    for(auto& m:markers) m={};
    for(auto& e:relayed) e={};
    for(auto& e:outgoing.enemies) e={};
    for(auto& b:bones) b={};
    for(auto& r:requestTimes) r={};
    std::fill_n(localKills,4,0u);
    localDeaths=0;
    encounters={}; fight={}; cast={}; motion={}; rockets={};
}
// Called between pump iterations, before any link takes a reference to
// the new owner's channels. EOS keeps the same room and player identities.
static void changeServerOwner(unsigned next,Clock::time_point now,unsigned members) {
    unsigned me=slot.load();
    if(me<1 || me>4 || (me==1 && next==1) || next<1 || next>4 || !links[0] || !links[0]->serverSeat) return;
    const unsigned room=links[0]->room;
    const bool played=me==1 || links[0]->wasPlaying;
    const unsigned count=next==1?3:1;
    for(unsigned i=0;i<3;i++) {
        if(i>=count){links[i].reset();continue;}
        links[i]=std::make_unique<Link>();
        auto& l=*links[i];
        l.hosting=next==1;
        l.serverSeat=l.hosting?i+2:next;
        l.peerSeat=l.hosting?i+2:1;
        l.room=room;
        l.peer.sin_family=AF_INET;
        l.peer.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        l.peer.sin_port=htons(basePort()+2*i+int(l.hosting));
        if(!l.hosting || (members&(1u<<i))) l.seen=now;
        l.wasPlaying=played && (!l.hosting || (members&(1u<<i)));
    }
    slot=next;
    owner=next==1?1:0;
    if(next==1){
        std::swap(board.seats[0],board.seats[me-1]);
        board.seats[0].ping=0;
        if(!(members&(1u<<(me-2))))board.seats[me-1]={};
        board.mask=1;
        participants=members;
        needHostMap=false;
        for(auto& f:followers) f={};
        restoreStandbyDeaths(backup);
        nextBackup={};
    }
    clearBackup();
    finishHandoff(now,next==1?me:0);
}
static bool adminReply(const char* line){
    ChatPacket m{AdminNotice,0,++chatSeq,progress.level,progress.attempt,unsigned(slot.load()),session};
    std::snprintf(m.text,sizeof m.text,"%s",line);
    appendChat(m,Clock::now());
    return true;
}
// Publish a preferred successor until every current guest has accepted
// the same roster. Only then release the host ports for the LAN election.
static void yieldHost(Clock::time_point now){
    bool validRoster=now<transfer.deadline && !nextState && !missionFailed && areaId;
    for(unsigned i=1;i<4;i++){
        auto& link=*links[i-1];
        if(link.active(now) ? incarnation(link.remote)!=transfer.identities[i] :
           (transfer.identities[i] || link.connected(now)))validRoster=false;
    }
    if(validRoster && transfer.ready!=transfer.voters)return;
    const unsigned target=transfer.target;
    auto& old=*links[target-2];
    if(validRoster){
        int port=basePort()+2*(target-2);
        auto guest=std::make_unique<Link>(old.peer.sin_addr.s_addr,0,port,old.room);
        if(guest->sock!=INVALID_SOCKET){
            guest->hosting=false;guest->peerSeat=1;guest->wasPlaying=true;guest->seen=now;
            for(auto& l:links)l.reset();
            links[0]=std::move(guest);
            lanHost.release();
            slot=target;owner=0;participants=0;
            clearBackup();
            finishHandoff(now,target);
            return;
        }
    }
    transfer={};nextBackup={};
    adminReply("HOST TRANSFER CANCELLED");
}
// Run only after all receive loops have returned. No socket is destroyed
// while Link::tick or a packet handler still holds its address.
static void migrate(Clock::time_point now) {
    // EOS routes are installed by the lobby worker. Never elect a second
    // host based on a timeout, even if the transport has gone quiet.
    if(links[0] && links[0]->serverSeat) return;
    if(slot==1) {
        if(transfer.target){yieldHost(now);return;}
        if(now>=handoff.until || now<handoff.next) return;
        handoff.next=now+std::chrono::milliseconds(200);
        for(unsigned i=1;i<4;i++) {
            auto& l=*links[i-1];
            auto& dst=handoff.targets[i];
            if(dst.sin_port && !l.active(now))
                sendto(l.sock,(char*)&handoff.commit,sizeof(Election),0,(sockaddr*)&dst,sizeof(dst));
        }
        return;
    }
    auto& t=backup.team;
    if(!eligible(t) || !links[0]) return;
    auto& old=*links[0];
    if(!old.wasPlaying || t.host!=incarnation(old.remote) || now-old.seen<std::chrono::seconds(4)) {
        handoff={};
        return;
    }
    // Never elect from a stale roster.
    if(backup.updated+std::chrono::seconds(2)<old.seen || now-backup.updated>std::chrono::seconds(30)) return;
    unsigned me=slot.load(),chosen=successor(t);
    Election msg{0x56424c4b,old.room,t.host,t.level,t.attempt,t.voters,chosen,me,session};
    if(chosen!=me) {
        auto dst=endpoint(t,chosen);
        if(!handoff.accepted) {
            if(now>=handoff.next) {
                handoff.next=now+std::chrono::milliseconds(200);
                sendto(old.sock,(char*)&msg,sizeof(msg),0,(sockaddr*)&dst,sizeof(dst));
            }
            return;
        }
        // Keep the bound guest socket (including its VPN/LAN interface),
        // but discard the old host's sequence numbers and receive queues.
        auto fresh=std::make_unique<Link>();
        fresh->sock=old.sock; old.sock=INVALID_SOCKET;
        fresh->started=old.started; old.started=false;
        fresh->room=old.room; fresh->peer=dst;
        fresh->testProxy=old.testProxy;
        fresh->peer.sin_port=htons(basePort()+2*(me-2)+(old.testProxy?1000:0));
        fresh->searching=false; fresh->discover=false; fresh->wasPlaying=true;
        fresh->seen=now;
        links[0]=std::move(fresh);
        owner=0;
        clearBackup();
    } else {
        if(now<handoff.next) return;
        handoff.next=now+std::chrono::milliseconds(250);
        for(unsigned i=1;i<4;i++) if(i+1!=me && (t.voters&(1u<<i)) &&
            (handoff.votes[i]==Clock::time_point{} || now-handoff.votes[i]>std::chrono::seconds(1))) return;
        std::unique_ptr<Link> fresh[3];
        for(unsigned i=0;i<3;i++) {
            int port=basePort()+2*i;
            fresh[i]=std::make_unique<Link>(old.testProxy?htonl(INADDR_LOOPBACK):0,port,port+1,old.room);
            if(fresh[i]->sock==INVALID_SOCKET) return;
            if(i+2!=me && (t.voters&(2u<<i))) fresh[i]->seen=now;
            fresh[i]->peerSeat=i+2;
        }
        handoff={};
        msg.magic=0x48424c4b;
        handoff.commit=msg;
        handoff.until=now+std::chrono::seconds(20);
        for(unsigned i=1;i<4;i++) if(i+1!=me && (t.voters&(1u<<i)))
            handoff.targets[i]=endpoint(t,i+1);
        for(unsigned i=0;i<3;i++) links[i]=std::move(fresh[i]);
        board=t.scores;
        std::swap(board.seats[0],board.seats[me-1]);
        board.seats[0].ping=0;
        if(!t.transfer)board.seats[me-1]={};
        else {links[me-2]->seen=now;links[me-2]->wasPlaying=true;}
        board.mask=1;
        lanHost.acquire();
        slot=1;
        owner=1;
        participants=(t.transfer?t.voters:(t.voters&~(1u<<(me-1))))>>1;
        needHostMap=false;
        for(auto& f:followers) f={};
        restoreStandbyDeaths(backup);
        backup={};
    }
    finishHandoff(now,chosen);
    if(std::getenv("BLACK_TRACE")) if(auto* f=std::fopen("standby.log","a")) {
        std::fprintf(f,"handoff P%u to P%u, local P%d host session %u\n",me,chosen,slot.load(),msg.host);
        std::fclose(f);
    }
}
// Called only from the local input path with gate held. Received chat
// is display data and never enters this parser.
static bool moderationCommand(const char* text) {
    std::string cmd(text);
    for(auto& c:cmd) if(c>='A' && c<='Z')c+='a'-'A';
    const bool ban=cmd=="/ban" || cmd.compare(0,5,"/ban ")==0;
    const bool host=cmd=="/host" || cmd.compare(0,6,"/host ")==0;
    if(!host && !ban && cmd!="/kick" && cmd.compare(0,6,"/kick ")!=0)return false;
    auto reply=adminReply;
    if(slot!=1)return reply("HOST ONLY");
    auto start=cmd.find_first_not_of(' ',ban?4:5);
    if(start==std::string::npos || cmd[start]!='p' || start+1>=cmd.size() ||
       cmd[start+1]<'2' || cmd[start+1]>'4' || cmd.find_first_not_of(' ',start+2)!=std::string::npos)
        return reply(host?"USE /HOST P2, P3 OR P4":ban?"USE /BAN P2, P3 OR P4":"USE /KICK P2, P3 OR P4");
    const unsigned seat=cmd[start+1]-'0',i=seat-2;
    auto& link=links[i];
    if(!link || !link->hosting || !link->active(Clock::now()) || !link->client ||
       !incarnation(link->remote))return reply("PLAYER NOT CONNECTED");
    if(host){
        if(!areaId || nextState || missionFailed || !progress.level || !progress.attempt)
            return reply("WAIT FOR GAMEPLAY");
        if(transfer.target)return reply("TRANSFER IN PROGRESS");
        Transfer request{};
        auto now=Clock::now();
        for(unsigned j=1;j<4;j++){
            if(!links[j-1])continue;
            auto& l=*links[j-1];
            if(!l.connected(now) && !l.active(now))continue;
            if(!l.active(now) || !incarnation(l.remote))return reply("WAIT FOR PLAYERS");
            request.voters|=1u<<j;
            request.identities[j]=incarnation(l.remote);
        }
#ifdef BLACK_ONLINE
        if(link->serverSeat){
            if(!online::promoteSeat(seat))return reply("TRANSFER UNAVAILABLE");
        }else
#endif
        {
            request.target=seat;request.ticket=++backupSeq;
            request.deadline=now+std::chrono::seconds(8);
            transfer=request;nextBackup={};
        }
        return reply(("TRANSFERRING HOST TO P"+std::to_string(seat)).c_str());
    }
    auto& old=*link;
    const auto id=incarnation(old.remote);
    if(ban) roomBans.insert(old.client);
    else kickedSessions.insert(connectionKey(old.client,id));
    BootPacket notice{BootTag,old.room,old.client,id,unsigned(ban)};
    for(int n=0;n<3;++n)old.transmit(&notice,sizeof notice);
#ifdef BLACK_ONLINE
    if(old.serverSeat && ban)online::banSeat(seat);
#endif
    // Keep the bound socket, discard all player-specific queues and counters.
    auto fresh=std::make_unique<Link>();
    fresh->sock=old.sock;old.sock=INVALID_SOCKET;
    fresh->started=old.started;old.started=false;
    fresh->room=old.room;fresh->peer=old.peer;fresh->hosting=true;
    fresh->serverSeat=old.serverSeat;fresh->peerSeat=seat;fresh->testProxy=old.testProxy;
    fresh->discover=fresh->searching=old.discover;
    link=std::move(fresh);
    holds[i]={};participants&=~(1u<<i);confirmedSeats&=~(1u<<i);
    board.mask&=~(2u<<i);board.seats[seat-1]={};
    roster[seat-1]={};motionView[seat-1]={};markers[seat-1]={};
    nextBackup={};
    return reply(("P"+std::to_string(seat)+(ban?" BANNED FROM ROOM":" KICKED FROM ROOM")).c_str());
}
static void pump(const Pose &sample, Clock::time_point now) {
    if(removedByHost)return;
#ifdef BLACK_ONLINE
    if(slot>1 && links[0] && links[0]->serverSeat && online::kicked())removedByHost=banNotice=true;
    if(slot==1 && links[0] && links[0]->serverSeat && online::promotionFailed())adminReply("HOST TRANSFER FAILED");
    if(!removedByHost && slot>=1 && links[0] && links[0]->serverSeat)
        if(auto next=online::takeOwnerChange()) changeServerOwner(next,now,online::memberMask());
#endif
    if(slot>=2 && links[0] && !links[0]->active(now) && areaId) {
        owner=0;
        areaMask=0;
    }
    if (slot == 1) {
        unsigned mask = 1;
        for (int i = 0; i < 3; i++)
            if (links[i]->connected(now))
                mask |= 2u << i;
        // Keep a live incumbent when another seat (including P1) catches
        // up. Switching to a fresh simulation would reset the encounter.
        board.mask=mask;
#ifdef BLACK_ONLINE
        if(links[0]->serverSeat) {
            static Clock::time_point nextListing{};
            if(now>=nextListing) {
                nextListing=now+std::chrono::seconds(5);
                unsigned sum=0,count=0;
                for(int i=1;i<4;i++) {
                    auto ping=board.seats[i].ping;
                    if((mask&(1u<<i)) && ping) {sum+=ping;++count;}
                }
                online::updatePing(count?sum/count:0);
            }
        }
#endif
        unsigned local=1,localOwner=1;
        for(int i=0;i<3;i++) {
            auto& l=*links[i];
            l.peerSeat=i+2;
            // An early guest is not a remote streaming area. Wait until
            // P1 is in this mission before delegating enemy simulation.
            if(!areaId || !l.area || (l.area>>8)!=(areaId>>8)){
                l.group=l.assigned=0;
                continue;
            }
            l.group=l.area==areaId?1:0;
            unsigned controller=l.group;
            for(int j=0;j<3;j++) {
                auto& peer=*links[j];
                if(peer.area!=l.area || !peer.active(now)) continue;
                l.group|=2u<<j;
                if(!controller) controller=j+2;
                if(peer.assigned==unsigned(j+2)) controller=j+2;
            }
            l.assigned=controller;
            if(l.area==areaId) {local|=l.group;localOwner=controller;}
        }
        areaMask=local;
        if(owner.exchange(localOwner)!=int(localOwner)) {
            encounters={}; fight={}; motion={}; cast={}; rockets={};
            for(auto& e:outgoing.enemies) e={};
            for(auto& b:bones) b={};
        }
        for (auto &l : links) {
            l->members = mask;
            for (int j = 0; j < 3; j++) {
                l->relay[j] = links[j]->active(now) ? links[j]->remote : Pose{};
                l->stamps[j+1]=links[j]->stamps[0];
            }
        }
    }
    for (auto &l : links)
        if (l)
            l->tick(sample, now);
    if(removedByHost){
        clearBackup();
        owner=0;areaMask=0;
        links[0]->live=false;links[0]->seen={};links[0]->wasPlaying=false;
        for(auto& p:roster)p={};
#ifdef BLACK_ONLINE
        if(links[0]->serverSeat)online::stop();
#endif
        return;
    }
    if(valid(sample) || missionFailed || (nextState&AtSelect)) migrate(now);
    if(slot==1) publishBackup(sample,now);
    // Keep the original two-seat pose and diagnostic stream stable.
    if (slot == 1 && useAlly()) primary = 0;
    else if (slot == 1 && !links[primary]->active(now))
        for (int i = 0; i < 3; i++)
            if (links[i]->active(now)) {
                primary = i;
                break;
            }
}
void reportMissionFailure() {
    std::lock_guard lock(gate);
    missionFailed=true;
    retryApplied=false;
    for(auto& l:links) if(l) l->nextCampaign={};
}
void confirmRetry(Retry choice) {
    std::lock_guard lock(gate);
    if(slot!=1 || !missionFailed || !progress.level || !progress.attempt) return;
    retryChoice=choice; retryLevel=progress.level; retryAttempt=progress.attempt;
    retryApplied=true;
    for(auto& l:links) if(l) l->nextCampaign={};
}
Retry hostRetry(bool consume) {
    std::lock_guard lock(gate);
    if(slot<2 || !missionFailed || retryApplied || !links[0] || !progress.level) return Retry::None;
    auto& l=*links[0];
    auto& p=l.campaign;
    if(Clock::now()-l.campaignAt>=std::chrono::seconds(1) ||
       p.progress.level!=progress.level) return Retry::None;
    if(p.next==(Failed|ReturnLobby) && !p.mission && p.progress.attempt==progress.attempt) {
        if(consume) {
            retryApplied=true;
            retryChoice=Retry::Lobby;
        }
        return Retry::Lobby;
    }
    bool loaded=(p.returning&8)!=0;
    if(p.progress.attempt!=progress.attempt+unsigned(loaded) ||
       (loaded ? !playable(p) : !(p.next&Failed))) return Retry::None;
    auto choice=Retry(p.returning&6);
    if(choice!=Retry::Restart && choice!=Retry::Continue) return Retry::None;
    if(!consume) return choice;
    retryApplied=true;
    retryChoice=choice;
    return choice;
}
Retry pendingRetry() {
    std::lock_guard lock(gate);
    return missionFailed && retryApplied ? retryChoice : Retry::None;
}
bool hostFailed() {
    std::lock_guard lock(gate);
    if(slot<2 || !links[0] || !progress.level) return false;
    auto& l=*links[0];
    const auto& packet=l.campaign;
    const auto& other=packet.progress;
    if(Clock::now()-l.campaignAt>=std::chrono::seconds(1) || other.level!=progress.level ||
       !progress.attempt) return false;
    // A fast host may already have reloaded before the failure packet arrives.
    // Only a confirmed retry for this exact attempt can force a missed failure.
    if(other.attempt==progress.attempt) return (packet.next&Failed) && other.count==progress.count;
    const auto choice=Retry(packet.returning&6);
    return other.attempt==progress.attempt+1 && playable(packet) && (packet.returning&8) &&
           (choice==Retry::Restart || choice==Retry::Continue);
}
bool exchangeProgress(const Progress& local,Progress& remote) {
    std::lock_guard lock(gate);
    if(!slot || !links[0]) return false;
    if(progress.level!=local.level || progress.attempt!=local.attempt) {
        used=0;
        if(progress.level) {
            audit::reset(); waves::reset(); breaks::reset(); gunDrops.clear();
            for(auto& l:links) if(l) l->waveCursor={};
            localProps.count=worldProps.count=0;
            for(auto& link:links) if(link) {
                link->repairs={}; link->lastAudit=link->nextAudit={};
                link->resetProps();
            }
        }
    }
    // Native loading can reset before the briefing stops reporting Commit.
    // A live objective table on the confirmed initial map supersedes that page.
    if(slot==1 && local.level && local.attempt && areaId && !missionFailed &&
       (nextState&255u)==(AtSelect|InitialSelect|AllHere|Commit)) {
        unsigned page=nextState>>8;
        if(page>=1 && page<=8 && missionMaps[page-1]==(areaId>>8)) {
            nextState=0;
            for(auto& link:links) if(link) link->nextCampaign={};
        }
    }
    progress=local;
    for(int i=0;i<3;i++) if(links[i] && links[i]->active(Clock::now())) participants|=1u<<i;
    remote=local;
    bool found=false;
    auto now=Clock::now();
    for(auto& link:links) {
        if(!link || now-link->campaignAt>=std::chrono::seconds(1)) continue;
        auto& other=link->campaign.progress;
        if(other.level!=local.level || other.attempt!=local.attempt || other.count!=local.count) continue;
        found=true;
        if(other.actionHash==local.actionHash)
            for(int i=0;i<8;i++) remote.collected[i]|=other.collected[i];
        for(unsigned i=0;i<local.count && i<128;i++) {
            auto a=other.goals[i];
            auto& b=remote.goals[i];
            if(a.state<=3 && (a.state>b.state || (a.state==b.state && a.step>b.step))) b=a;
        }
    }
    return found;
}
unsigned dockScene(unsigned local) {
    std::lock_guard lock(gate);
    if(!slot || (areaId>>8)!=6 || !progress.level || !progress.attempt || missionFailed) return 0;
    const auto now=Clock::now();
    auto previous=dockFlags;
    dockFlags|=local;
    bool ready=true;
    for(auto& link:links) {
        if(!link || !link->active(now)) continue;
        const auto& p=link->campaign;
        if(p.progress.level!=progress.level || p.progress.attempt!=progress.attempt ||
           now-link->campaignAt>std::chrono::seconds(2) || p.next) continue;
        if(slot==1) {
            dockFlags|=p.returning&DockRequest;
            ready &= (p.returning&DockReady)!=0;
            if(dockFlags&DockStart) dockFlags|=p.returning&DockSkip;
        } else {
            if((p.returning&DockDone) && !(dockFlags&DockRequest)) return DockDone;
            dockFlags|=p.returning&(DockRequest|DockStart|DockSkip);
        }
    }
    if(slot==1 && ready && (dockFlags&DockRequest) && (dockFlags&DockReady))
        dockFlags|=DockStart;
    if(previous!=dockFlags) for(auto& l:links) if(l) l->nextCampaign={};
    return dockFlags;
}
bool skipFilm(uint32_t film,bool pressed) {
    std::lock_guard lock(gate);
    if(!slot) return false;
    auto now=Clock::now();
    if(pressed) {
        skipKey=film;
        skipUntil=now+std::chrono::seconds(4);
        for(auto& l:links) if(l) l->nextCampaign={};
    }
    pump({},now);
    for(auto& l:links) if(l && l->campaign.skip==film &&
        now-l->campaignAt<std::chrono::milliseconds(600)) {
        if(film==CreditsRoll && (l->campaign.progress.level!=progress.level ||
            l->campaign.progress.attempt!=progress.attempt)) continue;
        if(slot==1 && (skipKey!=film || now>=skipUntil)) {
            skipKey=film;
            skipUntil=now+std::chrono::seconds(4);
            for(auto& peer:links) if(peer) peer->nextCampaign={};
            pump({},now);
        }
        return true;
    }
    return false;
}
static unsigned lobbyMembers() {
#ifdef BLACK_ONLINE
    if(links[0] && links[0]->serverSeat) return online::memberMask();
#endif
    return 0;
}
// Leave the map, not the room. Keep the attempt identity until everyone
// has made it back through their own results and storage screens.
static void cancelBriefing(bool guestBack) {
    queued=-1;
    upcoming=committedMission=0;
    joining={};
    entryMap={};
    awaitingBriefing=true;
    clearStart();
    nextState=ReturnLobby;
    for(auto& l:links) if(l) {
        l->leftBriefing=guestBack;
        l->localReady=l->acceptedPage=l->acceptedTicket=0;
        if(slot==1) l->peerReady=0;
        l->heartbeat=l->nextCampaign={};
    }
}
bool quitTransition() {
    std::lock_guard lock(gate);
    if(!slot || !links[0] || awaitingSeats || (nextState&Commit)) return false;
    if(slot==1) {
        if(!missionFailed && !upcoming && !awaitingBriefing && !nextState) return false;
    } else if(!missionFailed || !retryApplied || retryChoice!=Retry::Lobby) return false;
    cancelBriefing(false);
    pump({},Clock::now());
    return true;
}
// The initial briefing has no campaign progress yet. Later briefings
// also match the completed objective table and attempt. Only P1 commits.
StartState nextLobby(bool open,bool start,unsigned map,bool initial,bool back) {
    std::lock_guard lock(gate);
    if(!slot || !links[0]) return StartState::Waiting;
    auto now=Clock::now();
    // Repeat the return until the host starts a fresh lobby handshake.
    // A delayed return from a previous attempt must never cancel a new map.
    if(slot>1 || nextState==ReturnLobby) {
        auto& host=*links[0];
        const auto& p=host.campaign;
        // Initial briefings have no attempt yet. The title heartbeat must
        // also withdraw its start request before we accept a cancellation.
        bool same=entryMap.page ? (p.progress.level==entryMap.level && p.progress.attempt==entryMap.attempt) :
            initial ? (host.connected(now) && host.peerReady==16) :
            (progress.level && progress.attempt && p.progress.level==progress.level &&
             p.progress.attempt==progress.attempt);
        if(nextState==ReturnLobby || (p.next==ReturnLobby && !p.mission &&
           now-host.campaignAt<std::chrono::seconds(2) && same)) {
            if(nextState!=ReturnLobby) cancelBriefing(false);
            pump({},now);
            return StartState::ReturnLobby;
        }
    }
    // A committed launch cannot be withdrawn halfway through its acknowledgements.
    if(back && !(nextState&Commit) && !awaitingSeats) {
        cancelBriefing(slot>1);
        pump({},now);
        return StartState::ReturnLobby;
    }
    // Remain connected while slower peers are still saving their profiles.
    if(!open && !nextState) {
        if(!initial && now-links[0]->frame>std::chrono::milliseconds(50)) pump({},now);
        return StartState::Waiting;
    }
    pump({},now);
    if(!open || map>=8) {
        if(!awaitingSeats && nextState && (!(nextState&Commit) || now-lastSelect>std::chrono::seconds(4))) {
            nextState=0;
            // With no mission loaded the periodic campaign channel stops.
            // Explicitly withdraw readiness when leaving the briefing.
            for(auto& l:links) if(l && !l->searching) {
                CampaignPacket off{0x454b4c42,l->room,++l->campaignSeq,0,progress,0};
                l->transmit(&off,sizeof(off));
            }
        }
        return StartState::Waiting;
    }
    lastSelect=now;
    if(slot>1 && entryMap.page){
        if(map+1!=entryMap.page) return StartState::Waiting;
        initial=false; // Arrived via the title UI, but P1 is between levels.
    }
    unsigned priorLevel=entryMap.page?entryMap.level:progress.level;
    unsigned priorAttempt=entryMap.page?entryMap.attempt:progress.attempt;
    unsigned page=AtSelect|(initial?unsigned(InitialSelect):0u)|((map+1)<<8);
    bool host=slot==1;
    auto launch=[&] {
        // Pin the same internal map on both sides, even if the profile
        // selected a different unlock while moving through the frontend.
        if(host) queued=int(missionMaps[map]);
        awaitingBriefing=false;
        return StartState::Launch;
    };
    if((nextState&Commit) && (nextState&~(Commit|AllHere))==page && !awaitingSeats)
        return launch();
    if(!host){
        // The final commit may have expired before the native page took
        // input. A live host already playing this map is also proof of launch.
        // Never use the old world still running behind the results screen.
        auto& link=*links[0];
        auto& packet=link.campaign;
        bool newWorld=initial || (priorLevel && (packet.progress.level!=priorLevel ||
            (priorAttempt && packet.progress.attempt>priorAttempt)));
        if(newWorld && link.active(now) && now-link.campaignAt<std::chrono::milliseconds(600)
           && playable(packet) && packet.mission==missionMaps[map]+1){
            link.acceptedTicket=link.acceptedPage=0;
            committedMission=packet.mission;
            needHostMap=true;mapLocked=false;
            nextState=page|Commit;
            return launch();
        }
    }
    unsigned present=host?lobbyMembers():0;
    unsigned peers=host?participants:1u;
    if(host) for(unsigned i=0;i<3;i++) if(links[i]) {
        auto& l=*links[i];
        // A client may reach the map before its title acknowledgement.
        // Include it even if the start request is already being repeated.
        bool atMap=now-l.campaignAt<std::chrono::seconds(2) &&
            (l.campaign.next&~(AllHere|Commit))==page;
        if(atMap || (!initial && (l.active(now) || (l.connected(now) && (l.peerReady&16)) || (present&(1u<<i)))) ||
           (initial && l.connected(now) && (l.peerReady&64))) peers|=1u<<i;
        if(!(present&(1u<<i)) && now-l.seen>std::chrono::seconds(15) && now-l.campaignAt>std::chrono::seconds(15))
            peers&=~(1u<<i);
    }
    if(host) participants=peers;
    bool ready=(initial || priorLevel) && (host || peers);
    bool commit=false;
    for(unsigned i=0;i<3;i++) if(peers&(1u<<i)) {
        auto& l=*links[i];
        auto& p=l.campaign;
        bool match=now-l.campaignAt<std::chrono::milliseconds(750) &&
            (p.next&~(AllHere|Commit))==page && (initial ||
            (p.progress.level==priorLevel && p.progress.attempt==priorAttempt));
        if(host && awaitingSeats && match && (p.next&Commit) &&
           (p.items[0]==startTicket || (!l.compactPeer && !p.items[0])))
            confirmedSeats|=1u<<i;
        ready &= match && (host || (p.next&AllHere));
        if(!host) commit=match && (p.next&Commit);
    }
    if(host && awaitingSeats){
        if((confirmedSeats&peers)!=peers) return StartState::Starting;
        awaitingSeats=false;
        return launch();
    }
    unsigned before=nextState;
    nextState=page;
    if(ready && host) nextState|=AllHere;
    if(ready && (host?start:commit)) {
        nextState|=Commit;
        if(host){
            confirmedSeats=0;
            startTicket=unsigned(now.time_since_epoch().count())|1u;
            awaitingSeats=peers!=0;
        }else{
            links[0]->acceptedPage=links[0]->campaign.next;
            links[0]->acceptedTicket=links[0]->campaign.items[0];
            // The host just committed this exact briefing with every player ready.
            // Keep it even after the frontend withdraws its readiness packet.
            committedMission=missionMaps[map]+1;
            needHostMap=true;mapLocked=false;
        }
    }
    if(before!=nextState) {
        for(auto& l:links) if(l) l->nextCampaign={};
        pump({},now);
    }
    if(awaitingSeats) return StartState::Starting;
    if(nextState&Commit) return launch();
    return ready?StartState::Ready:StartState::Waiting;
}
// Title-only handshake. The guest opts in by staying on the co-op page.
// Repeat requests and acknowledgements in lobby heartbeats until loading.
StartState titleLobby(bool open,bool start) {
    std::lock_guard lock(gate);
    if(!slot || !links[0]) return StartState::Waiting;
    constexpr unsigned ready=16,request=32,ack=64;
    auto now=Clock::now();
    auto set=[](Link& link,unsigned bits) {
        if(link.localReady!=bits) { link.localReady=bits; link.heartbeat={}; }
    };
    if(!open) {
        for(auto& link:links) if(link) set(*link,0);
        return StartState::Waiting;
    }
    if(slot==1) {
        unsigned present=lobbyMembers();
        bool allReady=true,allAck=true,pending=false;
        for(unsigned i=0;i<3;i++) if(links[i]){
            auto& l=*links[i];
            if(l.connected(now) || (l.seen!=Clock::time_point{} && now-l.seen<std::chrono::seconds(15)))
                present|=1u<<i;
            if(!(present&(1u<<i))) continue;
            bool fresh=l.connected(now);
            allReady &= fresh && (l.peerReady&ready);
            allAck &= fresh && (l.peerReady&ack) && (!l.peerPage || l.peerPage==choice.load()+1);
            pending |= (l.localReady&request)!=0;
        }
        bool launch=pending || (allReady && start);
        for(unsigned i=0;i<3;i++) if(links[i])
            set(*links[i],ready | (launch && (present&(1u<<i))?request:0));
        if(launch && allReady && allAck) {
            participants=present;
            awaitingBriefing=true;
            // Don't advertise the previous attempt as an initial map commit.
            if(nextState==ReturnLobby) { progress={};missionFailed=retryApplied=false; }
            clearStart();nextState=0;
            return StartState::Launch;
        }
        if(launch) return StartState::Starting;
        return allReady?StartState::Ready:StartState::Waiting;
    }
    if(now-links[0]->frame>std::chrono::milliseconds(100)) pump({},now);
    if(slot==1) return StartState::Waiting;
    auto& host=*links[0];
    auto& packet=host.campaign;
    unsigned page=packet.next>>8, flags=packet.next&255u;
    if(host.leftBriefing) {
        // Back on a guest should neither cancel everyone else's briefing
        // nor bounce the guest straight back into the same screen.
        bool atMap=(host.peerReady&request) || ((flags&(AtSelect|Between)) &&
            now-host.campaignAt<std::chrono::milliseconds(750));
        if(atMap && !start && host.connected(now)) {
            set(host,0);
            return StartState::ResumeBriefing;
        }
        host.leftBriefing=false;
    }
    // A guest can arrive after the title start request was sent. Match the
    // host's first map as well as subsequent campaign maps.
    bool firstMap=(flags&InitialSelect)!=0;
    unsigned select=flags&~InitialSelect;
    if(page>=1 && page<=8 && !packet.mission && host.connected(now) &&
       now-host.campaignAt<std::chrono::milliseconds(750) &&
       (flags==Between || select==AtSelect || select==(AtSelect|AllHere) || select==(AtSelect|AllHere|Commit))){
        choice=page-1;
        set(host,ready);
        // A new player has no previous results to save. Let them enter the
        // upcoming map immediately, but only a matching host commit can load it.
        if(!firstMap && (!packet.progress.level || !packet.progress.attempt))
            return StartState::Waiting;
        awaitingBriefing=true;
        entryMap=firstMap?BriefingEntry{}:BriefingEntry{page,packet.progress.level,packet.progress.attempt};
        if(firstMap) { progress={};missionFailed=retryApplied=false; }
        nextState=0;
        joining={};needHostMap=true;mapLocked=false;committedMission=0;
        set(host,ready|ack);
        return StartState::Launch;
    }
    if(host.active(now) && now-host.campaignAt<std::chrono::milliseconds(600) &&
       playable(packet)) {
        set(host,0);
        if(!start) return (packet.returning&1) ? StartState::Rejoin : StartState::Join;
        needHostMap=true; mapLocked=false;
        awaitingBriefing=false;
        joining={packet.mission,packet.progress.attempt,packet.progress.level,true};
        return StartState::Launch;
    }
    bool connected=host.connected(now) && (host.peerReady&ready);
    if(connected && (host.peerReady&request) && host.peerPage) {
        if(nextState==ReturnLobby) { nextState=0;progress={};missionFailed=retryApplied=false; }
        choice=host.peerPage-1;
        awaitingBriefing=true;
        joining={};committedMission=0;
        needHostMap=true; mapLocked=false;
        set(host,ready|ack);
        pump({},now);
        return StartState::Launch;
    }
    // A hello still goes out while waiting, but only acknowledge readiness
    // once we have received the host's own lobby heartbeat.
    set(host,connected?ready:0);
    return connected?StartState::Ready:StartState::Waiting;
}
// A synchronized launch can stream the agreed map immediately. A late
// join still needs a fresh host world because it never saw a briefing commit.
bool prepareMissionLoad() {
    std::lock_guard lock(gate);
    if(slot && awaitingBriefing) return false;
    if(slot<2 || !needHostMap || mapLocked) return true;
    auto now=Clock::now();
    if(now-links[0]->frame>std::chrono::milliseconds(30)) pump({},now);
    if(slot==1) return true;
    auto& host=*links[0];
    auto& packet=host.campaign;
    if(committedMission && !joining.late) {
        joining={committedMission,0,0,false};
        committedMission=0;
        mapLocked=true;
        return true;
    }
    if(!host.active(now) || now-host.campaignAt>=std::chrono::milliseconds(600) ||
       !playable(packet)) return false;
    joining={packet.mission,packet.progress.attempt,packet.progress.level,joining.late};
    mapLocked=true;
    return true;
}
unsigned joinArea(int seat) {
    std::lock_guard lock(gate);
    if(slot==1 && seat>=2 && seat<=4 && links[seat-2]) {
        auto& l=*links[seat-2];
        return terrainSnapshot(l.area,l.peerUnit);
    }
    auto level=joining.mission?joining.level:progress.level;
    auto attempt=joining.mission?joining.attempt:progress.attempt;
    if(seat<1 || seat>4 || !backup.team.host ||
       backup.team.level!=level || backup.team.attempt!=attempt ||
       Clock::now()-backup.updated>std::chrono::seconds(2)) return 0;
    return terrainSnapshot(backup.team.areas[seat-1],backup.team.ports[seat-1]>>16);
}
JoinTarget pendingJoin() {
    std::lock_guard lock(gate);
    return slot>1 ? joining : JoinTarget{};
}
// Resolve the attempt only against the actual objective table after streaming.
unsigned resolveJoinAttempt(unsigned mission,unsigned level) {
    std::lock_guard lock(gate);
    if(slot<2 || !links[0] || !mapLocked || joining.late || !mission ||
       joining.mission!=mission || joining.attempt) return 0;
    auto& host=*links[0];
    auto& packet=host.campaign;
    auto now=Clock::now();
    if(!host.active(now) || now-host.campaignAt>=std::chrono::milliseconds(600) ||
       !level || packet.progress.level!=level || !packet.progress.attempt) return 0;
    // Older hosts can keep advertising the initial briefing alongside live
    // objectives. Require the exact committed map, never a different transition.
    unsigned page=packet.next>>8;
    bool initialCommit=!packet.mission && page>=1 && page<=8 &&
        (packet.next&255u)==(AtSelect|InitialSelect|AllHere|Commit) &&
        missionMaps[page-1]+1==mission;
    if(!initialCommit && (!playable(packet) || packet.mission!=mission)) return 0;
    joining.level=level;
    return joining.attempt=packet.progress.attempt;
}
void finishJoin() {
    std::lock_guard lock(gate);
    committedMission=0;needHostMap=mapLocked=false;
    joining={};
}
uint32_t peerSession(int seat) {
    std::lock_guard lock(gate);
    return seat>=1 && seat<=4 ? incarnation(roster[seat-1]) : 0;
}
void retryHost() {
    std::lock_guard lock(gate);
    if(slot<2 || !links[0]) return;
    auto& host=*links[0];
    if(!host.reconnecting(Clock::now())) return;
    // Trigger a fresh hello and pose on the next network tick. Keep the
    // existing socket, room, session identity and cumulative hit counters.
    host.heartbeat=host.next=host.nextCampaign={};
    if(host.discover) {
        host.searching=true;
        host.peer.sin_addr.s_addr=INADDR_BROADCAST;
    }
}
Lobby poll() {
    std::lock_guard lock(gate);
    Lobby state{};
    if (!slot)
        return state;
    auto now = Clock::now();
    if (now - links[0]->frame > std::chrono::milliseconds(100))
        pump({}, now);
    auto &l = *links[0]; // A handoff can replace all links in pump.
    state.room = l.room;
    if(l.reconnecting(now) && inMission() && !nextState && !joining.mission) {
        state.offlineSeconds=unsigned(std::chrono::duration_cast<std::chrono::seconds>(now-l.seen).count());
        state.probes=l.probes;
    }
    state.hosting = l.hosting;
    state.slot = slot;
    state.count = 1;
    for (auto &entry : links)
        if (entry && entry->connected(now))
            ++state.count;
    state.connected = state.count > 1;
    if (!state.hosting && state.connected) {
        state.count = 2;
        for (int i = 2; i <= 4; i++)
            if (i != state.slot && (l.members & (1u << (i - 1))))
                ++state.count;
    }
    return state;
}
static uint32_t clip = 0, fireStarts = 0, shots = 0, magazine = 0, weaponFamily = 0;
void ammo(uint32_t before, uint32_t after) {
    if (before == after + 1 && before <= 1000)
        ++shots;
    magazine = after;
}
static bool weaponReload=false;
void animation(uint32_t hash, bool firing, uint32_t family, bool reload) {
    weaponReload=reload;
    if (family)
        weaponFamily = family;
    static bool wasFiring = false;
    if (firing && !wasFiring)
        ++fireStarts;
    wasFiring = firing;
    clip = hash;
}
static std::atomic<int> watch{0};
static std::atomic<unsigned> cycleHeld{};
static std::atomic<Clock::duration::rep> lastPlay{};
bool inMission() {return Clock::now()-Clock::time_point(Clock::duration(lastPlay.load()))<std::chrono::seconds(1);}
bool spectating() {return enabled() && watch.load()!=0;}
int watching() {return watch.load();}
static std::atomic<int> countdown{5}, readySeat{}, requestedSeat{};
static std::atomic<bool> confirmHeld{true};
bool selfOrbit() { return watch.load()!=0 && countdown.load()>2; }
void setWatch(int seat) {
    if(!seat) freeEntry=false;
    readySeat=requestedSeat=0;
    if(!seat || !watch.load()) {
        countdown=5;
        confirmHeld=true;
    }
    watch=seat;
    cycleHeld=0;
}
void beginJoinOrbit(int seat) {
    if(!seat) return;
    setWatch(seat);
    freeEntry=true;
    countdown=0;
    confirmHeld=true; // Release the button that accepted Join before spawning.
}
void requestRespawn() {
    int seat=watch.load();
    if(!endScreen() && seat && readySeat.load()==seat) requestedSeat=seat;
}
void confirmRespawn(bool pressed) {
    if(!confirmHeld.exchange(pressed) && pressed) requestRespawn();
}
bool respawnReady(int seconds,int seat) {
    countdown=seconds;
    readySeat=seconds ? 0 : seat;
    int request=requestedSeat.exchange(0);
    return !endScreen() && !seconds && seat && request==seat && watch.load()==seat;
}
bool spawnPrompt(char (&line)[48]) {
    int seconds=countdown.load(), seat=watch.load();
    auto name=playerName(seat);
    if(!canRespawn()) std::snprintf(line,sizeof line,"NO RESPAWNS LEFT");
    else if(seconds) std::snprintf(line,sizeof line,"RESPAWN IN %d",seconds);
    else if(!endScreen() && seat && readySeat.load()==seat) {
        if(!joiningInOrbit() && limit.load()) std::snprintf(line,sizeof line,"TO SPAWN ON %s   %u LEFT",name.c_str(),limit.load()-used.load());
        else std::snprintf(line,sizeof line,"TO SPAWN ON %s",name.c_str());
        return true;
    }
    else std::snprintf(line,sizeof line,"NO SAFE SPAWN ON %s",name.c_str());
    return false;
}
static int findLiving(int after,Pose& pose,bool safe,bool reverse) {
    std::lock_guard lock(gate);
    if(!slot) return 0;
    auto now=Clock::now();
    for(int j=0;j<4;j++) {
        // Seats are one-based. Step from the current seat, then index the roster.
        int i=(after-1+(reverse?-(j+1):(j+1))+8)%4;
        if(i+1==slot) continue;
        auto& source=links[slot==1?i-1:0];
        if(!source || !source->active(now) || (safe && now-source->last>std::chrono::milliseconds(250))) continue;
        auto& p=roster[i];
        if(i+1!=slot && valid(p) && !(p.equipped&Fallen) && !(p.trigger&Down) && (!safe || (p.trigger&Safe))) {
            pose=(!safe && valid(motionView[i].shown))?motionView[i].shown:p;
            return i+1;
        }
    }
    return 0;
}
int nextLiving(int after,Pose& pose,bool safe) {
    return findLiving(after,pose,safe,false);
}
void cyclePlayer(bool left,bool right) {
    const unsigned keys=unsigned(left) | (unsigned(right)<<1);
    const auto previous=cycleHeld.exchange(keys);
    const int current=watch.load();
    if(!current || left==right || (previous&keys) || selfOrbit() || endScreen()) return;
    Pose p{};
    if(int next=findLiving(current,p,false,left); next && next!=current) {
        readySeat=requestedSeat=0;
        watch=next;
    }
}
void update(const Pose &local, const float *view, const float *proj) {
    std::lock_guard lock(gate);
    if (!slot)
        return;

    auto now = Clock::now();
    lastPlay=now.time_since_epoch().count();
    Pose sample = local;
    std::memset(sample.name,0,sizeof sample.name);
    std::memcpy(sample.name,myName.data(),myName.size());
    if(spectating()) sample.trigger=Down;
    sample.family = weaponFamily;
    sample.equipped = outgoing.armed ? outgoing.weapon+1 : 0;
    sample.equipped|=session<<8;
    if(joining.mission || joiningInOrbit()) sample.trigger=Down;
    else if(spectating() || (local.equipped&Fallen) || missionFailed) {
        sample.equipped|=Fallen;
        sample.trigger=Down;
    }
    localScoreFallen=(sample.equipped&Fallen)!=0;
    if(weaponReload && !spectating()) sample.equipped|=Reloading;
    sample.shots = shots;
    sample.magazine = (magazine&MagazineMask) | (local.magazine&~MagazineMask);
    if(localScoreFallen && watching() && !selfOrbit()) sample.magazine|=unsigned(watching())<<15;
    sample.clip = clip;
    sample.fireStarts = fireStarts;
    pump(sample, now);
    auto &l = *links[primary];
    unsigned mask = 0;
    for (int i = 0; i < 4; i++) {
        Pose p{};
        if (i + 1 != slot) {
            if (slot == 1) {
                if (links[i - 1]->active(now))
                    p = links[i - 1]->remote;
            } else if (l.active(now))
                p = i == 0 ? l.remote : l.relay[i - 1];
        }
        if (valid(p))
            mask |= 1u << i;
        if (valid(roster[i]) && p.shots != roster[i].shots)
            flash[i] = now + std::chrono::milliseconds(120);
        roster[i] = p;
        uint32_t stamp=0;
        if(valid(p)){
            auto& source=slot==1?*links[i-1]:l;
            if(source.internetRate()) stamp=source.stamps[slot==1?0:i];
        }
        motionView[i].advance(p,now,stamp);
        static bool measure=std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_MOTION");
        if(measure && valid(p)) {
            static auto file=std::fopen("motion.txt","w");
            if(file) {
                const auto& v=motionView[i];
                std::fprintf(file,"%.6f %f %f %f %f %f %f %f %f %f %f\n",
                    std::chrono::duration<double>(now.time_since_epoch()).count(),
                    p.eye[0],p.eye[2],v.shown.eye[0],v.shown.eye[2],v.velocity[0],v.velocity[2],
                    p.aim[0],p.aim[2],v.shown.aim[0],v.shown.aim[2]);
                if(l.seq%30==0) std::fflush(file);
            }
        }
        markers[i].vitality=p.vitality;
        markers[i].packs=p.magazine>>30;
        const auto& eye=motionView[i].shown.eye;
        const float tag[]={eye[0],eye[1]+.29f,eye[2]};
        markers[i].visible = valid(p) && !(p.trigger&Down) && !spectating() && project(tag,view,proj,markers[i]);
        if(markers[i].visible) {
            float distance=std::hypot(eye[0]-local.eye[0],eye[1]-local.eye[1],eye[2]-local.eye[2]);
            markers[i].metres=unsigned(std::round(std::clamp(distance,1.f,9999.f)));
        }
        markers[i].firing = now < flash[i];
    }
    static auto trace = std::getenv("BLACK_TRACE");
    static auto due = now;
    if (trace && now >= due) {
        static uint32_t loggedBackup=0;
        if(slot>=2 && backup.team.host && loggedBackup!=backup.team.sequence) {
            unsigned areas=0,enemies=0;
            for(auto& page:backup.pages) if(page.sequence==backup.team.sequence) {
                ++areas;
                for(auto& actor:page.enemies) if(actor.key) ++enemies;
            }
            if(auto* f=std::fopen("standby.log","a")) {
                std::fprintf(f,"P%d host %u seq %u areas %u enemies %u pickups %u\n",
                    slot.load(),backup.team.host,backup.team.sequence,areas,enemies,backup.count);
                std::fclose(f);
                loggedBackup=backup.team.sequence;
            }
        }
        due = now + std::chrono::milliseconds(250);
        if (FILE *f = std::fopen(trace, "a")) {
            std::fprintf(f,
                         "%u %u %.3f %.3f %.3f %.3f %.3f %.3f %u %08x %u %.3f %.3f %.3f %08x %u %u %u %u %u %.3f "
                         "%.3f %.3f %u %u\n",
                         l.seq, l.received, local.eye[0], local.eye[1], local.eye[2], local.aim[0], local.aim[1],
                         local.aim[2], sample.trigger&1u, clip, fireStarts, l.remote.eye[0], l.remote.eye[1],
                         l.remote.eye[2], l.remote.clip, l.remote.fireStarts, shots, magazine, l.remote.shots,
                         l.remote.magazine&MagazineMask, l.remote.aim[0], l.remote.aim[1], l.remote.aim[2], sample.family,
                         l.remote.family);
            if (auto r = std::fopen("roster.txt", "a")) {
                std::fprintf(r, "%d %u", seat(), mask);
                for (auto &p : roster)
                    std::fprintf(r, " %.4f %.4f %.4f", p.eye[0], p.eye[1], p.eye[2]);
                std::fprintf(r, "\n");
                std::fclose(r);
            }
            if (l.seq < 100) {
                FILE *matrix = std::fopen("camera.txt", "w");
                if (matrix) {
                    for (int i = 0; i < 16; i++)
                        std::fprintf(matrix, "%g %g\n", view[i], proj[i]);
                    std::fclose(matrix);
                }
            }
            std::fclose(f);
        }
    }
}
const char *status(Marker (&m)[4]) {
    std::lock_guard lock(gate);
    if (!slot)
        return "";
    if(removedByHost)return banNotice?"BANNED BY HOST - PAUSE TO QUIT":"KICKED BY HOST - PAUSE TO QUIT";
    if(nextState==ReturnLobby) return "";
    if(awaitingSeats) return "WAITING FOR PLAYERS";
    if(nextState && !(nextState&Commit)) {
        if(slot!=1) return "WAITING FOR HOST";
        if(nextState&AllHere) return "HOST   CONFIRM TO START";
        return "WAITING FOR PLAYERS";
    }
    if(Clock::now()<promotedUntil) {
        std::memcpy(m,markers,sizeof(markers));
        static thread_local std::string message;
        message=slot==1?"YOU ARE NOW HOST":promotedName+" IS NOW HOST";
#ifdef BLACK_ONLINE
        if(slot==1 && online::active()) {
            auto code=online::directory().code;
            if(!code.empty()) message+="  CODE "+code;
        }
#endif
        return message.c_str();
    }
    bool connected=false;
    for(auto& link:links) if(link && link->active(Clock::now())) connected=true;
    if(!connected && slot==1) return "";
    if(!connected && slot>1 && links[0]->connected(Clock::now())) return "WAITING FOR HOST";
    if(!connected) return slot>1 && links[0]->wasPlaying ? "RECONNECTING TO HOST" : "WAITING FOR PLAYERS";
    if(missionFailed) return "";
    if(joining.mission) return "JOINING SQUAD";
    std::memcpy(m, markers, sizeof(markers));
    if(int seat=watching()) {
        static thread_local std::string caption;
        if(selfOrbit()) return "YOU ARE DOWN";
        caption="SPECTATING "+label(seat);
        return caption.c_str();
    }
    return "";
}
} // namespace coop
