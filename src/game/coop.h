#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <string>
#include <functional>
#include <chrono>
#include <vector>
namespace coop {
struct LanGame {
    std::string name;
    uint32_t address,room,count,map,respawns,fire,ping;
    std::chrono::steady_clock::time_point seen;
    unsigned difficulty=1,capacity=4;
    bool compatible=true,silver=false;
    unsigned movement=0;
};
const std::vector<LanGame>& pollLan(std::string& status);
bool directLan(const std::string& address);
void selectLan(const LanGame& game);
void closeLanList();
inline constexpr unsigned EnemyCount=64;
inline constexpr unsigned missionMaps[]={0,1,5,3,4,6,7,8};
// The upper and lower flights of Asylum's second stairwell overlap in X/Z.
// Use eye height on the landings, with a gap between descent and return.
enum class AsylumLanding { None, Upper, Lower };
inline constexpr AsylumLanding asylumLanding(float x,float y,float z) {
    const bool stairs=z>=-21.f && z<=-6.f;
    if(y<9.f && (x<=-381.f || (stairs && x<-371.f))) return AsylumLanding::Lower;
    if(stairs && x<-358.f && x>-375.f && y>10.f && y<14.f) return AsylumLanding::Upper;
    return AsylumLanding::None;
}
unsigned respawnLimit();
bool friendlyFire();
void toggleFriendlyFire();
bool silverWeapons();
void toggleSilverWeapons();
enum MovementRule : unsigned { Ads=1, Lean=2, Sprint=4 };
constexpr unsigned MovementMask=Ads|Lean|Sprint;
unsigned movementRules();
bool allowed(MovementRule rule,bool solo=false);
void toggleMovement(MovementRule rule);
void changeRespawns(int delta);
bool canRespawn();
// Enemy records carry feet positions even when the actor is streamed out.
template<class Sight>
bool blocksRespawn(const float* feet,const float* targetEye,Sight clearSight) {
    float enemyEye[]={feet[0],feet[1]+1.45f,feet[2]};
    float squared=0;
    for(unsigned i=0;i<3;++i) {
        float delta=enemyEye[i]-targetEye[i];
        squared+=delta*delta;
    }
    if(!(squared>10.f*10.f)) return true; // Includes invalid positions (NaN).
    return squared<=50.f*50.f && clearSight(enemyEye,targetEye);
}
void usedRespawn();
bool originalPause();
void originalPause(bool active);
unsigned missionChoice();
void chooseMission(int delta);
int takeMission();
void queueMission();
void beginResults(unsigned mission,bool passed);
void armReplay(unsigned map);
inline constexpr unsigned ChatLimit=54;
struct ChatView { std::string spectators; char lines[4][ChatLimit+16]; bool down[4],healed[4]; char draft[ChatLimit+1]; bool editing; };
ChatView chatView();
void healedBy(int seat);
void collectibleProgress(unsigned flags,unsigned done,unsigned total);
bool collectibleNotice(char (&line)[32]);
bool typing();
void chatKey(int key);

std::string playerName(int seat);
std::string configuredName();
void setName(std::string name);
// BLACK's second controller preset rotates suppressor, firing mode and
// health pack between Y and the vertical D-pad. Keyboard actions retain
// their own bindings even when that controller preset is selected.
struct PackLayout {
    bool onY=false;
    constexpr int keyboardButton(int button) const {
        if(!onY)return button;
        return button==9?3:button==3?8:button==8?9:button;
    }
    template<class Pad> bool read(Pad& pad,bool consume) const {
        bool down=onY ? pad.analog[3]>32 : (pad.buttons&2)!=0;
        if(consume){
            if(onY)pad.analog[3]=0;
            else pad.buttons&=~2u;
        }
        return down;
    }
};
void setPackLayout(unsigned nativeButton);
PackLayout packLayout();
enum class PackAction { Idle, Holding, Self, Give, Spent };
struct PackButton {
    uint64_t start=0;
    bool held=false,spent=false;
    PackAction poll(bool down,bool allowed,uint64_t now) {
        if(!allowed) { held=down; spent=down; return PackAction::Idle; }
        if(!held && !down) return PackAction::Idle;
        if(!held) {held=true;spent=false;start=now;}
        held=down;
        if(spent) return PackAction::Spent;
        if(now-start>=500) {spent=true;return PackAction::Give;}
        return down?PackAction::Holding:PackAction::Self;
    }
};
void packInput(bool down,bool allowed);
PackAction packAction();
struct Aid {
    uint32_t life, request, target, reply[4];
};
struct TeamHits {
    uint32_t life, total;
    unsigned accept(TeamHits next,uint32_t currentLife) {
        if(!currentLife || next.life!=currentLife) return 0;
        if(life!=currentLife) *this={currentLife,0};
        if(next.total<=total) return 0;
        unsigned amount=next.total-total;
        total=next.total;
        return amount;
    }
};
struct Pose {
    float eye[3], aim[3];
    uint32_t trigger, clip, fireStarts, shots, magazine, family, equipped;
    char name[12];
    float vitality;
    Aid aid;
    TeamHits hits[4];
};
// The native magazine needs 10 bits. Carry visual state in the spare bits
// so movement, relayed seats and late joins all use the same snapshot.
constexpr unsigned MagazineMask=1023u;
inline unsigned backWeapon(const Pose& p){return (p.magazine>>10)&31u;} // id+1, 0 = none
inline unsigned watchedSeat(const Pose& p){return (p.magazine>>15)&7u;}
inline unsigned tossSerial(const Pose& p){return (p.magazine>>18)&255u;}
inline unsigned loadout(unsigned other,unsigned toss){
    return ((other<=17?other:0u)<<10)|((toss&255u)<<18);
}
constexpr unsigned Fallen=0x40000000u; // actual death, distinct from joining
constexpr unsigned Reloading=0x80000000u; // high bit of equipped
// In-flight native bullets can survive the removal of their shooter's gun.
template<class ReadWord>
inline bool retireDetachedBullet(uint8_t& active,uint32_t shot,ReadWord read) {
    if(!active || (shot && read(shot+4))) return false;
    active=0;
    return true;
}
inline bool reloadState(unsigned state,unsigned request) { return state==4 || request==10; }
inline unsigned respawnRounds(unsigned loaded,unsigned reserve,unsigned capacity,unsigned pack,unsigned limit) {
    if(loaded || reserve || !capacity || !limit) return 0;
    unsigned amount=pack ? pack : capacity;
    return amount<limit ? amount : limit;
}
constexpr unsigned Down=2, Safe=4, Crouch=8;
// Above the four event flags: 10 bits eye drop (mm), 8 signed lean,
// 5 sprint carry and 5 aim. Keep the size of every relayed pose unchanged.
inline unsigned eyeDrop(const Pose& p) { return (p.trigger>>4)&1023u; }
inline float eyeHeight(const Pose& p) { return 1.45f-.001f*float(eyeDrop(p)); }
struct Stance {
    float lean,carry,aim;
    void write(Pose& p) const {
        auto bits=[](float x,int limit) {
            return unsigned(std::lround(std::clamp(x,-1.f,1.f)*limit));
        };
        p.trigger=(p.trigger&0x3fffu) | ((bits(lean,127)&255u)<<14) |
                  (bits(std::max(0.f,carry),31)<<22) | (bits(std::max(0.f,aim),31)<<27);
    }
    Stance toward(Stance b,float t) const {
        return {lean+(b.lean-lean)*t,carry+(b.carry-carry)*t,aim+(b.aim-aim)*t};
    }
};
inline Stance stance(const Pose& p) {
    int side=int((p.trigger>>14)&255u);
    return {(side>127?side-256:side)/127.f,((p.trigger>>22)&31u)/31.f,(p.trigger>>27)/31.f};
}
// Invert the horizontal part of LeanView. Moving the camera around a
// corner must not drag the feet or look like a strafing step.
inline void shiftLean(Pose& p,float sign) {
    float share=stance(p).lean*.75f;
    if (!share) return;
    float len=std::hypot(p.aim[0],p.aim[2]);
    if (!(len>.001f)) return;
    float d=sign*.508f*share*std::cos(.27925268f*share)/len;
    p.eye[0]-=p.aim[2]*d;
    p.eye[2]+=p.aim[0]*d;
}
bool inMission();
struct Score { uint32_t kills,deaths,ping,respawnsUsed; };
struct Board { Score seats[4]; unsigned mask; };
Board scores(unsigned* fallenMask=nullptr);
void holdScores(bool held);
bool showingScores();
void playerDeath();
void enemyKill(unsigned seat);
struct GunDrop {
    uint32_t key,area,weapon,ammo;
    float transform[16],linear[4],spin[4];
};
uint32_t publishDrop(GunDrop drop);
unsigned currentDrops(GunDrop* out,unsigned capacity);
void syncLoot(unsigned slot,uint32_t key,float* pos);
void setPausePage(bool open);
bool pausePage();
bool healPrompt();
bool endScreen();
void setEndScreen(bool active);
bool spectating();
bool selfOrbit();
void cyclePlayer(bool left,bool right);
void requestRespawn();
void confirmRespawn(bool pressed);
bool respawnReady(int seconds,int seat);
// True when the HUD should prepend the active spawn control.
bool spawnPrompt(char (&line)[48]);
void setWatch(int seat);
void beginJoinOrbit(int seat);
bool joiningInOrbit();
int watching();
int nextLiving(int after,Pose& pose,bool safe=false);
struct Skeleton {
    uint32_t key,count;
    int16_t matrix[32][12];
};
void shareSkeleton(unsigned index,Skeleton& pose);
struct Round {
    uint32_t id, weapon;
    float origin[3], direction[3], speed, range;
};
struct Blast {
    uint32_t id, kind;
    float pos[3], direction[3], radius, damage;
    uint32_t effect, source;
    uint16_t area;
    uint8_t objectTrigger, rocketTag;
    uint32_t effectHigh;
};
constexpr unsigned BlastCount=24;
struct BlastBatch { Blast events[BlastCount]; };
bool readBlasts(BlastBatch& out,int source);
struct BrokenPart { uint32_t key; uint16_t stage; uint8_t part; bool remove=true; };
void recordBreak(BrokenPart part);
void readBreaks(std::vector<BrokenPart>& out);
constexpr uint32_t SettledProp=8, ScriptProp=9, TransformPart=0xfffffffeu;
struct PropState {
    uint32_t key, part;
    float health;
    uint32_t stage, transition;
    float point[3], direction[3], force;
    // Only pushes use physical force. Cues use -1 for history-only delivery.
    bool cue() const { return transition==6 || transition==7; }
    bool historical() const { return cue() && force<0; }
};
constexpr unsigned PropCount=4096;
struct PropHistory { unsigned count; PropState items[PropCount]; };
void damageProp(PropState state);
bool readProps(PropHistory& out);
// Native primary and alternate rounds include 1000-unit/s projectiles.
constexpr bool validRoundSpeed(float speed) { return speed>0 && speed<=1000; }
// Only level identifiers cross the network. Each machine resolves its own objects.
struct Encounter { uint32_t node,spawn,wave,spawnHigh=0; };
struct WaveProgress { uint32_t node,spawn,next,remaining; };
// Some mission actors have no soldier ID. Zero marks an empty network
// record, so use the stable script node for these actors only.
constexpr uint32_t soldierKey(uint32_t spawn,uint32_t node) {return spawn?spawn:node;}
void recordWave(WaveProgress wave);
WaveProgress waveProgress(uint32_t node,uint32_t spawn,unsigned* nextWave=nullptr);
void authorize(unsigned index,Encounter value);
void publishEncounters(const Encounter (&live)[EnemyCount]);
struct MissingEnemy {
    std::chrono::steady_clock::time_point first{},last{};
    bool expired(const Encounter& actor);
};
void requestEncounter(Encounter value);
// A fresh roster with no matching wave returns true with an empty value.
bool encounter(uint32_t node,Encounter& value,const std::function<bool(const Encounter&)>& accept={});
int requestingSeat(Encounter expected);
bool remoteSoldierReady(int seat);
bool seatPose(int seat,Pose& pose,float* velocity=nullptr);
unsigned triggerPoses(Pose (&poses)[4]);
struct Performance {
    uint32_t key,spawn,wave;
    char lower[13],upper[13];
};
void retireEnemy(uint32_t key);
bool retiredEnemy(uint32_t key);
void publishPerformance(unsigned i,Performance state);
bool readPerformance(uint32_t key,uint32_t spawn,Performance& out);
// The low byte is the stock stance. Carry actual locomotion speed in
// millimetres per second separately from the AI's requested velocity.
constexpr uint32_t LocalBlend=1u<<31;
inline uint32_t blendState(uint8_t stance,float speed){
    return speed>=0 && speed<=30 ? LocalBlend|(uint32_t(speed*1000.f+.5f)<<8)|stance : stance;
}
struct Motion {
    uint32_t key;
    float body, yaw, pitch, speed, dir[3];
    uint32_t stance;
};
void publishMotion(unsigned index,Motion state);
bool readMotion(uint32_t key,Motion& state);
struct Intent { uint32_t key, target; float yaw, pitch; };
constexpr unsigned VolleyCount=40;
struct Volley { uint32_t key,id; float aim[3]; };
struct Death { uint32_t key,id; float healthPack[3]; };
void syncHealthPack(uint32_t enemy,float* pos);
struct Rocket {
    uint32_t id, key, source;
    float matrix[16], velocity[4];
};
struct Rockets { Rocket items[4]; };
uint8_t launchRocket(Rocket r);
bool readRockets(Rockets& out);
struct Fight {
    Intent aim[EnemyCount];
    Death dead[24];
    Volley shots[VolleyCount];
    // Reuse the old 40-byte target hint block. Older clients ignored it.
    TeamHits impacts[4];
    uint32_t hitMask, hitVersion;
    bool covers(unsigned seat,uint32_t life) const {
        return seat>=1 && seat<=4 && life && hitVersion==0x48495431 &&
               (hitMask&(1u<<(seat-1))) && impacts[seat-1].life==life;
    }
};
bool priorTrigger(const Blast& blast);
void reportBlast(Blast b);
void enemyVictims(unsigned mask,const TeamHits (&hits)[4]);
uint32_t enemyShot(uint32_t key,unsigned target=0,const float* aim=nullptr);
void checkLiving(uint32_t (&keys)[EnemyCount]);
void reportDeath(Death d);
void publishIntent(unsigned index, Intent intent);
bool readFight(Fight& fight);
struct Enemy {
    uint32_t key;
    float feet[3], health;
};
struct AllyShot { uint32_t id; float target[3]; };
struct Follower { Enemy actor; Motion motion; Skeleton bones; AllyShot shots[6]; };
void sendFollower(unsigned index,const Follower& state);
bool receiveFollower(uint32_t key,Follower& state);
constexpr unsigned RoundCount=12; // SPAS-12 fires nine pellets in one frame.
struct Progress {
    uint32_t level, attempt, count;
    uint32_t actionHash, collected[8];
    struct Goal { uint8_t state, step; } goals[128];
};
void reportMissionFailure();
bool hostFailed();
enum class Retry : unsigned { None=0, Restart=2, Continue=4, Lobby=6 };
bool quitTransition();
void confirmRetry(Retry choice);
Retry hostRetry(bool consume=true);
Retry pendingRetry();
bool exchangeProgress(const Progress& local,Progress& remote);
inline constexpr uint32_t CreditsRoll=0x43524454;
inline constexpr unsigned resultsBriefing(unsigned index) {
    return index+1<sizeof(missionMaps)/sizeof(missionMaps[0]) ? index+1 : index;
}
bool skipFilm(uint32_t film,bool pressed);
// Mission-scoped flags in the unused middle byte of CampaignPacket::returning.
enum DockScene : unsigned { DockRequest=1u<<16, DockReady=1u<<17, DockStart=1u<<18,
                            DockSkip=1u<<19, DockDone=1u<<20 };
unsigned dockScene(unsigned local=0);
struct Combat {
    // Share the old 32-bit armed field without moving weapon or health.
    uint16_t armed, heavyHitSerial;
    uint32_t weapon;
    float health;
    Round rounds[RoundCount];
    Enemy enemies[EnemyCount];
    uint32_t consumed[12];
};
void consume(uint32_t key);
void resetPickups();
bool collected(uint32_t key);
constexpr uint16_t SuppressorAttached=2; // bit 1 of Combat::armed
void equipment(uint32_t weapon, float health, uint16_t heavyHitSerial, bool suppressed=false);
void fire(Round shot);
void publishEnemy(unsigned index, Enemy enemy);
bool readCombat(Combat &out,int source=0);
// USA HUD 0x138660 reads the squared health ratio from 0x15BB0.
// Keep the network value linear because healing also consumes it.
inline constexpr unsigned HealthSegments=22;
inline unsigned healthSegments(float hp) {
    if(!(hp>0 && hp<=1)) return 0;
    float fill=hp*hp*HealthSegments;
    auto whole=static_cast<unsigned>(fill);
    return whole+(fill>whole);
}
inline bool criticalHealth(unsigned segments) {
    return segments>0 && segments<=HealthSegments*.19f; // 0x138726
}
struct Marker {
    float x, y;
    bool visible, firing;
    unsigned packs,metres;
    float vitality;
};
bool enabled();
enum class Route { Lan, Server };
// The native campaign, save slots and briefing only support indices 0..3.
constexpr unsigned AgainstAllOdds=4;
constexpr unsigned nativeSkill(unsigned skill){return skill==AgainstAllOdds?3:skill;}
unsigned difficulty();
void changeDifficulty(int step);
bool againstAllOdds();

constexpr float BlackOpsHealth=750.f;
constexpr float OddsHealth=BlackOpsHealth/2;
constexpr uint8_t oddsPackMask(uint8_t flags) {
    return uint8_t((flags&~4u)|((flags&2u)<<1));
}
unsigned playerLimit();
const char* lanHostError();
bool begin(bool host, uint32_t address, uint32_t room, int guest = 2, Route route = Route::Lan, unsigned skill=1, unsigned seats=4);
int seat();
unsigned streamingArea(unsigned resident,unsigned stream=0);
int enemyOwner();
bool controlsEnemies();
bool sameArea(unsigned seat);
// Try the assigned lane first, backing away from walls in 25 cm steps.
template<class Probe> bool openingSpot(Probe clear) {
    for(float angle : {0.f,.785398f,-.785398f,2.356194f,-2.356194f,3.141593f,1.570796f,-1.570796f})
        for(int step=6;step>=2;--step)
            if(clear(step/6.f,angle)) return true;
    return false;
}
bool offset(int slot, const float *forward, float &x, float &z);
void leave();
bool useAlly();
void useAlly(bool on);
bool remotePose(Pose &pose, int model);
bool soldierPose(Pose& pose,float* velocity=nullptr);
struct Lobby {
    bool hosting, connected;
    uint32_t room;
    int slot, count;
    unsigned offlineSeconds, probes;
};
Lobby poll();
void retryHost();
enum class StartState { Waiting, Ready, Starting, Launch, Join, Rejoin, ReturnLobby, ResumeBriefing };
struct JoinTarget { uint32_t mission,attempt,level; bool late=false; };
JoinTarget pendingJoin();
unsigned joinArea(int seat);
bool prepareMissionLoad();
unsigned resolveJoinAttempt(unsigned mission,unsigned level);
void finishJoin();
uint32_t peerSession(int seat);
StartState nextLobby(bool open,bool start,unsigned map,bool initial,bool back=false);
StartState titleLobby(bool open,bool start);
void soldierActive();
void ammo(uint32_t before, uint32_t after);
void animation(uint32_t hash, bool firing, uint32_t family = 0, bool reload = false);
void update(const Pose &local, const float *view, const float *projection);
const char *status(Marker (&marker)[4]);
} // namespace coop
