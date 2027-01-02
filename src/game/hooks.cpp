#include <unordered_set>
#include <chrono>
#include <bit>
#include <DirectXMath.h>
// Hooks for default.xbe
#include <algorithm>
#include <unordered_map>
#include <cstdio>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <thread>

#include "app/app.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "core/input.h"
#include "common/menu.h"
#include "game/gun.h"
#include "game/layout.h"
#include "game/coop.h"
#include "game/versus.h"
#include "sound/peer.h"
#include "common/online.h"
#include <atomic>
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include "xdk/layout.h"

using namespace kernel;
using namespace layout;

namespace d3d {
void ViewScale(float xy);
void NearDepth(float plane);
}

namespace {

constexpr uint32_t kDevice = SYM(D3D_Device);
constexpr uint32_t kInitDefaultState = 0x271710;

void WriteFloat(uint32_t va, float f) { std::memcpy(HostPtr(va), &f, 4); }

// what the library's vertical blank interrupt does that the game sees: count, event, callback
void VerticalBlank(X86Context& ctx) {
    uint32_t info = mem::AllocSystem(12);
    auto next = std::chrono::steady_clock::now();
    for (;;) {
        // the film decoder paces on the count: it stands still through a focus pause
        while (game::g_focus_paused) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            next = std::chrono::steady_clock::now();
        }
        next += std::chrono::microseconds(16667);
        std::this_thread::sleep_until(next);
        uint32_t count = R32(kDevice + XDK_CDevice_VBlankCount) + 1;
        W32(kDevice + XDK_CDevice_VBlankCount, count);
        ObjectRef event = FromPointer(kDevice + XDK_CDevice_VBlankEvent);
        SetEvent(*event);
        if (uint32_t callback = R32(kDevice + XDK_CDevice_VBlankCallback)) {
            W32(info, count);
            W32(info + 4, R32(kDevice + XDK_CDevice_SwapCount));
            W32(info + 8, 0);
            CallGuest(ctx, callback, {info});
        }
        // the game clears the event itself before each wait, which the host object does not see
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ResetEvent(*event);
    }
}

}  // namespace

// the viewport as D3DDevice_SetViewport stores it, for the game's own readers
void StoreViewport(X86Context&, uint8_t*) {
    std::lock_guard<std::recursive_mutex> lock(d3d::Lock());
    const gpu::Viewport& v = d3d::State().viewport;
    uint32_t p = kDevice + XDK_CDevice_Viewport;
    W32(p, v.x);
    W32(p + 4, v.y);
    W32(p + 8, v.w);
    W32(p + 12, v.h);
    WriteFloat(p + 16, v.min_z);
    WriteFloat(p + 20, v.max_z);
}

// D3DDevice_GetViewportOffsetAndScale
X86_EXTERN_FUNC(__imp__sub_0026E9C0);
X86_FUNC(sub_0026E9C0) {
    StoreViewport(ctx, base);
    __imp__sub_0026E9C0(ctx, base);
}

// device fields the library's init sets and the game or its inlined library code reads, then the default states
void AfterCreateDevice(X86Context& ctx, uint8_t* base) {
    if (ctx.eax) return;
    W32(kDevice + XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
    W32(kDevice + XDK_CDevice_AutoDepth, R32(kDevice + XDK_CDevice_Depth));
    WriteFloat(kDevice + XDK_CDevice_BackBufferScale, 1.0f);
    WriteFloat(kDevice + XDK_CDevice_BackBufferScale + 4, 1.0f);
    W32(kDevice + XDK_CDevice_DisplayFlags, 0x400000 | (app::Widescreen() ? 0x10000 : 0));  // 60 Hz, widescreen
    W32(kDevice + XDK_CDevice_VBlankEvent, 0x00040000);  // notification event
    W32(kDevice + XDK_CDevice_VBlankEvent + 4, 1);
    StoreViewport(ctx, base);
    uint32_t ecx = ctx.ecx;
    uint32_t edx = ctx.edx;
    CallGuest(ctx, kInitDefaultState, {});
    ctx.eax = 0;
    ctx.ecx = ecx;
    ctx.edx = edx;
    static bool started = false;
    if (!started) StartHostThread("vertical blank", VerticalBlank);
    started = true;
}

// player
constexpr uint32_t kPlayerForward = 0xF0;
constexpr uint32_t kPlayerEye = 0x100;
constexpr float kHalf = 3.14159265f / 360.0f;
constexpr uint32_t kGameFov = 70;  // the view's and the viewmodel's

// tangent of a setting's half angle over that of the game's
static float Widen(uint32_t degrees) {
    return std::tan(std::clamp(degrees, 45u, 140u) * kHalf) / std::tan(kGameFov * kHalf);
}

static float g_gun = 1.0f;  // the gun's picture over the view's
static float g_view_fov = 0;  // the degrees FieldOfView left
static float g_game_fov = 0;  // the game's own in their place

// The view of play, 70 over the zoom: the setting from the hip, the game's own once the aim is in.
// ecx the weapon, xmm0 its zoom. Scripted cameras write theirs after this
void FieldOfView(X86Context& ctx, uint8_t*) {
    uint32_t data = R32(ctx.ecx + kWeaponData);
    float aim = data ? G<float>(data + kDataAimZoom) : 1;
    float zoom = ctx.xmm[0].f[0];
    float hip = aim > 1 ? std::clamp((aim - zoom) / (aim - 1), 0.0f, 1.0f) : 1.0f;
    float view = 1 + (Widen(game::Opt().fov) - 1) * hip;
    g_gun = view / (1 + (Widen(game::Opt().viewmodel_fov) - 1) * hip);
    float& fov = ctx.xmm[1].f[0];
    g_game_fov = fov;
    if (view != 1) fov = std::atan(std::tan(fov * kHalf) * view) / kHalf;
    g_view_fov = fov;
}

// camera
constexpr uint32_t kCameraFov = 0x750;
constexpr uint32_t kCameraTangent = 0x16A0;  // of the half angle

// the game's own tangent over the view's, for a view with FieldOfView's degrees
static float GameViewShare(float fov) {
    if (fov != g_view_fov) return 1;
    return std::tan(g_game_fov * kHalf) / std::tan(g_view_fov * kHalf);
}

// LOD, draw distance and particle count compares scale with the camera's tangent (ebx camera): they keep the
// game's own view, a wider one drops models and effects in front of the player
static coop::Pose deathPose{},failurePose{};
// The failure menu clears the spectator seat so it owns input. Retain
// the third-person camera separately until retry or leaving the mission.
static uint32_t failureWorld{};
static bool FailureView(){
    return failureWorld && coop::endScreen() && coop::enabled() && R32(kWorld)==failureWorld;
}
static float orbitListener[3]{};
static bool waitingForTerrain=false;
static const bool orbitTest=std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_ORBIT");
static uint32_t pausedPlayer{};
static void HoldPausePosition();
void LodTangent(X86Context& ctx, uint8_t*) {
    if(coop::enabled() && coop::pausePage()) {
        HoldPausePosition();
        if(pausedPlayer) std::memcpy(HostPtr(ctx.ebx+0x770),HostPtr(pausedPlayer+0x100),12);
    }
    coop::Pose peer{};
    bool failure=FailureView();
    bool own=failure || coop::selfOrbit();
    if(own) peer=failure?failurePose:deathPose;
    if((failure || (coop::spectating() && !waitingForTerrain)) && R32(kWorld) &&
       (own || coop::nextLiving(coop::watching()-1,peer))) {
        auto player=R32(kWorld)+kWorldPlayer;
        // Cast from shoulder height against scenery. Keep the camera
        // on the player's side of a wall as the view rotates.
        static auto ray=mem::AllocSystem(128,16);
        std::memset(HostPtr(ray),0,128);
        float radius=2.9f;
        for(unsigned i=0;i<3;i++) {
            auto origin=peer.eye[i]-(i==1?(own?.88f:.24f):0);
            G<float>(ray+i*4)=origin;
            G<float>(ray+16+i*4)=origin-radius*G<float>(player+0xf0+i*4);
        }
        X86Context call=ctx;
        call.eax=ray; call.ecx=ray+16;
        if(CallGuest(call,0x1daff0,{R32(kWorld),1,0,0,ray+32})&255) {
            float d=0;
            for(unsigned i=0;i<3;i++) {
                float v=G<float>(ray+32+i*4)-G<float>(ray+i*4);
                d+=v*v;
            }
            radius=std::clamp(std::sqrt(d)-.15f,.25f,radius);
        }
        for(unsigned i=0;i<3;i++)
            G<float>(ctx.ebx+0x770+i*4)=G<float>(ray+i*4)-radius*G<float>(player+0xf0+i*4);
        std::memcpy(orbitListener,HostPtr(ctx.ebx+0x770),sizeof orbitListener);
        if(orbitTest) {
            static auto trace=std::fopen("orbit.txt","w");
            if(trace) {
                std::fprintf(trace,"%d",own?coop::seat():coop::watching());
                for(auto at:{ray,player+0xf0,ctx.ebx+0x770})
                    for(unsigned i=0;i<3;i++) std::fprintf(trace," %.6f",G<float>(at+i*4));
                std::fprintf(trace," %.6f\n",radius);
                std::fflush(trace);
            }
        }
    }
    G<float>(ctx.ebx + kCameraTangent) *= GameViewShare(G<float>(ctx.ebx + kCameraFov));
}

constexpr float kNearPlane = 0.08f;  // every camera's, set once at renderer init

// The list of the first person models, gun, arms and muzzle mesh: drawn at the viewmodel setting.
// Wider than the game's 70, raised to the eye or carried in a sprint it shows parts nearer than the near plane, which
// are kept
X86_EXTERN_FUNC(__imp__sub_00176F60);
X86_FUNC(sub_00176F60) {
    bool list = ctx.esi == R32(kDisplay) + kDisplayDrawLists + kGunDrawList * kDrawListSize;
    if(list && (coop::spectating() || FailureView())) {ctx.esp+=4;return;}
    bool scale = list && g_gun != 1;
    bool moved = sights::Raised() > 0 || sprint::Carrying();
    bool keep_near = list && (game::Opt().viewmodel_fov > kGameFov || moved);
    if (scale) d3d::ViewScale(g_gun);
    if (keep_near) d3d::NearDepth(kNearPlane);
    __imp__sub_00176F60(ctx, base);
    if (scale) d3d::ViewScale(1);
    if (keep_near) d3d::NearDepth(0);
}

// What sits on the gun follows its picture: across the player's view a point or an axis grows by the same share,
// its depth stays
static void OnGun(uint32_t at, bool point) {
    float* v = &G<float>(at);
    const float* forward = &G<float>(Player() + kPlayerForward);
    const float* eye = &G<float>(Player() + kPlayerEye);
    float d[3];
    float depth = 0;
    for (int i = 0; i < 3; i++) {
        d[i] = v[i] - (point ? eye[i] : 0);
        depth += d[i] * forward[i];
    }
    for (int i = 0; i < 3; i++) v[i] += (g_gun - 1) * (d[i] - forward[i] * depth);
}

constexpr uint32_t kMatrixPosition = 48;  // the last of a matrix's four rows

// A locator's matrix moved onto the gun's picture, as a copy: the game's own stays where bullets start
static unsigned ActorSeat(uint32_t actor);
// Weapon IDs are zero-based, unlike the test wheel.
// Wheel slot 9 (weapon 8) has a baked-in suppressor on the third-person model.
static constexpr float nativeCanBase=.14287f, nativeCanLength=.37701f-nativeCanBase;
static constexpr float connectorLength=.035f;
static float PeerMuzzleOffset(unsigned id) {
    switch(id){
        case 8: return connectorLength-nativeCanLength;
        case 11: return .30f;
        case 15: return .15f;
        case 16: return .25f;
        default: return 0.f;
    }
}
static void AdvancePeerMuzzle(uint32_t matrix,const float* aim,float distance) {
    for(int j=0;j<3;j++) G<float>(matrix+48+4*j)+=distance*aim[j];
}
static uint32_t Follow(uint32_t matrix, uint32_t owner, bool axes) {
    if(!axes && matrix && matrix!=0x5655C0 && owner && owner!=Player() && coop::useAlly()){
        auto seat=ActorSeat(owner);
        auto gun=seat?R32(owner+0x29c):0;
        coop::Pose p{};
        float velocity[3]{};
        float distance=gun?PeerMuzzleOffset(G<uint8_t>(gun)):0.f;
        if(distance && coop::seatPose(seat,p,velocity)){
            static auto shifted=mem::AllocSystem(64,16);
            if(!shifted) return matrix;
            std::memcpy(HostPtr(shifted),HostPtr(matrix),64);
            AdvancePeerMuzzle(shifted,p.aim,distance);
            return shifted;
        }
    }
    if (g_gun == 1 || matrix == 0x5655C0 || owner != Player()) return matrix;
    static uint32_t copy = mem::AllocSystem(64, 16);
    std::memcpy(HostPtr(copy), HostPtr(matrix), 64);
    for (uint32_t row = axes ? 0 : kMatrixPosition; row < 64; row += 16) OnGun(copy + row, row == kMatrixPosition);
    return copy;
}

constexpr uint32_t kEffectOwner = 0x44;

// the muzzle flash sprite, drawn with the matrix
void FlashSprite(X86Context& ctx, uint8_t*) { ctx.eax = Follow(ctx.eax, Player(), true); }
// effects that follow a locator of their owner (edi)
void GunEffect(X86Context& ctx, uint8_t*) { ctx.eax = Follow(ctx.eax, ctx.edi, false); }
// effects that start at one
void GunEffectStart(X86Context& ctx, uint8_t*) { ctx.edx = Follow(ctx.edx, R32(ctx.ebx + kEffectOwner), false); }

constexpr uint32_t kShellOwner = 8;  // ebp offset

// eax where the gun throws out a shell, in the player's view: the game leaves out how the gun is held
void ShellStart(X86Context& ctx, uint8_t*) {
    if (ctx.eax == 0x5655C0 || R32(ctx.ebp + kShellOwner) != Player()) return;
    static uint32_t copy = mem::AllocSystem(64, 16);
    float* m = &G<float>(copy);
    std::memcpy(m, HostPtr(ctx.eax), 64);
    if (sights::Raised() > 0) sights::RaiseMatrix(m);
    m[12] *= g_gun;
    m[13] *= g_gun;
    ctx.eax = copy;
}

// bullet and its shot
constexpr uint32_t kBulletShot = 0x70;
constexpr uint32_t kShotWeapon = 4;

// esi a bullet that missed, eax where its tracer starts
void TracerStart(X86Context& ctx, uint8_t*) {
    uint32_t shot = R32(ctx.esi + kBulletShot);
    uint32_t weapon = shot ? R32(shot + kShotWeapon) : 0;
    if (!weapon || R32(weapon + kWeaponOwner) != Player()) return;
    static uint32_t copy = mem::AllocSystem(16, 16);
    std::memcpy(HostPtr(copy), HostPtr(ctx.eax), 16);
    ctx.eax = copy;
    if (sights::Raised() > 0) sights::RaisePoint(&G<float>(copy));
    OnGun(copy, true);
}

constexpr uint32_t kFromTracerA = 0x1DBAAB;  // return addresses of the two tracers
constexpr uint32_t kFromTracerB = 0x1DC4D4;

// The player's muzzle matrix: moved for the two tracers that start from it. All else, bullets too, gets the one at
// the hip
X86_EXTERN_FUNC(__imp__sub_001D2860);
X86_FUNC(sub_001D2860) {
    uint32_t from = R32(ctx.esp);
    uint32_t out = R32(ctx.esp + 4);
    bool tracer = from == kFromTracerA || from == kFromTracerB;
    bool hip = !tracer && ctx.ecx == Player() && sights::Raised() > 0;
    if (hip) sights::SwapGun();
    __imp__sub_001D2860(ctx, base);
    if (hip) sights::SwapGun();
    if (g_gun != 1 && tracer) OnGun(out + kMatrixPosition, true);
}

constexpr uint32_t kFrameCount = 0x2F4368;
constexpr uint32_t kPlayerFireRequest = 0x32C;
constexpr uint32_t kWeaponState = 0xD8;
X86_EXTERN_FUNC(__imp__sub_001EEFD0);
X86_EXTERN_FUNC(coop_sub_001EEFD0);
void CoopWeaponTick(X86Context& ctx,uint8_t* base,uint32_t weapon) {
    // The primary firing path decrements both counters at 0x1EFBBB and 0x1EFBC5.
    uint32_t ammo = coop::enabled() && R32(weapon + kWeaponOwner) == Player() ? R32(weapon + 0xF4) : 0;
    uint32_t before = ammo ? G<uint16_t>(ammo + 0x18) : 0;
    // Gun 17 consumes secondary ammo at 1EFEED, independently of its rifle clip.
    const auto launcher=ammo && G<uint8_t>(weapon)==16 ? R32(weapon+0xf8) : 0u;
    const auto grenades=launcher ? R32(launcher+0x14) : 0u;
    if(ammo && coop::friendlyFire()) coop_sub_001EEFD0(ctx, base);
    else __imp__sub_001EEFD0(ctx, base);
    if (ammo && ammo == R32(weapon + 0xF4)) {
        auto after=G<uint16_t>(ammo+0x18);
        coop::ammo(before,after);
        // The grenade launcher bypasses bullet and RPG creation. Its blast
        // is already replicated, so send only a launch cue on consumption.
        const bool underbarrel=launcher && launcher==R32(weapon+0xf8) && grenades &&
            R32(launcher+0x14)==grenades-1;
        if(underbarrel || (G<uint8_t>(weapon)==7 && before==1 && !after)){
            coop::Round cue{};
            cue.weapon=7;
            coop::fire(cue);
        }
    }
}

constexpr uint32_t kAnimOwner = 0;
constexpr uint32_t kAnimName = 0x5C;
static uint32_t netActor, netBrain, netSerial;
static bool standalonePeer;
static uint32_t stageAllyTemplate;
struct ExtraPeer {
    uint32_t actor,brain,serial;
    bool live() const {
        return actor && brain && !R32(actor+0x384) && R32(actor+0x374)==serial && R32(actor+0x324)==brain;
    }
};
static bool PrimaryLive() { return ExtraPeer{netActor,netBrain,netSerial}.live(); }
static ExtraPeer extras[4]{};
static int extraSeat(uint32_t actor) {
    for(int i=1;i<4;i++) if(extras[i].actor==actor && extras[i].live()) return i+1;
    return 0;
}
static unsigned ActorSeat(uint32_t actor) {
    if(!actor) return 0;
    if(actor==Player()) return coop::seat();
    if(actor==netActor && PrimaryLive())
        return coop::seat()==1?2:1;
    return extraSeat(actor);
}
static uint32_t SeatActor(unsigned seat) {
    if(seat<1 || seat>4) return 0;
    if(seat==unsigned(coop::seat())) return Player();
    if(ActorSeat(netActor)==seat) return netActor;
    auto& peer=extras[seat-1];
    return peer.live()?peer.actor:0;
}
// The SDK includes writable module data in its Windows minidump. Keep the
// last events there without installing another exception filter or doing IO.
// Only fixed gameplay fields belong here, never chat, names or endpoints.
static void Flight(const char* fmt,...) {
    static char history[256][192]{};
    static std::atomic_flag busy=ATOMIC_FLAG_INIT;
    if(busy.test_and_set(std::memory_order_acquire)) return;
    static unsigned cursor=0;
    const unsigned n=cursor++;
    auto& row=history[n%256];
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    int prefix=std::snprintf(row,sizeof row,"BLKTRACE1 %u %lld ",n,(long long)ms);
    if(prefix<0 || prefix>=int(sizeof row)-1) {busy.clear(std::memory_order_release);return;}
    va_list args;
    va_start(args,fmt);
    int len=std::vsnprintf(row+prefix,sizeof row-prefix-1,fmt,args);
    va_end(args);
    if(len>=0 && len<int(sizeof row)-prefix-1) row[prefix+len]='\n';
    busy.clear(std::memory_order_release);
}
static void FlightBlast(const char* action,const coop::Blast& b) {
    Flight("%s kind=%u source=%u tag=%u xyz=%.2f,%.2f,%.2f damage=%.1f radius=%.1f",
        action,b.kind,unsigned(b.source),unsigned(b.rocketTag),b.pos[0],b.pos[1],b.pos[2],b.damage,b.radius);
}
static bool combatTrace = std::getenv("BLACK_COMBAT_TRACE") != nullptr;
static void combatLog(const char* fmt, ...) {
    if(!combatTrace) return;
    static const char* log=std::getenv("BLACK_TEST_PAD")?std::getenv("BLACK_TEST_COMBAT_LOG"):nullptr;
    FILE* file=std::fopen(log?log:"combat.log","a");
    if(!file) return;
    va_list args;
    va_start(args,fmt);
    std::vfprintf(file,fmt,args);
    va_end(args);
    std::fclose(file);
}
// The USA campaign uses these two guest data constants exclusively for
// Hard/Black Ops player health. Keep spawn, checkpoint, healing and HUD
// math in sync without rewriting damage from individual weapons.
namespace game {
void SetOddsHealth(bool active) {
    static bool applied=false;
    if(active==applied) return;
    float cap=active?coop::OddsHealth:coop::BlackOpsHealth;
    WriteFloat(0x2888a0,cap);
    WriteFloat(0x295e44,1.f/cap);
    applied=active;
}
}
// The same native flag selects guns[_s].bin (including the third-person
// attachments), first-person weapons, reserve refill and the HUD. Override
// it only at mission load, without changing profile completion records.
void CoopWeaponBank(X86Context& ctx, uint8_t*) {
    if(!coop::enabled() || G<uint8_t>(ctx.ebp+0x5aec)>=50) return;
    auto& silver=G<uint8_t>(ctx.ebp+0x5cb0);
    combatLog("weapon bank map %u profile %u squad %u\n",
              G<uint8_t>(ctx.ebp+0x5aec),silver,unsigned(coop::silverWeapons()));
    silver=coop::silverWeapons();
    // Hard and BLACK OPS share weapon pickup masks (1E2508). The next
    // byte independently forces the bonus starter in 1B7800 and 1DEC70.
    // Keep the mission loadout even when the host chooses silver skins.
    if(coop::againstAllOdds()) G<uint8_t>(ctx.ebp+0x5cb1)=0;
}
struct MissionEnemy {
    uint32_t actor, serial, key;
    bool killed=false;
    unsigned attacker=0;
    float guestDamage=0;
    float appliedDamage[4]{};

    bool seesGuest=false;
    std::chrono::steady_clock::time_point lastSight{};
    uint32_t rocketTarget=0;
    std::chrono::steady_clock::time_point rocketSince{},rocketSeen{},lastRocket{};
    uint32_t spawn=0,wave=0,node=0,spawnHigh=0;
    coop::MissingEnemy absent{};
};
static MissionEnemy mission[coop::EnemyCount]{};
// Suppress only the single-target action that closes the passage.
// The trigger still fires its encounter, objective and streaming outputs.
static bool KeepEntranceOpen(uint32_t node) {
    if(!node || !R32(kWorld)) return false;
    auto data=R32(node+0x20);
    if(!data || G<uint8_t>(data+4)!=1) return false;
    auto low=R32(node+8),high=R32(node+12);
    auto mode=G<uint8_t>(data+8);
    switch(G<uint8_t>(R32(kWorld)+0x5aec)) {
    case 4: // Asylum units 5 and 7, enable solid barrier
        return mode==2 && ((low==0xa4c7d172 && high==0x72ae4507) ||
                           (low==0x8d0fd73b && high==0x72ae4509));
    case 8: // Gulag unit 6, lower the two circular blast doors
        return mode==3 && high==0x72ae56ea && (low==0x3bebb167 || low==0x3bebb168);
    default: return false;
    }
}
static void RecordBarrierAction(uint32_t node);
X86_EXTERN_FUNC(__imp__sub_001B4CC0);
X86_FUNC(sub_001B4CC0){
    if(coop::useAlly() && KeepEntranceOpen(ctx.ecx)){
        combatLog("keep entrance open %x\n",R32(ctx.ecx+8));
        ctx.esp+=8;
        return;
    }
    auto node=ctx.ecx;
    __imp__sub_001B4CC0(ctx,base);
    if(coop::useAlly() && coop::seat()==1 && node) RecordBarrierAction(node);
}
// Freeze the first matching snapshot. Native catch-up can span several
// frames after finishJoin(), but subsequent squad progress must stay visible.
static coop::Progress joinGoals{};
static constexpr bool HistoricalGoal(coop::Progress::Goal initial,unsigned state,unsigned step){
    // The progress banner is queued BEFORE the engine increments the step.
    return state==1 ? initial.state>=1 :
           state==2 ? initial.state==3 || (initial.state==2 && step<initial.step) :
           state==3 && initial.state==3;
}
static_assert(HistoricalGoal({2,3},1,0) && HistoricalGoal({2,3},2,2));
static_assert(!HistoricalGoal({2,3},2,3) && !HistoricalGoal({2,3},3,3));
static_assert(HistoricalGoal({3,1},3,1) && !HistoricalGoal({},1,0));
static bool SkipJoinNotice(X86Context& ctx){
    if(!coop::enabled() || coop::seat()<2 || !R32(kWorld)) return false;
    auto table=R32(R32(kWorld)+0x930);
    auto offset=ctx.esi-table;
    if(!table || offset%12 || offset/12>=R32(R32(kWorld)+0x934)) return false;
    auto i=offset/12;
    if(joinGoals.count){
        if(i>=joinGoals.count || !HistoricalGoal(joinGoals.goals[i],R32(ctx.esi+8),R32(ctx.esi+4))) return false;
    }else if(!coop::pendingJoin().late) return false;
    combatLog("late join suppressed objective %u state %u\n",i,R32(ctx.esi+8));
    ctx.esp+=8;
    return true;
}
// Only intercept the three HUD queues, leaving scripts and stats intact.
X86_EXTERN_FUNC(__imp__sub_0012C130);
X86_FUNC(sub_0012C130) {
    if(!SkipJoinNotice(ctx)) __imp__sub_0012C130(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_0012C1D0);
X86_FUNC(sub_0012C1D0) {
    if(!SkipJoinNotice(ctx)) __imp__sub_0012C1D0(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_0012C250);
X86_FUNC(sub_0012C250) {
    if(!SkipJoinNotice(ctx)) __imp__sub_0012C250(ctx,base);
}
// Objective script actions are keyed by their local script IDs. Only the
// bitset is shared, never pointers or callback arguments from another game.
struct CollectAction { uint32_t node,goal; };
static CollectAction actions[256];
static unsigned actionCount;
static uint32_t actionHash, collected[8];
// 1B4CC0 dispatches prop actions. Mode 2 initially hides its targets,
// mode 4 protects them from damage. Do not replay detonation or pickup.
static std::vector<uint32_t> barrierNodes;
static std::unordered_set<uint64_t> publishedActions;
// A same-map replay can reuse the world and skip 1C2420 entirely.
// Consume the replay at the first new script table, before any old
// completed goals or destruction can be merged back into the new run.
static void ResetCoopAttempt();
static int replayMap=-1;
void coop::armReplay(unsigned map) { replayMap=int(map); }
X86_EXTERN_FUNC(__imp__sub_001BA840);
X86_FUNC(sub_001BA840) {
    auto manager=R32(ctx.esp+4),list=R32(ctx.esp+8),count=R32(ctx.esp+12);
    if(replayMap>=0 && coop::enabled() && R32(kWorld) && G<uint8_t>(R32(kWorld)+0x5aec)==replayMap)
        ResetCoopAttempt();
    __imp__sub_001BA840(ctx,base);
    actionCount=0;
    barrierNodes.clear();
    publishedActions.clear();
    if(!coop::enabled()) return;
    actionHash=2166136261u;
    std::memset(collected,0,sizeof(collected));
    auto w=R32(kWorld);
    // The objective scratch list omits prop nodes. The native allocator
    // at 1D8201 stores those in the script manager's +1C array.
    if(w && manager){
        auto props=R32(manager+0x1c),n=R32(manager+0x5c);
        if(props && n<=65536) for(unsigned j=0;j<n;j++){
            auto node=R32(props+4*j);
            if(node && R32(node)==0x28ef58) barrierNodes.push_back(node);
        }
        if(combatTrace) combatLog("barrier nodes %zu of %u\n",barrierNodes.size(),n);
    }
    if(!w || !list || count>65536) return;
    for(unsigned j=0;j<count && actionCount<256;j++) {
        auto node=R32(list+4*j);
        if(!node || R32(node)!=0x28eb2c) continue;
        auto data=R32(node+0x20);
        if(!data || G<uint8_t>(data+12)!=1) continue;
        for(unsigned i=0;i<R32(w+0x934);i++) {
            auto def=R32(R32(w+0x930)+12*i);
            if(R32(def)!=R32(data) || R32(def+4)!=R32(data+4) || !(G<uint8_t>(def+0x15)&0x3e)) continue;
            // A single repeatable script can count many destructions.
            // Deduplicate only goals with one distinct action per item.
            unsigned matches=0;
            for(unsigned k=0;k<count;k++) {
                auto other=R32(list+4*k);
                if(!other || R32(other)!=0x28eb2c) continue;
                auto event=R32(other+0x20);
                if(event && G<uint8_t>(event+12)==1 && R32(event)==R32(def) &&
                   R32(event+4)==R32(def+4)) ++matches;
            }
            if(matches!=G<uint8_t>(def+0x14)) break;
            actions[actionCount++]={node,i};
            actionHash=(actionHash^R32(node+8))*16777619u;
            actionHash=(actionHash^R32(node+12)^i)*16777619u;
            combatLog("collect action %u goal %u\n",actionCount-1,i);
            break;
        }
    }
}
X86_EXTERN_FUNC(__imp__sub_001C2290);
X86_FUNC(sub_001C2290) {
    if(coop::enabled() && R32(kWorld)) for(unsigned j=0;j<actionCount;j++) if(actions[j].node==ctx.ecx) {
        auto& bits=collected[j/32];
        auto mask=1u<<(j%32);
        if(bits&mask) { ctx.esp+=8; return; }
        auto world=R32(kWorld);
        if(!R32(world+0x930) || actions[j].goal>=R32(world+0x934)) break;
        auto row=R32(world+0x930)+12*actions[j].goal;
        auto step=R32(row+4),state=R32(row+8);
        __imp__sub_001C2290(ctx,base);
        if(R32(row+4)!=step || R32(row+8)!=state) bits|=mask;
        return;
    }
    __imp__sub_001C2290(ctx,base);
}
static uint32_t attempt;
struct CampaignAlly {
    uint32_t actor,serial,key;
    coop::Follower frame;
    uint32_t lastShot;
    std::chrono::steady_clock::time_point fired[6];
};
static CampaignAlly allies[12]{};
static CampaignAlly* Ally(uint32_t actor) {
    if(actor) for(auto& a:allies)
        if(a.actor==actor && a.serial==R32(actor+0x374)) return &a;
    return nullptr;
}
static bool joinReady,joinTunnel,joinTown;
static unsigned townTarget;
static bool townNextActive;
static unsigned restoreUnit,advanceUnit,activateNeighbor;
// Asylum's entrance scripts retire the stairs as the door shuts. Keep
// both halves resident until the local player is well inside the arena.
static unsigned heldStairs;
// Keep scripted requests distinct from the two resident slots. A one-shot
// activation for 6 can arrive while the stair hold still has 4 and 5.
static unsigned asylumActivate,asylumAdvance;
static bool AsylumPassage(uint32_t world,unsigned target){
    if(!world || !coop::useAlly() || G<uint8_t>(world+0x5aec)!=4 ||
       coop::spectating() || coop::pendingJoin().mission || R32(world+0x5ae0)!=28) return false;
    auto current=R32(world+0x5af0),map=R32(world+0x5af4);
    return map && current>=4 && current<=7 && target>current && target<=current+2 &&
           target<=G<uint8_t>(map+0x11);
}
X86_EXTERN_FUNC(__imp__sub_001C7620);
X86_FUNC(sub_001C7620){
    auto world=R32(kWorld),target=ctx.ecx+1;
    // Only script calls. The spectator and recovery paths poll independently.
    auto caller=R32(ctx.esp);
    if((caller==0x1c8c00 || caller==0x1c9496) && ctx.esi==world && AsylumPassage(world,target)){
        auto slot=world+((target&1)?0x49d0:0x5250);
        if(R32(world+0x5ae8) || R32(world+0x5af0)+1!=target ||
           R32(slot)!=28 || R32(slot+4)!=target || R32(slot+8)!=target){
            asylumActivate=std::max(asylumActivate,target);
            combatLog("asylum queued activation %u\n",target);
            ctx.eax=(ctx.eax&~255u)|1; ctx.esp+=4;
            return;
        }
    }
    __imp__sub_001C7620(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001B73B0);
X86_FUNC(sub_001B73B0){
    auto world=R32(kWorld);
    if(world && ctx.ecx==world && coop::useAlly() && G<uint8_t>(world+0x5aec)==4 &&
       !coop::spectating() && !coop::pendingJoin().mission && !advanceUnit && !restoreUnit){
        auto current=R32(world+0x5af0);
        auto target=R32(ctx.esp+4);
        // There is no eighth unit to prefetch. Activate the last room
        // without retiring its stairs, including a queued script request.
        if(target==7 && AsylumPassage(world,target)){
            asylumActivate=7;
            ctx.esp+=8;
            return;
        }
        auto next=world+((target&1)?0x49d0:0x5250);
        if(AsylumPassage(world,target) && (target>current+1 || R32(world+0x5ae8) ||
           (current==5 && (R32(next)!=28 || R32(next+4)!=target ||
             R32(next+8)!=target || !G<uint8_t>(next+0x38))))){
            asylumAdvance=std::max(asylumAdvance,target);
            combatLog("asylum queued advance %u\n",target);
            ctx.esp+=8;
            return;
        }
        if(current==4 && target==5){
            if(!heldStairs) combatLog("asylum retaining stairs %u\n",current);
            heldStairs=current;
            ctx.esp+=8;
            return;
        }
    }
    __imp__sub_001B73B0(ctx,base);
}

static bool droppedBody[5]{};
static float townAnchor[3];
static int townSeat;
static unsigned RespawnUnit(uint32_t world,int seat,const coop::Pose& peer) {
    if(!world || R32(world+0x5ae0)!=28) return 0;
    auto state=coop::joinArea(seat);
    auto current=(state>>16)&255u;
    auto odd=state&255u;
    auto map=R32(world+0x5af4);
    if(((state>>8)&255u)==G<uint8_t>(world+0x5aec) && current && map && current<=G<uint8_t>(map+0x11) &&
       (current==odd || current+1==odd)) return current;
    if(G<uint8_t>(world+0x5aec)==5 && townSeat==seat && townTarget && std::hypot(peer.eye[0]-townAnchor[0],peer.eye[2]-townAnchor[2])<12.f)
        return townTarget;
    return 0;
}
static bool AcrossTreneskaTunnel(const float* eye) {
    return eye[0]<-252 && eye[2]<145 && eye[2]>-100;
}
static void SyncGoals(X86Context ctx) {
    auto world=R32(kWorld),game=R32(kGame);
    if(!world || !game || R32(game+0x21070)!=game+0x20f78) return;
    auto table=R32(world+0x930),n=R32(world+0x934);
    if(!table || !n || n>128) return;
    coop::Progress local{2166136261u,attempt,n},remote{};
    static uint32_t logged=0;
    for(unsigned i=0;i<n;i++) {
        auto row=table+i*12,def=R32(row);
        if(!def) return;
        for(unsigned j=0;j<2;j++) local.level=(local.level^R32(def+j*4))*16777619u;
        local.goals[i]={uint8_t(R32(row+8)),uint8_t(R32(row+4))};
        if(combatTrace && logged!=attempt)
            combatLog("goal %u id %x %x flags %x total %u state %u step %u\n",i,R32(def),R32(def+4),G<uint8_t>(def+0x15),G<uint8_t>(def+0x14),R32(row+8),R32(row+4));
    }
    // Observe native counters after local pickups and replayed squad actions.
    // Steps start at one. Completed goals keep their last step.
    static coop::Progress previous{};
    if(previous.level==local.level && previous.attempt==attempt && previous.count==n &&
       !coop::pendingJoin().mission) {
        for(unsigned i=0;i<n;i++) {
            auto def=R32(table+i*12);
            unsigned flags=G<uint8_t>(def+0x15), total=G<uint8_t>(def+0x14);
            if(!(flags&0x3c)) continue;
            auto done=[total](coop::Progress::Goal g) -> unsigned {
                return g.state==3?total:g.state==2 && g.step?g.step-1:0;
            };
            auto count=done(local.goals[i]);
            if(count>done(previous.goals[i]) && (i>=joinGoals.count || count>done(joinGoals.goals[i])))
                coop::collectibleProgress(flags,count,total);
        }
    }
    previous=local;
    local.actionHash=actionHash;
    std::memcpy(local.collected,collected,sizeof(collected));
    logged=attempt;
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_GOALS")) {
        static unsigned tick=0,prev=0;
        if(++tick%10==0) if(auto f=std::fopen("goal.txt","r")) {
            unsigned id=0,i=0;
            if(std::fscanf(f,"%u %u",&id,&i)==2 && id!=prev && i<n) {
                prev=id;
                auto call=ctx;
                for(unsigned j=0;j<actionCount;j++) if(actions[j].goal==i && !(collected[j/32]&(1u<<(j%32)))) {
                    call.ecx=actions[j].node;
                    CallGuest(call,0x1c2290,{0});
                    combatLog("fixture action %u goal %u\n",j,i);
                    std::fclose(f);
                    return;
                }
                call.eax=table+i*12;
                CallGuest(call,0x1ba580,{1});
                call=ctx;
                call.esi=table+i*12;
                call.eax=R32(R32(call.esi)+0x10);
                CallGuest(call,0x1ba430,{});
                combatLog("fixture goal %u state %u step %u\n",i,R32(table+i*12+8),R32(table+i*12+4));
            }
            std::fclose(f);
        }
    }
    if(coop::seat()>1 && !attempt) {
        attempt=coop::resolveJoinAttempt(G<uint8_t>(world+0x5aec)+1,local.level);
        if(!attempt) return;
        local.attempt=attempt;
    }
    if(!coop::exchangeProgress(local,remote)) return;
    auto target=coop::pendingJoin();
    if(target.mission && target.level==local.level && target.attempt==attempt){
        if(target.late && !joinGoals.count) joinGoals=remote;
        joinReady=true;
    }
    if(remote.actionHash==actionHash) for(unsigned j=0;j<actionCount;j++) {
        auto mask=1u<<(j%32);
        if((remote.collected[j/32]&mask) && !(collected[j/32]&mask)) {
            auto call=ctx;
            call.ecx=actions[j].node;
            if(R32(call.ecx)!=0x28eb2c) continue;
            CallGuest(call,0x1c2290,{0});
            combatLog("collect remote %u goal %u\n",j,actions[j].goal);
            if(collected[j/32]&mask) return;
        }
    }
    // The mission-ending goal can precede the secondary counters in the
    // asset. Its callback evaluates the result immediately. Drain pending
    // increments first, including multi-step catch-up after a late join.
    unsigned terminal=n;
    bool advanced=false;
    for(unsigned index=0;index<=n;index++) {
        if(index==n && (terminal==n || advanced)) break;
        auto i=index==n?terminal:index;
        auto a=local.goals[i],b=remote.goals[i];
        auto row=table+i*12,def=R32(row);
        auto total=G<uint8_t>(def+0x14);
        if(b.state>3 || b.state<a.state || a.state==3 || !b.state ||
           !total || total>127 || b.step>total+1) continue;
        if(index<n && b.state==3 && (G<uint8_t>(def+0x15)&1)) {
            if(terminal==n) terminal=i;
            continue;
        }
        auto call=ctx;
        if(!a.state) {
            call.eax=row;
            CallGuest(call,0x1ba580,{1});
            combatLog("goal activate %u\n",i);
        }
        if(b.state<2 || (b.state==2 && (b.step<=a.step || b.step>total))) continue;
        // Use the game's increment path for HUD, statistics and final objectives.
        // Multi-part counters start at one. Catch up by one event per frame.
        call=ctx;
        call.esi=row;
        call.eax=R32(def+0x10);
        CallGuest(call,0x1ba430,{});
        combatLog("goal advance %u state %u step %u\n",i,R32(row+8),R32(row+4));
        if(index==n) return;
        advanced|=R32(row+8)!=a.state || R32(row+4)!=a.step;
    }
}

static const bool authorityTest=combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_AUTHORITY");
static std::unordered_map<uint32_t,std::chrono::steady_clock::time_point> retryAt;
// A wave can reuse its spawn ID while the previous body is still registered.
static std::unordered_map<uint32_t,uint32_t> spawnCounts;
static std::unordered_set<uint64_t> instantiatedWaves;
static std::unordered_map<uint64_t,unsigned> appliedWaves;
static uint64_t WaveId(uint32_t spawn,uint32_t wave) {return uint64_t(spawn)<<32 | wave;}
static MissionEnemy* TrackedEnemy(uint32_t actor) {
    if(!actor || (actor==netActor && PrimaryLive())) return nullptr;
    for(auto& e:mission)
        if(e.actor==actor && e.key && e.serial==R32(actor+0x374)) return &e;
    return nullptr;
}
// Bypass the hint gate and direct scripted hint calls, leaving objectives intact.
X86_EXTERN_FUNC(__imp__sub_0012F650);
X86_FUNC(sub_0012F650) {
    if(coop::enabled()) {ctx.eax=0;ctx.esp+=12;return;}
    __imp__sub_0012F650(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_0012B3C0);
X86_FUNC(sub_0012B3C0) {
    if(coop::enabled()) {ctx.eax=0;ctx.esp+=12;return;}
    __imp__sub_0012B3C0(ctx,base);
}
using LifeClock=std::chrono::steady_clock;
static LifeClock::time_point downAt,clearSince;
static bool failedMission=false,localFallen=false;
static uint32_t dockCamera;
static bool dockMoved,dockFinished;
static LifeClock::time_point dockPoll;
static uint32_t soldierTemplate=0;
static void DropLocalSoldier(X86Context ctx);
static LifeClock::time_point retryBodyAt,bodyDeadline;

static uint32_t deathUnit;
static float fullHealth;
static bool ClearWorldPath(X86Context ctx,const float* from,const float* to) {
    static auto ray=mem::AllocSystem(160,16);
    if(!ray || !R32(kWorld)) return false;
    std::memset(HostPtr(ray),0,160);
    std::memcpy(HostPtr(ray),from,12);
    std::memcpy(HostPtr(ray+16),to,12);
    ctx.eax=ray;ctx.ecx=ray+16;
    return !(CallGuest(ctx,0x1daff0,{R32(kWorld),1,0,0,ray+32})&255);
}
static bool ClearForSpawn(X86Context ctx,const float* eye) {
    auto unsafe=[&](const float* feet) {
        return coop::blocksRespawn(feet,eye,[&](const float* from,const float* to) {
            return ClearWorldPath(ctx,from,to);
        });
    };
    for(auto& e:mission)
        if(!e.killed && TrackedEnemy(e.actor) && !R32(e.actor+0x384) &&
           G<float>(e.actor+0x2f0)>0 && unsafe(&G<float>(e.actor+0xa0))) return false;
    if(!coop::controlsEnemies()) {
        coop::Combat data{};
        if(!coop::readCombat(data,coop::enemyOwner())) return false;
        for(auto& e:data.enemies) if(e.key && e.health>0 && unsafe(e.feet)) return false;
    }
    return true;
}
// Block only the local gameplay controller. The front end and world
// continue ticking, even when they read the same physical controller.
// Neutral input alone leaves residual motion in the player transforms.
// Hold the same position vectors moved by respawn, without rewinding health,
// animation, other actors or the world clock.
static void HoldPausePosition() {
    static constexpr unsigned fields[]={0x20,0xa0,0x100,0x190,0x210,0x220,0x230};
    static float saved[std::size(fields)][3];
    auto world=R32(kWorld);
    if(!coop::pausePage() || !world || R32(world+0x5ae0)!=28 || failedMission ||
       localFallen || coop::spectating() || coop::endScreen()) {
        pausedPlayer=0;
        return;
    }
    auto p=Player();
    for(unsigned i=0;i<std::size(fields);++i) {
        auto pos=HostPtr(p+fields[i]);
        if(pausedPlayer!=p) std::memcpy(saved[i],pos,sizeof(saved[i]));
        else std::memcpy(pos,saved[i],sizeof(saved[i]));
    }
    // The actor retains world velocity independently of controller input.
    // Stop integration during the pause and prevent a lurch on Continue.
    std::memset(HostPtr(p+0x1b0),0,12);
    // Locomotion caches both requested and smoothed speed (4.5 running).
    auto controller=R32(p+0x324);
    if(controller==p+0x4f0) {
        W32(controller+0x20,0);
        W32(controller+0xf8,0);
        W32(controller+0x60,0);
        W32(controller+0x68,0);
    }
    pausedPlayer=p;
}
X86_EXTERN_FUNC(__imp__sub_001EC450);
X86_FUNC(sub_001EC450) {
    if(coop::enabled() && R32(kWorld) && ctx.ecx==R32(Player()+0x324) &&
       (failedMission || coop::endScreen() || coop::pausePage() || coop::typing() ||
        app::MenuOpen() || (localFallen && !coop::spectating()))) {
        HoldPausePosition();
        const auto controller=ctx.ecx;
        // Only chat runs the controller with a neutral pad. Menu input belongs to Flash.
        if(coop::typing() && !coop::pausePage() && !coop::endScreen() && !failedMission)
            __imp__sub_001EC450(ctx,base);
        else ctx.esp+=4;
        for(unsigned offset:{0xa0u,0xa4u,0xd0u,0xd4u,0xd8u,0xdcu,0xe0u,0xe4u})
            W32(controller+offset,0);
        for(unsigned offset:{0x40u,0x41u,0x42u,0x43u,0x44u,0x4bu})
            G<uint8_t>(controller+offset)=0;
        W32(Player()+kPlayerFireRequest,0);
        return;
    }
    __imp__sub_001EC450(ctx,base);
}
// Controller message 5 replaces the player's controller with the death controller.
X86_EXTERN_FUNC(__imp__sub_001D54C0);
X86_FUNC(sub_001D54C0) {
    coop::Pose peer{};
    if(coop::enabled() && R32(ctx.esp+4)==5 && R32(kWorld) && ctx.ecx==R32(Player()+0x324)) {
        if(failedMission || coop::endScreen()) { ctx.esp+=20; return; }
        if(!localFallen && !coop::pendingJoin().mission && !coop::joiningInOrbit()) DropLocalSoldier(ctx);
        int next=coop::nextLiving(coop::seat(),peer);
        // Keep the last player in the co-op death path long enough to send
        // Fallen. The host ends the mission once the entire team is down.
        if(!next && !coop::spectating() && localFallen) {
            for(int seat=1;seat<=4;seat++) {
                if(seat!=coop::seat() && coop::seatPose(seat,peer) && (peer.equipped&coop::Fallen)) {
                    next=seat;
                    break;
                }
            }
        }
        if(next || coop::spectating()) {
            auto p=Player();
            if(!coop::spectating()) {
                coop::setWatch(next);
                downAt=LifeClock::now();
                combatLog("spectating P%d hp %.1f\n",next,G<float>(p+0x2f0));
            }
            G<float>(p+0x2f0)=1.f; // Keep the controller alive. Heal only on confirmed respawn.
            G<uint8_t>(p+0x8f2)=1;
            ctx.esp+=20;
            return;
        }
    }
    __imp__sub_001D54C0(ctx,base);
}
static void ResetAreaEvents();
static void RespawnAmmo(uint32_t p) {
    auto gun=R32(p+0x29c);
    if(!gun || R32(gun+kWeaponOwner)!=p) return;
    auto record=R32(gun+0xf4),pool=R32(gun+0xfc),manager=R32(0x2d0d64);
    if(!record || !pool || !manager) return;
    auto spec=R32(record+8),catalog=R32(manager+0x5844);
    if(!spec || !catalog) return;
    auto type=R32(spec+0x64),capacity=R32(spec+0x60);
    if(type>=G<uint8_t>(catalog+1) || type>=14 || capacity>1000) return;
    auto& loaded=G<uint16_t>(record+0x18);
    auto& reserve=G<uint16_t>(pool+2*type);
    // Same 24-byte ammo entries and reserve limits as native pickup 1EAE55.
    auto table=R32(catalog+0xc);
    unsigned pack=0;
    for(unsigned i=0;table && i<G<uint8_t>(catalog+1);++i) {
        auto entry=table+24*i;
        if(R32(entry)==type) {pack=G<uint16_t>(entry+0x10);break;}
    }
    auto rounds=coop::respawnRounds(loaded,reserve,capacity,pack,G<uint16_t>(0x288d04+type*2));
    if(!rounds) return;
    loaded=std::min(rounds,capacity);
    reserve=rounds-loaded;
    coop::ammo(loaded,loaded);
    combatLog("respawn ammo type %u pack %u loaded %u reserve %u\n",type,pack,loaded,reserve);
}
static coop::Pose localView{};
// Use the same world collision query as the orbit camera. Probe the
// approach, standing volume and support under both sides of the boots.
bool SpawnPoint(X86Context ctx,coop::Pose& anchor,float dx,float dz,bool opening=false) {
    static auto ray=mem::AllocSystem(160,16);
    if(!ray || !R32(kWorld) || R32(R32(kWorld)+0x5ae0)!=28) return false;
    auto hit=[&](float ax,float ay,float az,float bx,float by,float bz) {
        float segment[8]={ax,ay,az,0,bx,by,bz,0};
        std::memset(HostPtr(ray),0,160);
        std::memcpy(HostPtr(ray),segment,sizeof(segment));
        auto call=ctx;
        call.eax=ray;call.ecx=ray+16;
        return (CallGuest(call,0x1daff0,{R32(kWorld),1,0,0,ray+32})&255)!=0;
    };
    const auto x=anchor.eye[0],z=anchor.eye[2],y=anchor.eye[1]-coop::eyeHeight(anchor);
    auto probe=[&](float r,float angle) {
        float a=x+r*(dx*std::cos(angle)-dz*std::sin(angle));
        float b=z+r*(dz*std::cos(angle)+dx*std::sin(angle));
        if(!hit(a,y+.45f,b,a,y-.5f,b)) return false;
        float floor=G<float>(ray+36);
        if(!std::isfinite(floor) || std::abs(floor-y)>.29f) return false;
        bool clear=true;
        for(float h:{.18f,.88f,1.55f})
            if(hit(x,y+h,z,a,floor+h,b)) {clear=false;break;}
        if(!clear || hit(a,floor+.08f,b,a,floor+1.85f,b)) return false;
        for(int j=0;j<8 && clear;++j) {
            float u=a+.28f*std::cos(j*.785398f),v=b+.28f*std::sin(j*.785398f);
            if(!hit(u,floor+.35f,v,u,floor-.35f,v) || !(std::abs(G<float>(ray+36)-floor)<.095f) ||
               hit(u,floor+.1f,v,u,floor+1.78f,v)) {clear=false;break;}
            for(float h:{.22f,.9f,1.55f}) if(hit(a,floor+h,b,u,floor+h,v)) {clear=false;break;}
        }
        if(!clear) return false;
        anchor.eye[0]=a;anchor.eye[1]=floor+1.47f;anchor.eye[2]=b;
        return true;
    };
    if(opening) return coop::openingSpot(probe);
    for(float r:{1.f,1.65f,2.4f}) for(float angle:{0.f,3.141593f,1.570796f,-1.570796f,.785398f,-.785398f,2.356194f,-2.356194f})
        if(probe(r,angle)) return true;
    return false;
}
// The native medkit adds half a bar in squared-health space. Keep the
// pack count on the donor and the refill effect on the recipient.
static coop::Aid aid{};
static coop::TeamHits dealt[4]{},receivedHits[4]{};
static uint32_t hitSession[4]{};
static coop::TeamHits enemyDealt[4]{},enemyReceived[4]{};
static uint32_t enemySession[4]{};
static void FriendlyHits(X86Context ctx,coop::Pose& me,uint32_t p) {
    if(!coop::friendlyFire()) return;
    std::memcpy(me.hits,dealt,sizeof dealt);
    for(int seat=1;seat<=4;seat++) {
        coop::Pose peer{};
        if(seat==coop::seat() || !coop::seatPose(seat,peer)) continue;
        auto& seen=receivedHits[seat-1];
        auto session=coop::peerSession(seat);
        if(hitSession[seat-1]!=session) {seen={};hitSession[seat-1]=session;}
        auto next=seen;
        auto amount=next.accept(peer.hits[coop::seat()-1],aid.life);
        if(!amount) continue;
        const float before=G<float>(p+0x2f0);
        // Discard protected hits so they cannot land after a transition.
        if(!coop::sameArea(seat) || localFallen || coop::spectating() || failedMission ||
           !(before>0) || R32(p+0x384) || G<uint8_t>(p+0x8f2)) {
            seen=next;
            continue;
        }
        // 1ED1E0 only runs on native simulation ticks. Keep the cumulative
        // delta pending on intervening render frames, as EnemyImpacts does.
        // Player damage entry uses a local point, damage and the player in ESI.
        // It handles feedback, invulnerability and the native lethal message.
        static uint32_t point=mem::AllocSystem(16,16);
        if(!point) continue;
        std::memcpy(HostPtr(point),peer.eye,12);
        G<float>(point+12)=1;
        auto call=ctx;
        call.esi=p;
        float damage=std::min(2400.f,float(amount)/256.f);
        CallGuest(call,0x1ed1e0,{point,std::bit_cast<uint32_t>(damage)});
        if(G<float>(p+0x2f0)>=before && !localFallen && !coop::spectating()) {
            combatLog("friendly deferred P%d total %u\n",seat,next.total);
            continue;
        }
        seen=next;
        combatLog("friendly P%d damage %.2f hp %.2f\n",seat,damage,G<float>(p+0x2f0));
    }
}
static uint32_t heldLife;
struct HealContact {
    uint32_t patient,medic;
    LifeClock::time_point until;
};
static HealContact healContact[4]{};
static LifeClock::time_point aidUntil;
// The native pack widget starts both health animations at the 4 -> 5
// transition (13795C), independently of the Flash ReloadHealth event.
// Match each donation to the inventory step that consumes that pack.
static LifeClock::time_point donatedPack[3]{};
static uint32_t HealthHud() {
    auto ui=R32(0x2d12e4);
    return ui?R32(ui):0;
}
X86_EXTERN_FUNC(__imp__sub_001376A0);
X86_FUNC(sub_001376A0) {
    auto widget=ctx.ecx;
    auto hud=coop::useAlly()?HealthHud():0;
    if(hud && widget==hud+0xc80 && R32(widget+0x210)==4) {
        unsigned remaining=G<uint8_t>(widget+0x214);
        if(remaining<3 && LifeClock::now()<donatedPack[remaining]) {
            auto bar=R32(hud+0xc50),frame=R32(hud+0xea8);
            __imp__sub_001376A0(ctx,base);
            if(R32(widget+0x210)==5) {
                W32(hud+0xc50,bar);
                W32(hud+0xea8,frame);
                donatedPack[remaining]={};
            }
            return;
        }
    }
    __imp__sub_001376A0(ctx,base);
}
static bool showHealPrompt=false;
bool coop::healPrompt() { return showHealPrompt; }
static void PlayTeamHealSound(X86Context call) {
    call.esi=R32(R32(R32(0x2d0d60)+0xd3c8)+0x30);
    call.eax=6;
    CallGuest(call,0x149340,{0});
}
static void PeerInventory(coop::Pose& me,uint32_t player) {
    // Only the two native inventory slots count. A discarded pickup is not a swap.
    auto slots=R32(player+0x298),gun=R32(player+0x29c);
    unsigned other=0;
    if(slots && gun && G<uint8_t>(player+0x2ba)==2) {
        auto a=R32(slots),b=R32(slots+4);
        auto spare=a==gun?b:b==gun?a:0;
        if(spare && spare!=gun && R32(spare+0xf0)==player && G<uint8_t>(spare)<17)
            other=1+G<uint8_t>(spare);
    }
    static unsigned serial=0;
    static uint32_t life=0;
    // Native hand grenade request (1EFF4B). Count a hold once, independently
    // of the rifle and underbarrel launcher. Repeat the serial through loss.
    static bool throwing=false;
    bool active=R32(player+0x32c)==18 || (gun && R32(gun+0xd8)==13);
    if(life==me.aid.life && active && !throwing) ++serial;
    throwing=active;life=me.aid.life;
    me.magazine|=coop::loadout(other,serial);
}
static void TeamHealth(X86Context ctx,coop::Pose& me,uint32_t player) {
    using Action=coop::PackAction;
    auto action=coop::packAction();
    auto& hp=G<float>(player+0x2f0);
    auto& packs=G<uint8_t>(player+0x8e1);
    if(!(hp>0 && fullHealth>0) || localFallen) return;
    auto now=LifeClock::now();
    if(!aid.life) {
        aid.life=uint32_t(now.time_since_epoch().count())|1u;
        for(auto& contact:healContact) contact={};
    }
    if(now>=aidUntil) aid.request=aid.target=0;
    bool canAim=!coop::pausePage() && !coop::typing() && !app::MenuOpen();
    if(!canAim) action=Action::Idle;
    float best=.90f;
    uint32_t candidate=0;
    // Lock by life, not seat. A respawn or replacement cannot inherit the hold.
    bool locked=false;
    for(int seat=1;seat<=4;seat++) {
        coop::Pose peer{};
        if(seat==coop::seat() || !coop::seatPose(seat,peer) ||
           (peer.trigger&coop::Down) || !peer.aid.life) continue;
        bool nearby=coop::sameArea(seat);
        bool injured=peer.vitality>0 && peer.vitality<1;
        if(peer.aid.life==heldLife && injured && heldLife!=0xffffffffu) locked=true;
        auto& reply=aid.reply[seat-1];
        bool incoming=peer.aid.target==aid.life && peer.aid.request &&
            (reply&0x7fffffffu)!=peer.aid.request;
        if(aid.request && aid.target==peer.aid.life) {
            auto ack=peer.aid.reply[coop::seat()-1];
            if((ack&0x7fffffffu)==aid.request) {
                if(ack&0x80000000u) {
                    if(packs<3) ++packs;
                } else {
                    PlayTeamHealSound(ctx);
                }
                aid.request=aid.target=0;
            }
        }
        float distance=0;
        for(int j=0;j<3;j++) {float d=peer.eye[j]-me.eye[j];distance+=d*d;}
        // Keep evidence of contact through the 500 ms hold and network transit.
        // A real request carries the same life ID advertised at the start.
        auto& recent=healContact[seat-1];
        bool close=nearby && distance<=9.f;
        if(close && hp<fullHealth && !peer.aid.request &&
           (peer.aid.target==aid.life || now>=recent.until) &&
           ClearWorldPath(ctx,peer.eye,me.eye))
            recent={aid.life,peer.aid.life,now+std::chrono::milliseconds(peer.aid.target==aid.life?1500:800)};
        if(incoming) {
            reply=peer.aid.request|0x80000000u;
            bool contact=recent.patient==aid.life && recent.medic==peer.aid.life && now<recent.until;
            recent={};
            if(hp<fullHealth && (contact || (close && ClearWorldPath(ctx,peer.eye,me.eye)))) {
                float ratio=hp/fullHealth;
                hp=coop::againstAllOdds()?fullHealth:fullHealth*std::sqrt(std::min(1.f,ratio*ratio+.5f));
                PlayTeamHealSound(ctx);
                // Only the recipient's health bar should animate.
                auto call=ctx;
                call.eax=G<uint32_t>(0x2d199c)+0x38c9;
                CallGuest(call,0x101260,{0x28f280,0,0}); // ReloadHealth
                if(auto hud=HealthHud()) {
                    W32(hud+0xc50,1);
                    W32(hud+0xea8,1);
                }
                coop::healedBy(seat);
                reply=peer.aid.request;
                combatLog("team heal from P%d hp %.1f\n",seat,hp);
            }
        }
        if(heldLife || !canAim || !nearby || distance>6.25f || !injured || !packs || aid.request) continue;
        float aim=best;
        // Score the head and torso so looking at a crouching teammate works too.
        for(float drop:{0.f,.35f,.7f}) {
            float dot=0,len=0;
            for(int j=0;j<3;j++) {
                float d=peer.eye[j]-me.eye[j]-(j==1?drop:0.f);
                dot+=me.aim[j]*d;len+=d*d;
            }
            float score=dot/std::sqrt(std::max(.001f,len));
            aim=std::max(aim,score);
        }
        if(aim>best && ClearWorldPath(ctx,me.eye,peer.eye)) {best=aim;candidate=peer.aid.life;}
    }
    bool give=action==Action::Give && locked;
    if((give || action==Action::Self) && packs && !aid.request) {
        auto count=packs;
        auto call=ctx;
        if(give) {
            // Inventory only, like native pickup (1EA6CD). Never invoke ReloadHealth here.
            call.edi=--packs;
            if(packs<3) donatedPack[packs]=now+std::chrono::seconds(4);
            auto value=CallGuest(call,0xe87b0,{});
            call.eax=G<uint32_t>(0x2d199c)+0x38c9;
            CallGuest(call,0x101260,{0x28f274,0,1,value});
            aid.target=heldLife;
            aid.request=(uint32_t(now.time_since_epoch().count())&0x7fffffffu)|1u;
            aidUntil=now+std::chrono::seconds(3);
        } else {
            call.eax=player;
            CallGuest(call,0x1ea730,{0});
            if(coop::againstAllOdds() && packs<count && hp>0) hp=fullHealth;
        }
        combatLog("pack give %d hp %.1f packs %u -> %u\n",int(give),hp,count,packs);
    }
    if(action==Action::Holding) {
        if(!heldLife) heldLife=candidate?candidate:0xffffffffu;
        else if(!locked) heldLife=0xffffffffu;
    } else heldLife=0;
    showHealPrompt=packs && (candidate || locked) && !aid.request;
    me.aid=aid;
    if(heldLife && heldLife!=0xffffffffu && !aid.request) me.aid.target=heldLife;
    // Upper two bits of the magazine word carry the teammate pack count.
    me.magazine=uint32_t(std::min<unsigned>(packs,3))<<30;
    me.vitality=std::clamp(hp/fullHealth,0.f,1.f);
}
static void EnemyImpacts(X86Context ctx,const coop::Fight& f);
void CoopLife(X86Context ctx,coop::Pose& pose) {
    showHealPrompt=false;
    if(coop::enabled() && coop::pausePage()) {
        HoldPausePosition();
        if(pausedPlayer) std::memcpy(pose.eye,HostPtr(pausedPlayer+0x100),12);
    }
    localView=pose;
    if(!coop::enabled()) return;
    if(localFallen) pose.equipped|=coop::Fallen;
    if(failedMission || coop::endScreen()) return;
    auto p=Player();
    auto now=LifeClock::now();
    // The two native streaming slots rotate independently. Identify the
    // resident pair by the odd (main) unit, not by a visibility trigger.
    auto world=R32(kWorld);
    if(world && R32(world+0x5ae0)==28) {
        auto odd=world+0x49d0;
        auto unit=R32(odd+8);
        if(R32(odd)==28 && unit>0 && unit<=255 && (unit&1) && R32(odd+4)==unit) {
            unsigned resident=(G<uint8_t>(world+0x5aec)<<8)|unit;
            auto current=R32(world+0x5af0);
            auto next=(current&1)?world+0x5250:odd;
            bool active=R32(next+8)==current+1 && G<uint8_t>(next+0x38);
            auto stream=(current&255u)|(active?256u:0u);
            if(combatTrace && std::getenv("BLACK_TEST_ASYLUM") && std::getenv("BLACK_TEST_PAD")){
                static unsigned lastStream=0;
                if(lastStream!=stream) combatLog("asylum current %u neighbor %u active %d\n",current,R32(next+8),int(active));
                lastStream=stream;
            }
            auto area=coop::streamingArea(resident,stream);
            static unsigned lastArea=0;
            static int lastOwner=-1;
            int owner=coop::enemyOwner();
            if(area!=lastArea || owner!=lastOwner) {
                combatLog("area %x controller P%d local P%d\n",area,owner,coop::seat());
                ResetAreaEvents();
                for(auto& e:mission) e.absent={};
                lastArea=area;
                lastOwner=owner;
            }
        }
    }
    // The previous floor is no longer resident. Place separated players on
    // the walkable side of the doorway before handing back control.
    if(dockMoved && world && p && G<uint8_t>(world+0x5aec)==6 && R32(world+0x5af0)==7 &&
       R32(world+0x49d8)==7 && G<uint8_t>(world+0x49d0+0x38) && !R32(world+0x5ae8)){
        dockMoved=false;
        static constexpr float spacing[]={0,-.5f,.5f,-1.f,1.f};
        const float target[]={191.97f+spacing[coop::seat()],3.55f,-13.50f};
        for(int i=0;i<3;i++){
            float delta=target[i]-pose.eye[i];
            for(auto field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                G<float>(p+field+i*4)+=delta;
            pose.eye[i]=target[i];
        }
    }
    auto join=coop::pendingJoin();
    if(join.mission) {
        if(!joinReady || G<uint8_t>(world+0x5aec)+1!=join.mission) return;
        coop::Pose partner{};
        int seat=coop::nextLiving(0,partner,true);
        if(!seat) seat=coop::nextLiving(0,partner);
        // A new guest loads unit 1 first even if everyone passed the tunnel.
        // Keep the guest out of play until the far terrain is active.
        // Naszran Town rejoin can bypass the street transition entirely.
        // Let the two native streaming slots catch up before placement.
        if(join.mission==6 && seat) {
            auto snapshot=coop::joinArea(seat);
            auto area=snapshot&65535u;
            if(!area && !joinTown && partner.eye[2]>0) return;
            if(area==0x503 || area==0x505 || area==0x507) {
                auto odd=area&255u;
                auto current=(snapshot>>16)&255u;
                // Legacy hosts only report the odd slot. Keep the approach
                // to the town tunnel resident instead of retiring it early.
                townTarget=(current==odd || current+1==odd)?current:(odd==3?3u:odd-1);
                townNextActive=(snapshot&0x1000000u) || townTarget<odd;
                joinTown=true;
            }
            if(joinTown) {
                auto slot=world+((townTarget&1)?0x49d0:0x5250);
                auto next=world+((townTarget&1)?0x5250:0x49d0);
                if(R32(slot+8)!=townTarget || !G<uint8_t>(slot+0x38) ||
                   R32(world+0x5af0)!=townTarget || !coop::enemyOwner() ||
                   R32(world+0x5ae8)) return;
                if(townTarget<7 && (R32(next)!=28 || R32(next+4)!=townTarget+1 ||
                   R32(next+8)!=townTarget+1 || (townNextActive && !G<uint8_t>(next+0x38)))) return;
            }
        }
        joinTunnel=seat && join.mission==2 && AcrossTreneskaTunnel(partner.eye);
        if(joinTunnel && (R32(world+0x49d8)!=3 || !G<uint8_t>(world+0x49d0+0x38) ||
                          !coop::enemyOwner())) return;
        if(!seat) return;
        if(join.late) {
            // The initial streaming path above also handles the tunnel and
            // town. From here cycling and safe placement use normal spectating.
            fullHealth=G<float>(p+0x2f0);
            if(!(fullHealth>0)) return;
            if(coop::againstAllOdds()) fullHealth=coop::OddsHealth;
            combatLog("orbit entry guard %u\n",unsigned(G<uint8_t>(p+0x8f2)));
            coop::beginJoinOrbit(seat);
            combatLog("joined mission %u in orbit on P%d\n",join.mission,seat);
        } else {
            float x=0,z=0;
            if(!coop::offset(coop::seat(),partner.aim,x,z)) return;
            if(!SpawnPoint(ctx,partner,x,z,true)) return;
            for(int i=0;i<3;i++) {
                float delta=partner.eye[i]-pose.eye[i];
                for(auto field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                    G<float>(p+field+i*4)+=delta;
                pose.eye[i]=partner.eye[i];
            }
            combatLog("joined mission %u attempt %u beside P%d %.2f %.2f %.2f\n",join.mission,attempt,seat,pose.eye[0],pose.eye[1],pose.eye[2]);
        }
        if(joinTown) {
            townSeat=seat;
            std::memcpy(townAnchor,partner.eye,sizeof(townAnchor));
        }
        coop::finishJoin();
        joinReady=joinTunnel=joinTown=false;
    }
    if(!coop::spectating()) {
        waitingForTerrain=false;
        fullHealth=coop::againstAllOdds()?coop::OddsHealth:std::max(fullHealth,G<float>(p+0x2f0));
        TeamHealth(ctx,pose,p);
        PeerInventory(pose,p);
        FriendlyHits(ctx,pose,p);
        // Damage belongs to the live player, independent of NPC animation
        // evaluation or whether any local enemy is currently streamed in.
        coop::Fight incoming{};
        if(!coop::controlsEnemies() && coop::enemyOwner() && coop::readFight(incoming))
            EnemyImpacts(ctx,incoming);
        if(!ClearForSpawn(ctx,pose.eye)) clearSince={};
        else if(!clearSince.time_since_epoch().count()) clearSince=now;
        else if(now-clearSince>std::chrono::milliseconds(500)) pose.trigger|=coop::Safe;
        return;
    }
    aid={}; heldLife=0;
    for(auto& pending:donatedPack) pending={};
    clearSince={};
    G<uint8_t>(p+0x8f2)=1;
    coop::Pose peer{};
    auto left=coop::joiningInOrbit()?0:std::chrono::ceil<std::chrono::seconds>(std::chrono::seconds(5)-(now-downAt)).count();
    if(left>2) {
        waitingForTerrain=false;
        coop::respawnReady(int(left),0);
        return; // Keep the local body and its scenery resident for three seconds.
    }
    int next=coop::nextLiving(coop::watching()-1,peer);
    if(next && next!=coop::watching()) coop::setWatch(next);
    auto desired=next?RespawnUnit(world,next,peer):0;
    activateNeighbor=0;
    if(desired && !restoreUnit && !advanceUnit) {
        auto current=R32(world+0x5af0);
        if(current>desired) restoreUnit=current-1;
        if(current && current<desired) advanceUnit=current+1;
        if(current==desired && current<G<uint8_t>(R32(world+0x5af4)+0x11)) {
            auto slot=world+((current&1)?0x5250:0x49d0);
            // Older peers report only the odd resident ID. At the even
            // boundary the adjacent odd unit can contain the spawn itself.
            if((coop::joinArea(next)&0x1000000u) || !(current&1)) {
                if(R32(slot)!=28 || R32(slot+4)!=current+1 || R32(slot+8)!=current+1 ||
                   !G<uint8_t>(slot+0x38)) activateNeighbor=current+1;
            }
        }
    }
    bool ready=world && R32(world+0x5ae0)==28 && !R32(world+0x5ae8) &&
               !restoreUnit && !advanceUnit && !activateNeighbor;
    if(!desired && next && (!coop::sameArea(next) || (world && R32(world+0x5af0)>1))) ready=false;
    if(desired) {
        auto slot=world+((desired&1)?0x49d0:0x5250);
        ready=ready && R32(world+0x5af0)==desired && !R32(world+0x5ae8) &&
              R32(slot)==28 && R32(slot+8)==desired && G<uint8_t>(slot+0x38);
    }
    waitingForTerrain=!ready;
    if(left>0 || !next) {
        coop::respawnReady(left>0 ? int(left) : 0,0);
        return;
    }
    int safe=coop::nextLiving(next-1,peer,true);
    float length=std::hypot(peer.aim[0],peer.aim[2]);
    bool clear=coop::canRespawn() && ready && safe==next && fullHealth>0 && length>=.01f && ClearForSpawn(ctx,peer.eye);
    if(!coop::respawnReady(0,clear ? next : 0)) return;
    if(!SpawnPoint(ctx,peer,-.5f*peer.aim[2]/length,.5f*peer.aim[0]/length) || !ClearForSpawn(ctx,peer.eye)) {
        combatLog("no supported respawn point beside P%d\n",next);
        return;
    }
    for(int i=0;i<3;i++) {
        float delta=peer.eye[i]-pose.eye[i];
        for(auto field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
            G<float>(p+field+i*4)+=delta;
        pose.eye[i]=peer.eye[i];
    }
    if(!coop::joiningInOrbit()) RespawnAmmo(p);
    coop::usedRespawn();
    G<float>(p+0x2f0)=fullHealth;
    // A mission load can still have its temporary damage guard set
    // when we enter orbit. Never restore that stale bit on deployment.
    G<uint8_t>(p+0x8f2)=0;
    coop::setWatch(0);
    localFallen=false;
    pose.equipped&=~coop::Fallen;
    combatLog("respawn P%d %.2f %.2f %.2f hp %.1f\n",safe,pose.eye[0],pose.eye[1],pose.eye[2],fullHealth);
}
// Override weapon safety only for a live co-op teammate under the reticle.
bool coopAimAtPeer(uint32_t actor) {
    if(!coop::friendlyFire() || !coop::enabled() || !R32(kWorld) || actor==Player()) return false;
    auto seat=ActorSeat(actor);
    return seat && coop::sameArea(seat);
}
bool coopPlayerHit(uint32_t shooter,uint32_t victim) {
    return coop::friendlyFire() && shooter==Player() && coopAimAtPeer(victim);
}
// Preserve native hit reactions while the host resolves lethal damage.
template<class Handler>
static void EnemyDamage(X86Context& ctx,uint8_t* base,Handler native) {
    auto actor=ctx.ecx;
    // Replayed bullets still generate native impacts. A missing aim
    // packet must never turn them into independent damage on a replica.
    if(coop::useAlly() && !coop::controlsEnemies() && TrackedEnemy(actor) && !R32(actor+0x384)) {
        auto& hp=G<float>(actor+0x2f0);
        auto saved=hp;
        if(saved>0 && saved<=1000) {
            hp=100000.f;
            native(ctx,base);
            hp=saved;
            return;
        }
    }
    native(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001DF830);
X86_FUNC(sub_001DF830) { EnemyDamage(ctx,base,__imp__sub_001DF830); }
// An instant kill can bypass the temporary HP used for hit reactions.
// Suppress only that victim's death while measuring or replaying a shot.
static thread_local uint32_t previewVictim;
X86_EXTERN_FUNC(__imp__sub_001E74B0);
X86_FUNC(sub_001E74B0) {
    auto actor=ctx.ecx,source=R32(ctx.esp+24);
    auto e=coop::useAlly()?TrackedEnemy(actor):nullptr;
    if(combatTrace) combatLog("impact victim %x source %x player %x key %x hp %.2f\n",actor,source,Player(),e?e->key:0,G<float>(actor+0x2f0));
    // The native ray already resolved obstacles, spread and falloff.
    // Record the impact even when the victim has no local copy of the gun.
    if(coop::useAlly() && coop::controlsEnemies() && actor!=Player() && TrackedEnemy(source)) {
        unsigned seat=ActorSeat(actor);
        coop::Pose peer{};
        float damage=G<float>(ctx.esp+12);
        if(seat && coop::sameArea(seat) && coop::seatPose(seat,peer) && peer.aid.life &&
           !(peer.trigger&coop::Down) && damage>0 && damage<=2400){
            auto& hit=enemyDealt[seat-1];
            if(hit.life!=peer.aid.life) hit={peer.aid.life,0};
            hit.total+=uint32_t(damage*256.f+.5f);
            combatLog("enemy impact P%u %.2f total %u\n",seat,damage,hit.total);
            ctx.esp+=32;
            return;
        }
    }
    // Use the shooter's native collision and weapon falloff. The replicated
    // soldier is a hitbox, never a second independently damageable player.
    if(coop::useAlly() && source==Player() && actor!=source) {
        if(auto seat=ActorSeat(actor)) {
            coop::Pose peer{};
            float damage=G<float>(ctx.esp+12);
            if(coop::friendlyFire() && coop::sameArea(seat) && !coop::spectating() &&
               coop::seatPose(seat,peer) && peer.aid.life && !(peer.trigger&coop::Down) &&
               damage>0 && damage<=2400) {
                auto& tally=dealt[seat-1];
                if(tally.life!=peer.aid.life) tally={peer.aid.life,0};
                tally.total+=uint32_t(damage*256.f+.5f);
                combatLog("friendly hit P%u %.2f\n",seat,damage);
            }
            ctx.esp+=32; // ret 0x1c
            return;
        }
    }
    // Each guest measures the native result including armour and body region.
    // Replayed NPC projectiles may hit a different actor. Never count both.
    if(e && !e->killed && !R32(actor+0x384) &&
       ((!coop::controlsEnemies() && source==Player()) ||
        (coop::controlsEnemies() && source!=Player() && ActorSeat(source)>=1))) {
        auto& hp=G<float>(actor+0x2f0);
        auto saved=hp;
        if(!(saved>0 && saved<=1000)) return __imp__sub_001E74B0(ctx,base);
        auto previous=previewVictim;
        previewVictim=actor;
        hp=100000.f;
        __imp__sub_001E74B0(ctx,base);
        float delta=100000.f-hp;
        hp=saved;
        previewVictim=previous;
        if(source==Player() && !coop::controlsEnemies() && delta>0 && delta<=100000) {
            delta=std::min(delta,1000.f);
            e->guestDamage+=delta;
            coop::publishEnemy(unsigned(e-mission),{e->key,{},e->guestDamage});
            combatLog("guest hit %x damage %.2f sum %.2f\n",e->key,delta,e->guestDamage);
        }
        return;
    }
    if(e && !e->killed && coop::controlsEnemies() && G<float>(actor+0x2f0)>0)
        e->attacker=ActorSeat(source);
    EnemyDamage(ctx,base,__imp__sub_001E74B0);
}
// Direct mission kills and lethal hits both reach the ragdoll factories.
// The host event enters 205b20 from CallGuest, outside the local kill path.
static bool WaitForHostDeath(uint32_t actor) {
    if(!coop::useAlly() || (coop::controlsEnemies() && actor!=previewVictim)) return false;
    auto e=TrackedEnemy(actor);
    if(!e || R32(actor+0x384)) return false;
    auto& hp=G<float>(actor+0x2f0);
    if(hp<=0) hp=1.f;
    combatLog("deferred death %x\n",e->key);
    return true;
}
X86_EXTERN_FUNC(__imp__sub_00205C60);
X86_FUNC(sub_00205C60) {
    if(WaitForHostDeath(R32(ctx.esp+8))) { ctx.esp+=28; return; }
    __imp__sub_00205C60(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_00205B20);
X86_FUNC(sub_00205B20) {
    if(R32(ctx.esp)==0x1df7f8 && WaitForHostDeath(ctx.ecx)) { ctx.esp+=8; return; }
    __imp__sub_00205B20(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_002055F0);
X86_FUNC(sub_002055F0) {
    auto actor=ctx.edi;
    if(coop::useAlly() && coop::controlsEnemies()) if(auto e=TrackedEnemy(actor); e && !e->killed) {
        e->killed=true;
        coop::enemyKill(e->attacker);
        coop::reportDeath({e->key,0,{}});
        combatLog("host death %x\n",e->key);
    }
    if(combatTrace && !coop::controlsEnemies()) if(auto e=TrackedEnemy(actor))
        combatLog("guest kill %x caller %x\n",e->key,R32(ctx.esp));
    __imp__sub_002055F0(ctx,base);
}
// The RPG has a separate 16-slot projectile pool. Replicate the native
// launch vectors, including spread, instead of aiming again on each PC.
static LifeClock::time_point rocketEnded[256]{};
static uint8_t rocketTags[16]{};
static uint32_t visualRocket[16]{},seenRocket[4]{};
static int FreeRocket(uint32_t pool) {
    if(pool) for(int i=0;i<16;i++) if(!G<uint8_t>(pool+0x3720+i)) return i;
    return -1;
}
X86_EXTERN_FUNC(__imp__sub_001E35F0);
X86_FUNC(sub_001E35F0) {
    if(coop::useAlly()) {
        int index=FreeRocket(ctx.ecx);
        if(index>=0) rocketTags[index]=0;
        if(R32(ctx.esp)==0x1e8794 && ctx.ebx && R32(ctx.ebx+4)){
            auto gun=R32(ctx.ebx+4);
            if(R32(gun+0xf0)==Player() && G<uint8_t>(gun)==6){
                coop::Round r{};
                r.weapon=6;
                std::memcpy(r.origin,HostPtr(R32(ctx.esp+4)+48),12);
                auto v=&G<float>(R32(ctx.esp+8));
                r.speed=std::hypot(v[0],v[1],v[2]);
                if(coop::validRoundSpeed(r.speed)){
                    for(int j=0;j<3;j++) r.direction[j]=v[j]/r.speed;
                    r.range=500;
                    coop::fire(r);
                    combatLog("peer rocket sent %.2f %.2f %.2f speed %.2f\n",r.origin[0],r.origin[1],r.origin[2],r.speed);
                }
            }
        }
        if(R32(ctx.esp)==0x1e8802 && ctx.ebx) {
            auto gun=R32(ctx.ebx+4);
            if(auto e=gun?TrackedEnemy(R32(gun+0xf0)):nullptr) {
                if(!coop::controlsEnemies()) {ctx.esp+=20;return;}
                if(index>=0 && coop::controlsEnemies()) {
                    coop::Rocket r{0,e->key,ctx.edi};
                    std::memcpy(r.matrix,HostPtr(R32(ctx.esp+4)),64);
                    std::memcpy(r.velocity,HostPtr(R32(ctx.esp+8)),16);
                    e->lastRocket=LifeClock::now();
                    r.velocity[3]=0;
                    for(int i=3;i<16;i+=4) r.matrix[i]=i==15?1.f:0.f;
                    rocketTags[index]=coop::launchRocket(r);
                    Flight("enemy rocket key=%x slot=%d",r.key,index);
                    combatLog("rocket sent %x xyz %.2f %.2f %.2f v %.2f %.2f %.2f\n",r.key,r.matrix[12],r.matrix[13],r.matrix[14],r.velocity[0],r.velocity[1],r.velocity[2]);
                }
            }
        }
        if(index>=0) visualRocket[index]=0;
    }
    __imp__sub_001E35F0(ctx,base);
}
static void ApplyRockets(X86Context ctx) {
    coop::Rockets batch{};
    if(coop::controlsEnemies() || !coop::readRockets(batch)) return;
    auto pool=R32(0x2d1998);
    for(auto& r:batch.items) {
        if(LifeClock::now()-rocketEnded[1+r.id%255]<std::chrono::seconds(2)) continue;
        if(!r.id || seenRocket[r.id%4]==r.id || r.source>1) continue;
        bool valid=true;
        for(float f:r.matrix) if(!(std::abs(f)<10000)) valid=false;
        for(float f:r.velocity) if(!(std::abs(f)<10000)) valid=false;
        if(!valid) continue;
        for(auto& e:mission) if(e.key==r.key && TrackedEnemy(e.actor)) {
            auto gun=R32(e.actor+0x29c),def=gun?R32(gun+0xe8):0,fx=def?R32(def+16):0;
            int index=FreeRocket(pool);
            if(!fx || index<0) break;
            static auto buf=mem::AllocSystem(80,16);
            std::memcpy(HostPtr(buf),r.matrix,64);
            std::memcpy(HostPtr(buf+64),r.velocity,16);
            X86Context call=ctx;
            call.ecx=pool;
            call.edi=r.source;
            CallGuest(call,0x1e35f0,{buf,buf+64,R32(fx+8),R32(fx+12)});
            visualRocket[index]=pool+0x2400+index*0x120;
            rocketTags[index]=1+r.id%255;
            seenRocket[r.id%4]=r.id;
            combatLog("rocket replay %x id %u slot %d xyz %.2f %.2f %.2f v %.2f %.2f %.2f\n",r.key,r.id,index,r.matrix[12],r.matrix[13],r.matrix[14],r.velocity[0],r.velocity[1],r.velocity[2]);
            break;
        }
    }
}
static thread_local bool replayBlast;
static uint32_t seenBlast[5][coop::BlastCount],seenDeath[24],seenShot[coop::VolleyCount];
static void ResetAreaEvents() {
    std::memset(seenShot,0,sizeof(seenShot));
    std::memset(seenDeath,0,sizeof(seenDeath));
    std::memset(seenRocket,0,sizeof(seenRocket));
}
static thread_local bool replayEnemy;
static thread_local float replayAim[3];
static uint32_t SelectedTarget(uint32_t brain);
// A queued firing callback may outlive the weapon. The native routine
// dereferences shot->gun->type at 1DB9ED. Use its false return and ret 2C.
X86_EXTERN_FUNC(__imp__sub_001DB910);
X86_FUNC(sub_001DB910) {
    if(coop::useAlly()) {
        auto shot=R32(ctx.esp+4);
        auto gun=shot ? R32(shot+4) : 0;
        if(!gun || !R32(gun+0xe8)) {
            combatLog("skipped detached shot %x weapon %x\n",shot,gun);
            ctx.eax &= 0xffffff00u;
            ctx.esp += 48;
            return;
        }
    }
    __imp__sub_001DB910(ctx,base);
}
// Record discharges at the native muzzle callback, after the AI decided to fire.
X86_EXTERN_FUNC(__imp__sub_001DB860);
X86_FUNC(sub_001DB860) {
    if(coop::useAlly() && ctx.eax) {
        auto gun=R32(ctx.eax+4);
        if(gun) if(auto a=Ally(R32(gun+0xf0)); a && coop::seat()==1) {
            auto id=++a->lastShot;
            auto& shot=a->frame.shots[id%6];
            shot.id=id;
            std::memcpy(shot.target,HostPtr(gun+0x10),12);
            a->fired[id%6]=std::chrono::steady_clock::now();
            combatLog("ally fire %x %u aim %.2f %.2f %.2f\n",a->key,id,shot.target[0],shot.target[1],shot.target[2]);
        }
    }
    __imp__sub_001DB860(ctx,base);
}
// Play only the renderer calls. Never run the NPC damage ray on a guest.
static void AllyEffects(X86Context ctx,CampaignAlly& a) {
    auto gun=R32(a.actor+0x29c);
    if(!gun || R32(gun+0xf0)!=a.actor || !R32(0x2d1990)) return;
    auto record=R32(gun+0xf4);
    if(!record || R32(record+4)!=gun || !R32(gun+0xe8)) return;
    auto& shots=a.frame.shots;
    std::sort(std::begin(shots),std::end(shots),[](auto x,auto y){return x.id<y.id;});
    for(auto& shot:shots) {
        if(!shot.id || shot.id<=a.lastShot) continue;
        a.lastShot=shot.id;
        auto call=ctx;
        call.eax=record;
        CallGuest(call,0x1db860,{});
        combatLog("ally muzzle %x %u\n",a.key,shot.id);
        static auto matrix=mem::AllocSystem(80,16);
        if(!matrix) continue;
        std::memset(HostPtr(matrix),0,80);
        call=ctx;
        call.ecx=a.actor;
        CallGuest(call,R32(R32(a.actor)+0x4c),{matrix});
        auto start=matrix+48;
        float d[3],len=0,error=0;
        for(unsigned j=0;j<3;j++) {
            auto x=G<float>(start+4*j);
            float offset=x-G<float>(a.actor+0xa0+4*j);
            error+=offset*offset;
            d[j]=shot.target[j]-x;
            len+=d[j]*d[j];
        }
        if(!(error<12 && len>.01f && len<1000000.f)) continue;
        float scale=std::min(1.f,30.f/std::sqrt(len));
        for(unsigned j=0;j<3;j++) G<float>(matrix+64+4*j)=G<float>(start+4*j)+scale*d[j];
        call=ctx;
        call.edx=R32(0x2d1990)+0x4e2c0;
        call.ebx=1;
        CallGuest(call,0x168e20,{start,matrix+64});
        combatLog("ally tracer %x %u\n",a.key,shot.id);
    }
}
X86_EXTERN_FUNC(__imp__sub_001DBD50);
X86_FUNC(sub_001DBD50) {
    if(coop::useAlly()) {
        auto shot=R32(ctx.esp+4),gun=R32(shot+4);
        if(coop::seat()>1 && Ally(R32(gun+0xf0))) {ctx.esp+=8;return;}
        if(auto e=TrackedEnemy(R32(gun+0xf0))) {
            // Automatic weapons can continue their burst during ragdoll startup.
            if(e->killed || R32(e->actor+0x384)) {
                coop::Pose peer{};
                if(coop::remotePose(peer,0)) {
                    combatLog("blocked post-death shot %x\n",e->key);
                    ctx.esp+=8;
                    return;
                }
            }
            auto b=R32(e->actor+0x324);
            auto target=b?SelectedTarget(b):0;
            unsigned seat=ActorSeat(target);
            if(replayEnemy) {
                // Replay the authoritative aim, including misses and target lead.
                // Locking this point to a guest's chest made every burst more accurate.
                if(std::isfinite(replayAim[0]) && std::isfinite(replayAim[1]) && std::isfinite(replayAim[2]) &&
                   std::hypot(replayAim[0],replayAim[1],replayAim[2])<10000.f)
                    std::memcpy(HostPtr(gun+0x10),replayAim,12);
                return __imp__sub_001DBD50(ctx,base);
            }
            if(coop::controlsEnemies()) {
                auto id=coop::enemyShot(e->key,seat,&G<float>(gun+0x10));
                if(combatTrace && seat>=2) combatLog("shooting P%u %x id %u\n",seat,e->key,id);
                if(combatTrace && seat) combatLog("duel %x id %u seat %u hp %.1f down %d\n",e->key,id,seat,G<float>(Player()+0x2f0),int(coop::spectating()));
                combatLog("enemy shot %x id %u\n",e->key,id);
            } else if(!coop::controlsEnemies()) {
                ctx.esp+=8; // native ret 4
                return;
            }
        }
    }
    __imp__sub_001DBD50(ctx,base);
}
// Pair each independent native call with at most one opposite-side call.
struct BlastOccurrence {
    coop::Blast event;
    unsigned origins;
    std::chrono::steady_clock::time_point at;
};
static BlastOccurrence recentBlasts[96]{},objectBlasts[256]{};
static bool MatchBlast(const coop::Blast& b,unsigned source) {
    unsigned bit=1u<<source;
    auto now=std::chrono::steady_clock::now();
    auto history=b.objectTrigger?objectBlasts:recentBlasts;
    unsigned capacity=b.objectTrigger?256:96;
    for(unsigned slot=0;slot<capacity;slot++) {
        auto& item=history[slot];
        auto& old=item.event;
        if(!old.kind || (item.origins&bit) || old.kind!=b.kind || old.area!=b.area ||
           old.effect!=b.effect || old.effectHigh!=b.effectHigh || std::abs(old.damage-b.damage)>.1f ||
           std::abs(old.radius-b.radius)>.05f || (!b.objectTrigger && now-item.at>std::chrono::seconds(2))) continue;
        float d=0;
        for(int i=0;i<3;i++) { float delta=old.pos[i]-b.pos[i]; d+=delta*delta; }
        if(d<(b.objectTrigger?.0025f:.25f)) { item.origins|=bit; return true; }
    }
    static unsigned next[2]{};
    history[next[b.objectTrigger]++%capacity]={b,bit,now};
    return false;
}
struct BlastFx { uint32_t a,b; };
// Match a loaded entry exactly as the USA resource lookup at 017fc0 does.
// Only local, non-null assets can be passed to the effects routine.
static BlastFx ResolveBlastEffect(const coop::Blast& b) {
    if(!(b.effect || b.effectHigh)) return {};
    auto renderer=R32(0x2d1990);
    auto assets=renderer?R32(renderer+0x82b00):0;
    auto table=assets?R32(assets+8):0;
    if(table) {
        auto count=R32(table+8),entries=R32(table+12);
        if(entries && count<=65536) for(uint32_t i=0;i<count;i++) {
            auto item=entries+i*16;
            if(R32(item)==b.effect && R32(item+4)==b.effectHigh && R32(item+8)) {
                combatLog("resolved blast effect %x %x kind %u\n",b.effect,b.effectHigh,b.kind);
                return {R32(item),R32(item+4)};
            }
        }
    }
    combatLog("missing blast effect %x %x kind %u\n",b.effect,b.effectHigh,b.kind);
    return {};
}
static bool ValidBlast(const coop::Blast& b) {
    if((b.kind<1 || (b.kind>4 && b.kind!=13)) || b.area>1 || b.source>3 || b.objectTrigger>1 || (b.objectTrigger && b.kind!=1) ||
       !(b.radius>=0 && b.radius<=100 && b.damage>=0 && b.damage<=10000)) return false;
    for(float v:b.pos) if(!(std::abs(v)<10000)) return false;
    for(float v:b.direction) if(!(std::abs(v)<10000)) return false;
    return true;
}
// A prop blast attaches a persistent effect to its owner. A positional
// explosion alone cannot recover that attachment when the prop was culled.
static uint32_t PropKey(uint32_t);
static constexpr unsigned fxPart=0x8000;
struct ObjectFx {
    BlastFx asset{};
    bool shown=false,requested=false,spent=false;
    LifeClock::time_point expires{};
};
static std::unordered_map<uint64_t,ObjectFx> objectFx;
static uint64_t EffectKey(uint32_t key,unsigned part,unsigned stage) {
    return (uint64_t(key)<<32)|(uint64_t(part)<<16)|stage;
}
// Never queue a transient blast until the camera turns toward its owner.
static constexpr auto blastWindow=std::chrono::milliseconds(350);
static void CacheFx(uint32_t a,uint32_t key,unsigned part,unsigned stage) {
    if(!key || stage>=65536 || part>=256 || !R32(a+0x118)) return;
    auto table=R32(R32(a+0x118)+0x48);
    if(!table) return;
    auto def=table+stage*0xd0;
    auto lo=R32(def+0x18),hi=R32(def+0x1c);
    if(lo || hi) objectFx[EffectKey(key,part,stage)].asset={lo,hi};
}
static void RecordFx(uint32_t a,unsigned part,unsigned stage,BlastFx asset) {
    if(!a || !(asset.a || asset.b) || part>=256 || stage>=65536) return;
    auto key=PropKey(a);
    if(!key) return;
    auto& entry=objectFx[EffectKey(key,part,stage)];
    entry.asset=asset;
    entry.requested=true;
    entry.expires=LifeClock::now()+blastWindow;
    // Only local resource IDs and local actor pointers reach the native call.
    coop::damageProp({key,fxPart+part,0,stage,6});
}
X86_EXTERN_FUNC(__imp__sub_001E0970);
X86_FUNC(sub_001E0970) {
    auto sp=ctx.esp,pos=R32(sp+8),dir=R32(sp+12);
    // Replayed rockets are visual. Only the host publishes the impact.
    if(coop::useAlly() && !replayBlast && R32(sp)==0x1e35b6 && ctx.ebp) {
        for(auto& a:visualRocket) if(a==ctx.ebp) {
            a=0;
            combatLog("rocket visual impact %.2f\n",G<float>(pos));
            ctx.esp+=40;
            return;
        }
    }
    if(!replayBlast && coop::useAlly() && pos && dir) {
        BlastFx fx{R32(sp+20),R32(sp+24)};
        auto obj=R32(sp+28);
        bool single=R32(sp)==0x1e41e4;
        if(obj && (single || (R32(sp)==0x1e5b19 && ctx.ebx<G<uint8_t>(obj+0x1f5) && R32(obj+0x1ac)))){
            unsigned part=single?0:ctx.ebx;
            unsigned stage=single?R32(obj+0x1b8):G<uint8_t>(R32(obj+0x1ac)+part*2+1);
            auto key=PropKey(obj);
            auto it=objectFx.find(EffectKey(key,part,stage));
            if(it!=objectFx.end() && (it->second.spent || it->second.shown ||
               (it->second.requested && LifeClock::now()>=it->second.expires))){
                combatLog("skip historical prop blast %x part %u stage %u\n",key,part,stage);
                ctx.esp+=40;
                return;
            }
            RecordFx(obj,part,stage,fx);
        }
        coop::Blast b{0,ctx.eax,{},{},ctx.xmm[2].f[0],G<float>(sp+16),fx.a,ctx.edx,uint16_t(R32(sp+32)&255u),uint8_t(R32(sp)==0x1e17e6),0,fx.b};
        if(R32(sp)==0x1e35b6 && coop::controlsEnemies()) {
            auto delta=ctx.ebp-(R32(0x2d1998)+0x2400);
            if(delta<16*0x120 && delta%0x120==0) b.rocketTag=rocketTags[delta/0x120];
        }
        std::memcpy(b.pos,HostPtr(pos),12);
        std::memcpy(b.direction,HostPtr(dir),12);
        if(ValidBlast(b)) {
            FlightBlast("local blast",b);
            if(coop::priorTrigger(b)){
                combatLog("skip historical script blast %u x %.2f\n",b.kind,b.pos[0]);
                ctx.esp+=40;
                return;
            }
            static int testIndex=0;
            if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_SCRIPT") &&
               ((b.kind==13 && ++testIndex==coop::seat()) || (R32(sp)==0x1e17e6 && coop::seat()==2))) {
                combatLog("omit native %d x %.2f\n",testIndex,b.pos[0]);
                ctx.esp+=40;
                return;
            }
            if(MatchBlast(b,coop::seat())) {
                combatLog("matched late native %u x %.2f\n",b.kind,b.pos[0]);
                ctx.esp+=40; // ret 0x24
                return;
            }
            coop::reportBlast(b);
            combatLog("sent blast %u at %x x %.2f damage %.1f radius %.1f\n",b.kind,R32(sp),b.pos[0],b.damage,b.radius);
        } else combatLog("unsupported blast %u source %u damage %.2f radius %.2f\n",b.kind,b.source,b.damage,b.radius);
    }
    if(coop::useAlly() && (R32(sp)==0x1e41e4 || R32(sp)==0x1e5b19)) {
        auto obj=R32(sp+28);
        if(obj && (R32(sp)==0x1e41e4 || (R32(obj+0x1ac) && ctx.ebx<G<uint8_t>(obj+0x1f5)))) {
            unsigned part=R32(sp)==0x1e41e4?0:ctx.ebx;
            unsigned stage=R32(sp)==0x1e41e4?R32(obj+0x1b8):G<uint8_t>(R32(obj+0x1ac)+part*2+1);
            auto it=objectFx.find(EffectKey(PropKey(obj),part,stage));
            if(it!=objectFx.end()) it->second.shown=true;
        }
    }
    __imp__sub_001E0970(ctx,base);
}
static void Detonate(X86Context call,const coop::Blast& b) {
    static uint32_t buf=mem::AllocSystem(32,16);
    std::memcpy(HostPtr(buf),b.pos,12);
    std::memcpy(HostPtr(buf+16),b.direction,12);
    G<float>(buf+12)=1;
    G<float>(buf+28)=0;
    auto fx=ResolveBlastEffect(b);
    call.eax=b.kind;
    call.edx=b.source;
    call.xmm[2].f[0]=b.radius;
    CallGuest(call,0x1e0970,{R32(0x2d45d4),buf,buf+16,std::bit_cast<uint32_t>(b.damage),
        fx.a,fx.b,0,b.area,0});
}
// Blast overlap queues a later damage message. Filter the player before
// that message is queued, without shielding the scene or other actors.
static thread_local const coop::Blast* protectedBlast=nullptr;
X86_EXTERN_FUNC(__imp__sub_001CD7A0);
X86_FUNC(sub_001CD7A0) {
    if(protectedBlast && R32(kWorld) && ctx.eax==Player()) {
        auto data=R32(ctx.esp+4);
        if(data && R32(data)==protectedBlast->kind &&
           !std::memcmp(HostPtr(data+0x10),protectedBlast->pos,12)) {
            combatLog("friendly blast blocked %u\n",protectedBlast->id);
            ctx.esp+=4;
            return;
        }
    }
    __imp__sub_001CD7A0(ctx,base);
}
static void ApplyBlasts(X86Context ctx,int source) {
    coop::BlastBatch batch{};
    if(!R32(0x2d45d4) || !coop::readBlasts(batch,source)) return;
    std::sort(std::begin(batch.events),std::end(batch.events),[](auto& a,auto& b){return a.id<b.id;});
    for(auto& b:batch.events) {
        auto& last=seenBlast[source][b.id%coop::BlastCount];
        if(!b.id || last==b.id || !ValidBlast(b)) continue;
        last=b.id;
        if(source==coop::enemyOwner() && b.kind==2 && b.rocketTag) {
            rocketEnded[b.rocketTag]=LifeClock::now();
            auto pool=R32(0x2d1998);
            for(unsigned i=0;pool && i<16;i++) {
                auto a=visualRocket[i];
                if(!a || rocketTags[i]!=b.rocketTag || a!=pool+0x2400+i*0x120 ||
                   !G<uint8_t>(pool+0x3720+i)) continue;
                // Native retire without a second local blast.
                X86Context call=ctx;
                call.eax=pool;
                CallGuest(call,0x1e34c0,{a,0,0});
                visualRocket[i]=0;
                combatLog("rocket retired tag %u at %.2f\n",b.rocketTag,b.pos[0]);
            }
        }
        if(MatchBlast(b,source)) {
            combatLog("matched remote %u x %.2f\n",b.id,b.pos[0]);
            continue;
        }
        // Projectile source 3 is the player. Leave local self-damage, NPC
        // ordnance, chain reactions and environmental destruction unchanged.
        // Rockets (2) follow Friendly Fire. Grenades (3) always damage the squad.
        bool shield=!coop::friendlyFire() && b.source==3 && b.kind==2;
        protectedBlast=shield?&b:nullptr;
        FlightBlast("remote blast",b);
        replayBlast=true;
        Detonate(ctx,b);
        protectedBlast=nullptr;
        replayBlast=false;
        combatLog("remote blast %u kind %u x %.2f damage %.1f radius %.1f source %u shield %d\n",b.id,b.kind,b.pos[0],b.damage,b.radius,b.source,int(shield));
    }
}
// USA static prop definitions contain a transform and a resource ID.
// Resolve them against the live world list, never a peer-provided address.
static uint32_t PlacementKey(uint32_t object,bool active) {
    auto vt=R32(object);
    if(vt!=0x28eca8 && vt!=0x28ed98) return 0;
    auto def=R32(object+0x114);
    if(!def || !R32(object+0x118) || (active && !G<uint8_t>(object+0x13b))) return 0;
    uint32_t hash=vt;
    // Include the authored placement ID after the transform and resource.
    // Identical props can occupy the same transform in different units.
    for(unsigned i=0;i<0x50;i+=4) hash=(hash^R32(def+i))*16777619u;
    return hash;
}
static uint32_t PropKey(uint32_t object){return PlacementKey(object,true);}
static void RecordBarrierAction(uint32_t node){
    auto data=R32(node+0x20),targets=R32(node+0x24);
    if(!data || !targets) return;
    unsigned mode=G<uint8_t>(data+8);
    if(mode!=2 && mode!=4) return;
    for(unsigned j=0;j<G<uint8_t>(data+4);j++){
        auto a=R32(targets+4*j);
        auto key=a?PlacementKey(a,false):0;
        if(!key || (mode==2?!G<uint8_t>(a+0x13b):G<uint8_t>(a+0x13e)!=0)) continue;
        coop::damageProp({key,0x20000u+mode,0,0,coop::ScriptProp});
    }
}
static void SyncBarrierActions(X86Context ctx,const coop::PropHistory& history){
    if(!coop::useAlly() || barrierNodes.empty() || !R32(kWorld)) return;
    auto id=[](uint32_t key,unsigned mode){return (uint64_t(key)<<32)|mode;};
    std::unordered_set<uint64_t> completed;
    for(unsigned i=0;i<history.count;i++){
        auto& r=history.items[i];
        if(r.transition==coop::ScriptProp) completed.insert(id(r.key,r.part&255));
    }
    for(auto node:barrierNodes){
        if(R32(node)!=0x28ef58) continue;
        auto data=R32(node+0x20),targets=R32(node+0x24);
        if(!data || !targets) continue;
        unsigned mode=G<uint8_t>(data+8);
        if(mode!=2 && mode!=4) continue;
        if(KeepEntranceOpen(node)) continue;
        for(unsigned j=0;j<G<uint8_t>(data+4);j++){
            auto a=R32(targets+4*j);
            if(!a) continue;
            auto key=PlacementKey(a,false);
            if(!key) continue;
            auto token=id(key,mode);
            bool done=mode==2?G<uint8_t>(a+0x13b)!=0:G<uint8_t>(a+0x13e)==0;
            if(done){
                publishedActions.insert(token);
            }else if(completed.count(token) && publishedActions.insert(token).second){
                auto call=ctx;call.ecx=a;
                CallGuest(call,R32(a)==0x28eca8?0x1e3d10:0x1e4fb0,{mode});
                combatLog("barrier restored %x action %u active %u protected %u\n",key,mode,
                          G<uint8_t>(a+0x13b),G<uint8_t>(a+0x13e));
            }
        }
    }
}
// Track detached obstacles locally for doorway cleanup only.
struct Push {
    bool moved=false;
    std::chrono::steady_clock::time_point clearAt{};
};
static std::unordered_map<uint32_t,Push> pushes;
static bool Displaced(uint32_t a) {
    auto def=R32(a+0x114);
    float dist=0,rotation=0;
    for(unsigned i=0;i<3;i++) {
        float v=G<float>(a+0xa0+i*4)-G<float>(def+0x30+i*4);
        dist+=v*v;
        for(unsigned j=0;j<3;j++) {
            float r=G<float>(a+0x70+j*16+i*4)-G<float>(def+j*16+i*4);
            rotation+=r*r;
        }
    }
    return dist>.16f || rotation>1.2f;
}
static void TrackLocalImpact(X86Context& ctx){
    if(!coop::useAlly()) return;
    auto a=R32(ctx.eax+0x30);
    auto key=a?PropKey(a):0;
    if(key && R32(a+0xb4)==ctx.eax && !Displaced(a)) pushes.try_emplace(key);
}
X86_EXTERN_FUNC(__imp__sub_000DCF80);
X86_FUNC(sub_000DCF80) { TrackLocalImpact(ctx); __imp__sub_000DCF80(ctx,base); }
X86_EXTERN_FUNC(__imp__sub_000DCC40);
X86_FUNC(sub_000DCC40) { TrackLocalImpact(ctx); __imp__sub_000DCC40(ctx,base); }
bool retiredCoopProp(uint32_t a) {
    return a && R32(a+0xc4)==3 && R32(a+0x1a4)==0xffffffffu;
}
struct RestingProp {
    uint32_t actor{},definition{};
    unsigned tick{},stable{};
    bool restored{};
    coop::PropState sample{};
};
static std::unordered_map<uint32_t,RestingProp> restingProps;
static bool SamePose(const coop::PropState& x,const coop::PropState& y,float tolerance){
    float dot=x.force*y.force,dist=0;
    for(int j=0;j<3;j++){
        dot+=x.direction[j]*y.direction[j];
        float d=x.point[j]-y.point[j];
        dist+=d*d;
    }
    return dist<tolerance*tolerance && std::abs(dot)>1.f-tolerance*tolerance;
}
static bool ReadRestPose(uint32_t a,uint32_t key,coop::PropState& pose){
    using namespace DirectX;
    pose={key,coop::TransformPart,0,0,coop::SettledProp};
    XMFLOAT4X4 m{};
    for(unsigned j=0;j<4;j++) std::memcpy(m.m[j],HostPtr(a+0x70+16*j),12);
    m._44=1;
    auto matrix=XMLoadFloat4x4(&m);
    // Don't turn scaled or mirrored level geometry into a rigid body.
    for(int j=0;j<3;j++){
        if(!(std::abs(XMVectorGetX(XMVector3LengthSq(matrix.r[j]))-1)<.005f)) return false;
        pose.point[j]=m.m[3][j];
    }
    if(!(std::abs(XMVectorGetX(XMMatrixDeterminant(matrix))-1)<.005f)) return false;
    XMFLOAT4 q;
    XMStoreFloat4(&q,XMQuaternionNormalize(XMQuaternionRotationMatrix(matrix)));
    pose.direction[0]=q.x;pose.direction[1]=q.y;pose.direction[2]=q.z;pose.force=q.w;
    return true;
}
static bool RestorePose(X86Context ctx,uint32_t a,const coop::PropState& pose){
    using namespace DirectX;
    auto body=R32(a+0xb4);
    if(body){
        if(R32(body+0x30)!=a || !R32(body+0x34)) return false;
        auto rigid=R32(R32(body+0x34)+0xc);
        if(!rigid || !R32(rigid+0x58)) return false;
    }
    auto def=R32(a+0x114);
    for(int j=0;j<3;j++)
        if(!(std::abs(pose.point[j]-G<float>(def+0x30+4*j))<128.f)) return false;
    auto q=XMVectorSet(pose.direction[0],pose.direction[1],pose.direction[2],pose.force);
    XMFLOAT4X4 m;
    XMStoreFloat4x4(&m,XMMatrixRotationQuaternion(XMQuaternionNormalize(q)));
    for(int j=0;j<3;j++) std::memcpy(HostPtr(a+0x70+j*16),m.m[j],12);
    std::memcpy(HostPtr(a+0xa0),pose.point,12);
    if(body){
        // Same collision transform import used by the native body factory.
        auto call=ctx; call.ecx=body; CallGuest(call,0x201c0,{});
        for(auto fn:{0xdc070u,0xdc100u}){
            call=ctx; call.esi=body; CallGuest(call,fn,{0x2f4570});
        }
    }
    return true;
}
static void SyncRestingProps(X86Context ctx,const std::unordered_map<uint32_t,uint32_t>& objects,
                             const std::unordered_map<uint32_t,coop::PropState>& saved,unsigned tick){
    bool host=coop::seat()==1;
    for(auto [key,a]:objects){
        if(!a || PropKey(a)!=key || retiredCoopProp(a)) continue;
        auto it=saved.find(key);
        const auto* target=it==saved.end()?nullptr:&it->second;
        if(!target && (!host || !Displaced(a))) {restingProps.erase(key);continue;}
        coop::PropState current{};
        if(!ReadRestPose(a,key,current)) continue;
        auto& s=restingProps[key];
        auto def=R32(a+0x114);
        bool fresh=s.actor!=a || s.definition!=def || s.tick+1!=tick;
        if(fresh) s={a,def};
        s.tick=tick;
        if(target && SamePose(current,*target,.02f)){
            current.stage=target->stage;
            s.restored=true;s.stable=0;s.sample=current;continue;
        }
        if(target && (!host || !s.restored)){
            // Reapply after streaming, even when the allocator reuses addresses.
            if(!host && s.restored) continue;
            if(RestorePose(ctx,a,*target)){
                s.sample=*target;s.restored=true;
                combatLog("settled restored %x rev %u body %u\n",key,target->stage,!!R32(a+0xb4));
            }
            continue;
        }
        if(!s.sample.key || !SamePose(current,s.sample,.004f)){
            s.sample=current;s.stable=0;continue;
        }
        if(++s.stable<6) continue;
        current.stage=target?uint16_t(target->stage+1):1;
        coop::damageProp(current);
        s.restored=true;s.stable=0;
        combatLog("settled saved %x rev %u\n",key,current.stage);
    }
}
static uint32_t PropPart(uint32_t obj,unsigned part) {
    if(R32(obj)==0x28eca8) return part==0?obj+0x1a0:0;
    if(part>=G<uint8_t>(obj+0x1f5) || !R32(obj+0x1a0) || !R32(obj+0x1a8)) return 0;
    return R32(obj+0x1a0)+part*12;
}
static thread_local bool restoringProp;
static std::unordered_map<uint64_t,float> appliedParts;
static uint64_t PartId(uint32_t key,unsigned part,uint32_t stage) {
    return (uint64_t(key)<<32)|(uint64_t(stage)<<8)|part;
}
// Compare consecutive samples of the same live object only. Losing an
// object or shrinking the part array during streaming is not a break.
struct PropSample {
    uint32_t object{},definition{},table{};
    unsigned tick{};
    std::vector<uint32_t> stages;
    std::vector<float> health;
};
static std::unordered_map<uint32_t,PropSample> propSamples;
static void ObserveParts(uint32_t a,uint32_t key,unsigned tick){
    auto& last=propSamples[key];
    bool multi=R32(a)==0x28ed98;
    auto def=R32(a+0x114),table=PropPart(a,0);
    if(!table) return;
    unsigned count=multi?G<uint8_t>(a+0x1f5):1;
    bool same=last.tick+1==tick && a==last.object && def==last.definition && table==last.table;
    last.object=a;last.definition=def;last.table=table;last.tick=tick;
    // A single impact can both remove panels and advance others to a
    // damaged stage. Native compaction changes indices, so compare stage IDs.
    if(same){
        for(unsigned i=0;i<last.stages.size();++i){
            auto old=last.stages[i];
            if(old>65535 || (i<count && R32(table+12*i+4)==old)) continue;
            bool moved=false;
            for(unsigned j=0;j<count;++j) if(R32(table+12*j+4)==old){moved=true;break;}
            if(moved) continue;
            auto defs=R32(R32(a+0x118)+0x48);
            // Ask the native transition to advance destructible stages
            // instead of deleting their replacement geometry.
            if(defs && (G<uint8_t>(defs+old*0xd0+0x5a)&1))
                coop::damageProp({key,i,0.f,old,1});
            else coop::recordBreak({key,uint16_t(old),uint8_t(i)});
        }
    }
    last.health.resize(count,-1.f);
    last.stages.resize(count,0xffffffff);
    for(unsigned i=0;i<count;i++){
        auto stage=R32(table+12*i+4);
        float hp=G<float>(table+12*i);
        if(same && stage<=65535 && hp==0 && (last.stages[i]!=stage || last.health[i]>0))
            coop::damageProp({key,i,0.f,stage,0});
        last.stages[i]=stage;
        last.health[i]=hp;
    }
}
// Direct script and physics transitions can bypass the damage routines.
template<class Handler>
static void PropTransition(X86Context& ctx,uint8_t* base,Handler native,bool multi) {
    auto a=ctx.eax;
    auto part=multi?R32(ctx.esp+4):0u;
    auto remove=R32(ctx.esp+(multi?8:4))&1u;
    // Preserve the actual native stage change, even when damage
    // triggered it. Zero HP alone does not guarantee a break on reload.
    auto key=!restoringProp && coop::useAlly()?PropKey(a):0;
    auto entry=key?PropPart(a,part):0;
    auto stage=entry?R32(entry+4):0xffffffff;
    if(entry) CacheFx(a,key,part,stage);
    native(ctx,base);
    if(stage<=65535 && R32(entry+4)!=stage) {
        if(part<256 && R32(entry+4)==0xffffffff)
            coop::recordBreak({key,uint16_t(stage),uint8_t(part),bool(remove)});
        else coop::damageProp({key,part,0.f,stage,1u+remove});
        appliedParts[PartId(key,part,stage)]=0.f;
        combatLog("prop transition %x part %u stage %u -> %x remove %u\n",key,part,stage,R32(entry+4),remove);
    }
}
X86_EXTERN_FUNC(__imp__sub_001E3DB0);
X86_FUNC(sub_001E3DB0) { PropTransition(ctx,base,__imp__sub_001E3DB0,false); }
X86_EXTERN_FUNC(__imp__sub_001E4B80);
X86_FUNC(sub_001E4B80) { PropTransition(ctx,base,__imp__sub_001E4B80,true); }
template<class Handler>
static void PropDamage(X86Context& ctx,uint8_t* base,Handler native,uint32_t obj,unsigned part) {
    auto key=!restoringProp && coop::useAlly()?PropKey(obj):0;
    auto entry=key?PropPart(obj,part):0;
    auto before=entry?G<float>(entry):0;
    auto stage=entry?R32(entry+4):0xffffffff;
    if(entry) CacheFx(obj,key,part,stage);
    native(ctx,base);
    if(!entry || !(before>0 && before<=1000000)) return;
    if(stage<=65535 && part<256 && R32(entry+4)==0xffffffff)
        coop::recordBreak({key,uint16_t(stage),uint8_t(part)});
    float after=G<float>(entry);
    if(stage<=65535 && R32(entry+4)==stage && after>=0 && after<before) {
        coop::damageProp({key,part,after,stage,0});
        appliedParts[PartId(key,part,stage)]=after;
        combatLog("prop sent %x type %u part %u %.2f -> %.2f\n",key,R32(obj+0xc4),part,before,after);
    }
}
X86_EXTERN_FUNC(__imp__sub_001E5070);
X86_FUNC(sub_001E5070) {
    PropDamage(ctx,base,__imp__sub_001E5070,ctx.eax,R32(ctx.esp+4));
}
X86_EXTERN_FUNC(__imp__sub_001E8C50);
X86_FUNC(sub_001E8C50) {
    PropDamage(ctx,base,__imp__sub_001E8C50,ctx.esi,0);
}
static void DamagePart(X86Context call,uint32_t obj,unsigned part,float amount) {
    auto bits=std::bit_cast<uint32_t>(amount);
    if(R32(obj)==0x28eca8) {
        call.esi=obj;
        CallGuest(call,0x1e8c50,{bits});
    } else {
        call.eax=obj;
        CallGuest(call,0x1e5070,{part,bits,0});
    }
}
// Treneska preloads the tunnel in the second streaming slot. A player
// can reach the RPG bend without crossing its normal activation volume.
// Request activation only, never evict the unit occupied by the squad.
static void ActivateTreneskaTunnel(X86Context ctx,uint32_t world) {
    if((G<uint8_t>(world+0x5aec)!=1 && !(joinTown && G<uint8_t>(world+0x5aec)==5)) || R32(world+0x5ae0)!=28 ||
       R32(world+0x5af0)!=1 || R32(world+0x5ae8)!=0) return;
    auto tunnel=world+0x5250;
    if(R32(tunnel)!=28 || R32(tunnel+4)!=2 || R32(tunnel+8)!=2 ||
       G<uint8_t>(tunnel+0x38)) return;
    int local=coop::seat();
    for(int seat=1;seat<=4;seat++) {
        coop::Pose pose{};
        if(seat==local) {
            if(coop::spectating()) continue;
            std::memcpy(pose.eye,HostPtr(Player()+0x100),12);
        } else if(!coop::seatPose(seat,pose) || (pose.trigger&coop::Down)) continue;
        float dx=pose.eye[0]+155.f,dz=pose.eye[2]-67.f;
        if(!joinTunnel && !joinTown && !(dx*dx+dz*dz<42.f*42.f && std::abs(pose.eye[1]-11.f)<16.f)) continue;
        ctx.esi=world;
        ctx.ecx=1;
        if(CallGuest(ctx,0x1c7620,{})&255)
            combatLog("tunnel activation requested by P%d\n",seat);
        return;
    }
}
// Static windows use the bitfield tested by 1D3914 and 1D7071, separate
// from damageable props. Part 255 is unreachable for a byte-sized count.
static bool GlassBreak(const coop::BrokenPart& b){
    return b.part==255 && b.stage==0xffff;
}
static void SyncGlass(X86Context ctx,uint32_t obj,const std::unordered_set<uint32_t>& gone,bool shoot,bool audit){
    auto def=R32(obj+0xd0);
    auto table=def?R32(def+0x18):0;
    if(!table) return;
    int count=G<int16_t>(table+4);
    auto panes=R32(table),bits=R32(table+8);
    if(count<=0 || !panes || !bits) return;
    for(int i=0;i<count;i++){
        auto pane=panes+0x70*i;
        // Hash authored corners, never runtime pointers or the changing
        // plane distance (the explosion queue writes -999.9 there).
        uint32_t key=0x474c4153u;
        for(unsigned corner=16;corner<=64;corner+=16)
            for(unsigned j=0;j<12;j+=4) key=(key^R32(pane+corner+j))*16777619u;
        if(!key) key=1;
        auto& byte=G<uint8_t>(bits+i/8);
        unsigned mask=1u<<(i%8);
        if(shoot && (byte&mask) && i<14 && i%3==0 && G<float>(pane+0x18)>60.f &&
           G<float>(pane+0x18)<62.f && G<float>(pane+16)>-11.f && G<float>(pane+16)<-7.f){
            static auto ray=mem::AllocSystem(64,16);
            if(ray){
                std::memset(HostPtr(ray),0,64);
                for(unsigned j=0;j<12;j+=4){
                    float mid=0;
                    for(unsigned c=16;c<=64;c+=16) mid+=G<float>(pane+c+j)*.25f;
                    G<float>(ray+j)=mid+G<float>(pane+j);
                    G<float>(ray+16+j)=mid-G<float>(pane+j);
                }
                auto call=ctx;
                CallGuest(call,0x1d38e0,{obj,ray,0});
                if(!(byte&mask)) combatLog("window shot %x pane %d\n",key,i);
            }
        }
        if(gone.count(key)){
            // Clear only the corresponding bit. No impact audio or shards
            // for a historical hit, even if its unit streams back in later.
            if(byte&mask){
                byte&=uint8_t(~mask);
                if(audit) combatLog("window restored %x pane %d\n",key,i);
            }
        }else if(!(byte&mask)) coop::recordBreak({key,0xffff,255});
        if(audit && !(byte&mask)) combatLog("window absent %x pane %d\n",key,i);
    }
}
static void ApplyProps(X86Context ctx) {
    using Clock=std::chrono::steady_clock;
    static Clock::time_point next{};
    auto now=Clock::now();
    auto world=R32(0x2d45d4);
    if(!world || now<next) return;
    next=now+std::chrono::milliseconds(100);
    if(combatTrace && std::getenv("BLACK_TEST_ASYLUM") && std::getenv("BLACK_TEST_PAD") &&
       G<uint8_t>(world+0x5aec)==4 && R32(world+0x5ae0)==28 && !R32(world+0x5ae8)){
        static bool done=false;
        auto current=R32(world+0x5af0);
        if(!done && current && G<uint8_t>(Player()+0x8f2)==1 && !coop::pendingJoin().mission){
            auto slot=world+((current&1)?0x5250:0x49d0);
            combatLog("asylum test %u next %u %u %u active %u\n",current,R32(slot),R32(slot+4),R32(slot+8),G<uint8_t>(slot+0x38));
            if(current<4 && !advanceUnit) advanceUnit=current+1;
            if(current==4 && R32(slot)==28 && R32(slot+8)==5){
                if(!G<uint8_t>(slot+0x38)){
                    auto call=ctx;call.esi=world;call.ecx=current;
                    CallGuest(call,0x1c7620,{});
                }else done=true;
            }
        }
    }
    if(coop::useAlly() && G<uint8_t>(world+0x5aec)==4 && Player() &&
       !coop::spectating() && !coop::pendingJoin().mission && !advanceUnit && !restoreUnit &&
       !R32(world+0x5ae8) && R32(world+0x5ae0)==28){
        auto current=R32(world+0x5af0);
        float x=G<float>(Player()+0x100);
        if(heldStairs && current!=heldStairs) heldStairs=0;
        auto adjacent=world+((current&1)?0x5250:0x49d0);
        bool ready=R32(adjacent)==28 && R32(adjacent+4)==current+1 && R32(adjacent+8)==current+1;
        bool active=ready && G<uint8_t>(adjacent+0x38);
        if(current>=asylumAdvance) asylumAdvance=0;
        if(current>=asylumActivate || (asylumActivate==current+1 && active)) asylumActivate=0;
        bool pastDoor=current==4 && (heldStairs || active) && x<-336.f;
        // The exit script can be missed if the player crosses a trigger
        // before its unit is ready. Recover through the normal loader.
        const auto landing=coop::asylumLanding(x,G<float>(Player()+0x104),G<float>(Player()+0x108));
        const bool upper=landing==coop::AsylumLanding::Upper;
        const bool lower=landing==coop::AsylumLanding::Lower;
        if(lower && (current==5 || (current==6 && !active)) && AsylumPassage(world,7))
            asylumActivate=7;
        else if(upper && current==5 && !active && !asylumActivate && AsylumPassage(world,6))
            asylumActivate=6;
        if(asylumAdvance || asylumActivate>current+1 || pastDoor){
            // Do not let the stair hold swallow the next room's trigger.
            combatLog("asylum advance %u at %.1f\n",current+1,x);
            advanceUnit=current+1;
            heldStairs=0;
        }else if(asylumActivate==current+1 && ready){
            auto call=ctx;call.esi=world;call.ecx=current;
            CallGuest(call,0x1c7620,{});
            combatLog("asylum replay activation %u\n",current+1);
        }else if(!asylumActivate && ready &&
                 ((current==6 && upper && x>-371.f) ||
                  (current==5 && x>(active ? -321.f : -333.f) && std::abs(G<float>(Player()+0x108)+12.f)<4.f &&
                   std::abs(G<float>(Player()+0x104)-11.65f)<3.f))){
            // Only backtrack at the entrance. Crossing its X coordinate
            // elsewhere in the arena must never evict the exit corridor.
            restoreUnit=current-1;
            if(restoreUnit==4) heldStairs=4;
        }
    }
    if(restoreUnit && !R32(world+0x5ae8) && R32(world+0x5ae0)==28) {
        // Retain the shared unit while the native loader replaces the
        // prefetched unit with the approach that was just unloaded.
        auto slot=world+((restoreUnit&1)?0x49d0:0x5250);
        if(R32(world+0x5af0)!=restoreUnit+1) restoreUnit=0;
        else if(R32(slot)==28 && R32(slot+4)==R32(slot+8)) {
            if(R32(slot+8)!=restoreUnit) {
                combatLog("respawn requesting unit %u instead of %u\n",restoreUnit,R32(slot+8));
                W32(slot+4,restoreUnit);
            } else {
                if(!G<uint8_t>(slot+0x38)) {
                    auto call=ctx;
                    CallGuest(call,0x1eb440,{slot});
                }
                if(G<uint8_t>(slot+0x38)) {
                    W32(world+0x5af0,restoreUnit);
                    G<uint8_t>(world+0x5aee)=(restoreUnit-1)&1;
                    combatLog("respawn restored unit %u\n",restoreUnit);
                    restoreUnit=0;
                }
            }
        }
    }
    // The dead-body camera and its actors live in Dockyard unit 7.
    // Use the regular adjacent-unit loader even for a player far behind.
    if(!dockFinished && G<uint8_t>(world+0x5aec)==6 && !coop::pendingJoin().mission &&
       !failedMission && !coop::endScreen() && R32(world+0x5ae0)==28 && !R32(world+0x5ae8)) {
        auto flags=coop::dockScene();
        auto current=R32(world+0x5af0);
        if(dockCamera && dockPoll.time_since_epoch().count() && now-dockPoll>std::chrono::seconds(1)){
            coop::dockScene(coop::DockDone);
            dockFinished=true;
            dockCamera=0;
        } else if((flags&coop::DockRequest) && !(flags&coop::DockDone) && current && current<7 &&
                  !advanceUnit && !restoreUnit && R32(world+0x5af4) && G<uint8_t>(R32(world+0x5af4)+0x11)>=7) {
            dockMoved=true;
            advanceUnit=current+1;
        }
    }
    if(advanceUnit && !R32(world+0x5ae8) && R32(world+0x5ae0)==28) {
        auto current=R32(world+0x5af0);
        auto slot=world+((advanceUnit&1)?0x49d0:0x5250);
        if(current+1!=advanceUnit) {
            auto neighbor=world+((advanceUnit&1)?0x5250:0x49d0);
            if(current!=advanceUnit || (R32(neighbor)==28 && R32(neighbor+8)==current+1) ||
               current>=G<uint8_t>(R32(world+0x5af4)+0x11)) advanceUnit=0;
        } else if(R32(slot)==28 && R32(slot+4)==advanceUnit && R32(slot+8)==advanceUnit) {
            auto call=ctx;
            if(!G<uint8_t>(slot+0x38)) {
                call.esi=world;call.ecx=current;
                CallGuest(call,0x1c7620,{});
            } else {
                call.ecx=world;
                CallGuest(call,0x1b73b0,{advanceUnit});
            }
        }
    }
    if(activateNeighbor && coop::spectating() && !R32(world+0x5ae8) &&
       R32(world+0x5af0)+1==activateNeighbor && R32(world+0x5ae0)==28) {
        auto slot=world+((activateNeighbor&1)?0x49d0:0x5250);
        if(R32(slot)==28 && R32(slot+4)==activateNeighbor && R32(slot+8)==activateNeighbor &&
           !G<uint8_t>(slot+0x38)) {
            auto call=ctx;
            call.esi=world;call.ecx=activateNeighbor-1;
            if(CallGuest(call,0x1c7620,{})&255)
                combatLog("respawn activating adjacent unit %u\n",activateNeighbor);
        }
    }
    // A squad member can activate the adjacent block while the owner
    // stays behind. Activate the resident block without retiring this one.
    if(!coop::spectating() && !coop::pendingJoin().mission && R32(world+0x5ae0)==28 &&
       !R32(world+0x5ae8) && R32(world+0x5af4)) {
        auto current=R32(world+0x5af0);
        auto adjacent=world+((current&1)?0x5250:0x49d0);
        if(current && current<G<uint8_t>(R32(world+0x5af4)+0x11) &&
           R32(adjacent)==28 && R32(adjacent+4)==current+1 && R32(adjacent+8)==current+1 &&
           !G<uint8_t>(adjacent+0x38)) {
            for(int seat=1;seat<=4;seat++) {
                if(seat==coop::seat()) continue;
                auto snapshot=coop::joinArea(seat);
                auto unit=(snapshot>>16)&255u;
                if(((snapshot>>8)&255u)!=G<uint8_t>(world+0x5aec) ||
                   !(unit==current+1 || (unit==current && (snapshot&0x1000000u)))) continue;
                coop::Pose visitor{};
                if(!coop::seatPose(seat,visitor) || (visitor.trigger&coop::Down)) continue;
                auto call=ctx;
                call.esi=world;call.ecx=current;
                if(CallGuest(call,0x1c7620,{})&255)
                    combatLog("P%d activates neighboring unit %u\n",seat,current+1);
                break;
            }
        }
    }
    ActivateTreneskaTunnel(ctx,world);
    // A respawn or a fast crossing can skip the two narrow script
    // volumes in the tunnel. Advance only the local player's stream.
    if((G<uint8_t>(world+0x5aec)==1 || (joinTown && G<uint8_t>(world+0x5aec)==5)) && R32(world+0x5ae0)==28 && !R32(world+0x5ae8) &&
       !coop::spectating() && Player()) {
        auto main=world+0x49d0, tunnel=world+0x5250;
        float x=G<float>(Player()+0x100),z=G<float>(Player()+0x108);
        auto current=R32(world+0x5af0);
        if(joinTown && current>=2 && (current<townTarget || (current==townTarget && townNextActive))) {
            auto slot=(current&1)?tunnel:main;
            if(R32(slot)==28 && R32(slot+4)==current+1 && R32(slot+8)==current+1 && coop::enemyOwner()) {
                auto call=ctx;
                if(!G<uint8_t>(slot+0x38)) {
                    call.esi=world; call.ecx=current;
                    CallGuest(call,0x1c7620,{});
                } else if(current<townTarget) {
                    call.ecx=world;
                    CallGuest(call,0x1b73b0,{current+1});
                }
            }
        } else if(!joinTown || current==1) {
            if((joinTunnel || joinTown || (x<-225 && z<145 && z>-100)) && R32(tunnel)==28 && R32(tunnel+8)==2 &&
               G<uint8_t>(tunnel+0x38) && R32(main)==28) {
                auto call=ctx;
                if(R32(world+0x5af0)==1 && R32(main+8)==1) {
                    call.ecx=world;
                    CallGuest(call,0x1b73b0,{2});
                    combatLog("tunnel stream requested unit 3\n");
                } else if((joinTunnel || joinTown || x<-252) && R32(world+0x5af0)==2 && R32(main+8)==3 &&
                          R32(main+4)==3 && !G<uint8_t>(main+0x38) && coop::enemyOwner()) {
                    call.esi=world;call.ecx=2;
                    CallGuest(call,0x1c7620,{});
                    combatLog("tunnel stream activated unit 3\n");
                }
            }
        }
    }
    static int ticks=0;
    ++ticks;
    bool test=combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_PROPS") && ticks==30;
    static coop::PropHistory history;
    bool received=coop::readProps(history);
    SyncBarrierActions(ctx,history);
    static std::vector<coop::BrokenPart> broken;
    coop::readBreaks(broken);
    // Zone triggers (1C93EA / 1C8B25) hide scenery in other regions.
    // Orbit and respawn can bypass these triggers. Re-enable nearby
    // draw candidates without changing part damage or the zone ID.
    coop::Pose view{};
    int watched=coop::watching();
    if(!watched || !coop::nextLiving(watched-1,view)) {
        auto player=Player();
        if(!player) return;
        for(int i=0;i<3;i++) view.eye[i]=G<float>(player+0x100+4*i);
    }
    bool audit=combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_BREAKS");
    if(audit && coop::seat()==1 && (ticks==12 || ticks==45)) test=true;
    static std::unordered_set<uint32_t> goneGlass;
    goneGlass.clear();
    for(auto& b:broken) if(GlassBreak(b)) goneGlass.insert(b.key);
    bool glassTest=audit && std::getenv("BLACK_TEST_GLASS");
    static std::unordered_map<uint32_t,uint32_t> objects;
    objects.clear();
    auto obj=R32(world+0x5cb4);
    for(unsigned n=0;obj && n<16384;n++,obj=R32(obj+0xb0)) {
        if(R32(obj)==0x28ea60 && coop::useAlly())
            SyncGlass(ctx,obj,goneGlass,glassTest && ticks==20 && coop::seat()==1,glassTest && ticks%10==0);
        auto type=R32(obj+0xc4);
        if((type==3 || type==4 || type==7) && !G<uint8_t>(obj+0x13d)) {
            float distance2=0;
            for(int i=0;i<3;i++) {
                float delta=G<float>(obj+0xa0+4*i)-view.eye[i];
                distance2+=delta*delta;
            }
            if(distance2<25.f*25.f) G<uint8_t>(obj+0x13d)=1;
        }
        auto key=PropKey(obj);
        if(!key) continue;
        if(combatTrace && key==0x574587e8 && ticks%10==0) {
            auto def=R32(obj+0x114);
            combatLog("door xyz %.2f %.2f %.2f home %.2f %.2f %.2f up %.2f %.2f %.2f hp %.2f phys %x\n",G<float>(obj+0xa0),G<float>(obj+0xa4),G<float>(obj+0xa8),G<float>(def+0x30),G<float>(def+0x34),G<float>(def+0x38),G<float>(obj+0x80),G<float>(obj+0x84),G<float>(obj+0x88),G<float>(obj+0x1a0),R32(obj+0xb4));
        }
        if(!objects.emplace(key,obj).second) objects[key]=0;
    }
    for(auto [key,obj]:objects) if(obj) ObserveParts(obj,key,ticks);
    if(audit && std::getenv("BLACK_TEST_DENSE")){
        bool hit=coop::seat()==1 && ticks==20;
        if(hit || ticks%10==0){
            combatLog("dense tick %d broken %zu props %u\n",ticks,broken.size(),history.count);
            for(auto [key,a]:objects){
                if(!a) continue;
                for(unsigned j=0;j<(R32(a)==0x28ed98?G<uint8_t>(a+0x1f5):1);j++){
                    auto e=PropPart(a,j);
                    if(!e) continue;
                    auto hp=G<float>(e);
                    if(hit && (R32(a)==0x28ed98 || hp<=2) && hp>0 && hp<=5 && R32(e+4)<65536 && j%3!=1){
                        restoringProp=true;
                        DamagePart(ctx,a,j,hp);
                        restoringProp=false;
                    }
                    combatLog("dense %x %u %x %.3f\n",key,j,R32(e+4),G<float>(e));
                }
            }
        }
    }
    if(audit && ticks==10) for(auto [key,obj]:objects)
        combatLog("placement %x vt %x\n",key,obj?R32(obj):0);
    for(auto& [key,p]:pushes) {
        // Streaming can unload an opened door and restore its authored pose.
        if(objects.find(key)==objects.end()) { p={}; continue; }
        if(p.moved) {
            if(p.clearAt==Clock::time_point{}) p.clearAt=now+std::chrono::milliseconds(1400);
            continue;
        }
        auto it=objects.find(key);
        if(it==objects.end() || !it->second || !Displaced(it->second)) continue;
        p.moved=true;
    }
    // Let the impact play, then retire depleted detached obstacles through
    // the native break path. Physics may otherwise wedge them in a doorway.
    for(auto [key,a]:objects) {
        if(!a || R32(a)!=0x28eca8) continue;
        auto it=pushes.find(key);
        if(it==pushes.end() || !it->second.moved || it->second.clearAt==Clock::time_point{} ||
           now<it->second.clearAt) continue;
        auto stage=R32(a+0x1a4);
        if(stage>65535 || G<float>(a+0x1a0)>0 || !appliedParts.count(PartId(key,0,stage))) continue;
        it->second.clearAt=Clock::time_point::max();
        X86Context call=ctx;
        call.eax=a;
        CallGuest(call,0x1e3db0,{1,0});
    }
    if(test) {
        combatLog("prop test count %zu\n",objects.size());
        bool done[2]{};
        for(auto [key,a]:objects) {
            if(!a || key%2!=(audit && ticks==45 ? 1 : coop::seat()-1)) continue;
            auto type=R32(a)==0x28eca8?0:1;
            if(done[type]) continue;
            unsigned count=type?G<uint8_t>(a+0x1f5):1;
            for(unsigned part=0;part<count;part++) {
                auto entry=PropPart(a,part);
                if(!entry || R32(entry+4)>65535) continue;
                auto def=R32(R32(a+0x118)+0x48)+R32(entry+4)*0xd0;
                if(!(G<uint8_t>(def+0x5a)&2)) continue;
                auto hp=G<float>(entry);
                if(!(hp>0 && hp<10000)) continue;
                // Exercise the observer independently of damage callbacks.
                bool bypass=audit && ticks==45;
                restoringProp=bypass;
                DamagePart(ctx,a,part,hp);
                restoringProp=false;
                if(R32(entry+4)!=0xffffffff) continue;
                combatLog("prop fixture %x type %u part %u destroyed\n",key,type+3,part);
                if(bypass) combatLog("observer fixture %x part %u\n",key,part);
                done[type]=true;
                break;
            }
        }
    }
    // A native stage change can detonate immediately. Register old cues
    // before applying damage, even for objects in currently unloaded units.
    if(received) for(unsigned i=0;i<history.count;i++){
        auto& r=history.items[i];
        if(r.transition!=6 || r.part<fxPart || r.part>=fxPart+256 || r.stage>=65536) continue;
        auto& effect=objectFx[EffectKey(r.key,r.part-fxPart,r.stage)];
        if(!r.historical()) {
            if(!effect.spent && !effect.requested) {
                effect.requested=true;
                effect.expires=now+blastWindow;
            }
            continue;
        }
        if(!effect.spent) combatLog("spent prop effect %x part %u stage %u\n",r.key,r.part-fxPart,r.stage);
        effect.spent=true;
        effect.requested=false;
    }
    static std::unordered_map<uint32_t,coop::PropState> saved;
    saved.clear();
    for(unsigned i=0;i<history.count;i++) if(history.items[i].transition==coop::SettledProp)
        saved.emplace(history.items[i].key,history.items[i]);
    // Apply partial damage before terminal changes. Spread native effects
    // over several frames when a late join restores a heavily damaged area.
    unsigned budget=24;
    static unsigned cursor=0;
    for(unsigned i=0;i<history.count+broken.size();i++) {
        coop::PropState terminal{};
        if(i>=history.count){
            if(!budget) break;
            auto b=broken[cursor++%broken.size()];
            if(GlassBreak(b)) continue;
            terminal={b.key,b.part,0.f,b.stage,1u+b.remove};
        }
        auto& r=i<history.count?history.items[i]:terminal;
        if(r.transition==coop::ScriptProp || r.transition==coop::SettledProp) continue;
        if(r.cue() && (r.historical() || r.transition==7)) continue;
        if(!r.key || !(r.health>=0 && r.health<=1000000)) continue;
        auto it=objects.find(r.key);
        if(it==objects.end() || !it->second) continue;
        auto a=it->second;
        if(PropKey(a)!=r.key) continue;
        if(r.transition==6 && r.part>=fxPart && r.part<fxPart+256 && r.stage<65536) {
            unsigned part=r.part-fxPart;
            auto entry=PropPart(a,part);
            if(!entry) continue;
            if(R32(entry+4)==r.stage) CacheFx(a,r.key,part,r.stage);
            continue;
        }
        if(r.part==0xffffffff) {
            if(r.transition==3) {
                auto timer=a+(R32(a)==0x28eca8?0x1c0:0x1ed);
                if(!G<uint8_t>(timer)) G<uint8_t>(timer)=2;
            }
            continue;
        }
        // Removed panels compact the native array. Resolve a moved stage
        // only when it still has exactly one local match.
        auto part=r.part;
        auto entry=PropPart(a,part);
        if(r.stage<=65535 && R32(a)==0x28ed98 && (!entry || R32(entry+4)!=r.stage)) {
            entry=0;
            for(unsigned j=0;j<G<uint8_t>(a+0x1f5);++j) {
                auto candidate=PropPart(a,j);
                if(!candidate || R32(candidate+4)!=r.stage) continue;
                if(entry) {entry=0;break;}
                part=j;
                entry=candidate;
            }
        }
        if(!entry || r.stage>65535 || R32(entry+4)!=r.stage || r.transition>2) continue;
        auto id=PartId(r.key,part,r.stage);
        // A streamed-in replacement can have full health under the same ID.
        float hp=G<float>(entry);
        if(!(hp>=0 && hp<=1000000) || (!r.transition && hp<=r.health+.0001f)) continue;
        if(i>=history.count) --budget;
        CacheFx(a,r.key,part,r.stage);
        restoringProp=true;
        if(r.transition && r.health==0) {
            X86Context call=ctx;
            call.eax=a;
            if(R32(a)==0x28eca8) CallGuest(call,0x1e3db0,{r.transition-1,0});
            else CallGuest(call,0x1e4b80,{part,r.transition-1});
        } else if(hp>r.health) {
            DamagePart(ctx,a,part,hp-r.health);
            // 1E5070 can reject damage on a newly loaded multipart object.
            // Only advance the same live stage if the hit did nothing.
            if(r.health==0 && R32(a)==0x28ed98 && PropKey(a)==r.key &&
               PropPart(a,part)==entry && R32(entry+4)==r.stage && G<float>(entry)==hp &&
               R32(a+0x1a4) && R32(R32(a+0x118)+0x48)) {
                auto def=R32(R32(a+0x118)+0x48)+r.stage*0xd0;
                auto flags=G<uint8_t>(def+0x5a);
                if(flags&3) {
                    auto call=ctx;
                    call.eax=a;
                    CallGuest(call,0x1e4b80,{part,(flags&1)?0u:1u});
                    combatLog("prop retry %x part %u stage %u -> %x\n",r.key,part,r.stage,R32(entry+4));
                }
            }
        }
        if(R32(entry+4)!=r.stage || G<float>(entry)<=r.health+.0001f)
            appliedParts[id]=r.health;
        restoringProp=false;
        combatLog("prop applied %x type %u part %u stage %u -> %x hp %.2f -> %.2f wanted %.2f\n",r.key,R32(a+0xc4),part,r.stage,R32(entry+4),hp,G<float>(entry),r.health);
    }
    if(audit && std::getenv("BLACK_TEST_BARRIER") && ticks==2){
        // Exercise the native unlock action against a live door without
        // needing to progress through an entire scripted encounter.
        auto it=objects.find(0x574587e8);
        static auto node=mem::AllocSystem(80,16);
        if(node && it!=objects.end() && it->second){
            std::memset(HostPtr(node),0,80);
            W32(node,0x28ef58);W32(node+0x20,node+48);W32(node+0x24,node+64);
            G<uint8_t>(node+52)=1;G<uint8_t>(node+56)=4;W32(node+64,it->second);
            G<uint8_t>(it->second+0x13e)=1;
            barrierNodes.push_back(node);
            if(coop::seat()==1){
                auto call=ctx;call.ecx=node;
                CallGuest(call,0x1b4cc0,{0});
            }
        }
    }
    if(audit && std::getenv("BLACK_TEST_BARRIER") && ticks==15 && coop::seat()==1){
        auto it=objects.find(0x574587e8);
        coop::PropState pose{};
        if(it!=objects.end() && it->second && ReadRestPose(it->second,it->first,pose)){
            pose.point[0]+=1.25f;
            if(RestorePose(ctx,it->second,pose)) combatLog("barrier fixture moved\n");
        }
    }
    if(coop::useAlly()) SyncRestingProps(ctx,objects,saved,ticks);
    auto renderer=R32(0x2d1990);
    if(!renderer || !R32(renderer+0x68ae0)) return;
    for(auto& [id,fx]:objectFx) {
        if(!fx.requested || fx.shown || now>=fx.expires) continue;
        auto found=objects.find(uint32_t(id>>32));
        if(found==objects.end() || !found->second || !(fx.asset.a || fx.asset.b)) continue;
        auto obj=found->second;
        if(!G<uint8_t>(obj+0x13d)) continue;
        auto call=ctx;
        call.esi=renderer+0x65690;
        CallGuest(call,0x169960,{fx.asset.a,fx.asset.b,obj,1,8});
        fx.shown=true;
        combatLog("reattach prop effect %x %x %x\n",uint32_t(id>>32),fx.asset.a,fx.asset.b);
    }
}
static void KillEnemy(X86Context call,uint32_t actor) {
    call.eax=R32(0x2d19b0);
    call.ecx=actor;
    G<float>(actor+0x2f0)=0;
    CallGuest(call,0x205b20,{std::bit_cast<uint32_t>(1.f)});
}
// Scripted exits can release an actor without entering a ragdoll factory.
static void Retire(MissionEnemy& e) {
    if(!e.key || e.killed || !coop::controlsEnemies() || !coop::useAlly()) return;
    combatLog("host retire %x state %u\n",e.key,R32(e.actor+0x384));
    coop::retireEnemy(e.key);
    e.killed=true;
}
// The combat channel can go quiet while the area is still loaded. Audit
// native actors independently of shot traffic and the 24-entry death ring.
static void AuditLivingEnemies(X86Context ctx) {
    static LifeClock::time_point nextSample{};
    auto now=LifeClock::now();
    if(now<nextSample || !coop::enemyOwner() || coop::controlsEnemies()) return;
    nextSample=now+std::chrono::milliseconds(250);
    uint32_t keys[coop::EnemyCount]{};
    for(unsigned i=0;i<coop::EnemyCount;++i) {
        auto& e=mission[i];
        if(e.key && TrackedEnemy(e.actor)==&e && !R32(e.actor+0x384)) keys[i]=e.key;
    }
    coop::checkLiving(keys);
    for(unsigned i=0;i<coop::EnemyCount;++i) {
        auto& e=mission[i];
        if(!keys[i] || keys[i]!=e.key || TrackedEnemy(e.actor)!=&e || R32(e.actor+0x384)) continue;
        auto a=e.actor;
        KillEnemy(ctx,a);
        combatLog("audit recovered death %x state %u\n",keys[i],R32(a+0x384));
    }
}
// Coincident collision shapes can produce no separating axis (71CA3).
// 71CE4 subtracts the buffer address unconditionally and uses the result
// as a vector count. Supply a single finite axis for this caller only.
X86_EXTERN_FUNC(__imp__sub_00071770);
X86_FUNC(sub_00071770) {
    auto caller=R32(ctx.esp),out=R32(ctx.esp+4);
    __imp__sub_00071770(ctx,base);
    if(caller==0x71ce4 && coop::useAlly() && out && (!ctx.eax || ctx.eax==out)){
        G<float>(out)=1.f;
        G<float>(out+4)=G<float>(out+8)=G<float>(out+12)=0.f;
        ctx.eax=out+16;
        combatLog("coincident collision axis repaired\n");
    }
}
// Keep the native impact effects, but don't charge the local replay
// again when the area authority has a live hitbox for this life.
X86_EXTERN_FUNC(__imp__sub_001ED990);
X86_FUNC(sub_001ED990) {
    if(coop::useAlly() && !coop::controlsEnemies() && ctx.ecx==Player() &&
       TrackedEnemy(R32(ctx.esp+24))){
        coop::Fight current{};
        if(coop::readFight(current) && current.covers(coop::seat(),aid.life)){
            ctx.esp+=32;
            return;
        }
    }
    __imp__sub_001ED990(ctx,base);
}
static void EnemyImpacts(X86Context ctx,const coop::Fight& f){
    if(coop::controlsEnemies()){
        unsigned mask=0;
        for(unsigned seat=1;seat<=4;seat++){
            if(seat==unsigned(coop::seat()) || !coop::sameArea(seat)) continue;
            coop::Pose peer{};
            auto a=SeatActor(seat);
            if(!a || R32(a+0x384) || !coop::seatPose(seat,peer) || !peer.aid.life ||
               (peer.trigger&coop::Down)) continue;
            auto& hit=enemyDealt[seat-1];
            if(hit.life!=peer.aid.life) hit={peer.aid.life,0};
            mask|=1u<<(seat-1);
        }
        coop::enemyVictims(mask,enemyDealt);
        return;
    }
    unsigned seat=coop::seat(),owner=coop::enemyOwner();
    if(!f.covers(seat,aid.life) || owner<1 || owner>4 || !Player()) return;
    unsigned session=coop::peerSession(owner);
    if(!session) return;
    auto& seen=enemyReceived[owner-1];
    if(enemySession[owner-1]!=session){enemySession[owner-1]=session;seen={};}
    auto next=seen;
    auto amount=next.accept(f.impacts[seat-1],aid.life);
    if(!amount || localFallen || coop::spectating() || failedMission) return;
    static uint32_t point=mem::AllocSystem(16,16);
    if(!point) return;
    auto p=Player();
    std::memcpy(HostPtr(point),HostPtr(p+0x100),12);
    G<float>(point+12)=1;
    ctx.esi=p;
    float damage=std::min(2400.f,float(amount)/256.f);
    auto before=G<float>(p+0x2f0);
    if(!(before>0) || R32(p+0x384)) return;
    // A later scripted guard belongs to the game. Don't bypass it or
    // accumulate protected hits to replay when the sequence ends.
    if(G<uint8_t>(p+0x8f2)){
        combatLog("script protected P%u from %.2f\n",seat,damage);
        seen=next;
        return;
    }
    CallGuest(ctx,0x1ed1e0,{point,std::bit_cast<uint32_t>(damage)});
    if(G<float>(p+0x2f0)>=before && !localFallen && !coop::spectating()) return;
    seen=next;
    combatLog("enemy received P%u %.2f total %u hp %.2f\n",seat,damage,seen.total,G<float>(p+0x2f0));
}
static void ApplyFight(X86Context ctx) {
    coop::Fight f{};
    if(!coop::enemyOwner()) return;
    if(coop::controlsEnemies()) {
        EnemyImpacts(ctx,f);
        // Publish all live actors together, including scripted soldiers
        // without a node and survivors of a streamed area handoff.
        coop::Encounter live[coop::EnemyCount]{};
        for(auto& e:mission) if(e.key && !e.killed) {
            if(TrackedEnemy(e.actor)!=&e || R32(e.actor+0x384)) Retire(e);
            else live[&e-mission]={e.node,e.spawn,e.wave,e.spawnHigh};
        }
        coop::publishEncounters(live);
        // Guest-to-host enemy slots carry cumulative hit damage by spawn.
        // Repeated or reordered snapshots cannot charge the same hit twice.
        coop::Combat hits{};
        for(int source=1;source<=4;source++) if(coop::sameArea(source) && coop::readCombat(hits,source)) for(auto& h:hits.enemies) {
            if(!h.key || !(h.health>0 && h.health<=100000)) continue;
            for(auto& e:mission) {
                if(e.key!=h.key || !TrackedEnemy(e.actor) || e.killed || R32(e.actor+0x384)) continue;
                auto& hp=G<float>(e.actor+0x2f0);
                auto& applied=e.appliedDamage[source-1];
                float delta=h.health-applied;
                if(!(delta>0 && hp>0 && hp<=1000)) break;
                applied=h.health;
                combatLog("host hit %x damage %.2f hp %.2f P%d\n",e.key,delta,hp,source);
                e.attacker=source;
                if(delta>=hp) KillEnemy(ctx,e.actor);
                else hp-=delta;
                break;
            }
        }
        if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_CLEARED_WAVE")){
            static bool cleared=false;
            for(auto& e:mission) if(!cleared && e.spawn==0x5039c59a && !e.killed &&
               TrackedEnemy(e.actor) && !R32(e.actor+0x384)){
                cleared=true;
                combatLog("fixture clear %x remaining %u\n",e.key,coop::waveProgress(e.node,e.spawn).remaining);
                KillEnemy(ctx,e.actor);
                break;
            }
        }
        static int test=0;
        if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_FIGHT")) {
            ++test;
            int delay=std::getenv("BLACK_TEST_MISS_DEATH")?360:0;
            if(test==60+delay || test==120+delay) for(auto e:mission) if(TrackedEnemy(e.actor) && !R32(e.actor+0x384)) {
                combatLog("fixture %d %x\n",test,e.key);
                if(test==60+delay) KillEnemy(ctx,e.actor);
                else Detonate(ctx,{0,3,{G<float>(e.actor+0xa0),G<float>(e.actor+0xa4)+.4f,G<float>(e.actor+0xa8)},{0,1,0},6.5f,364,0x5e980000,0,1,0,0,0x6855dd90});
                break;
            }
        }
        return;
    }
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_P2")) {
        static unsigned ticks=0;
        if(++ticks>=120 && ticks<=480 && ticks%15==0) {
            auto gun=R32(Player()+0x29c);
            if(gun && R32(gun+0xf4)) for(auto& e:mission) {
                if(!TrackedEnemy(e.actor) || R32(e.actor+0x384)) continue;
                static auto ray=mem::AllocSystem(32,16);
                std::memset(HostPtr(ray),0,32);
                std::memcpy(HostPtr(ray),HostPtr(e.actor+0xa0),12);
                G<float>(ray+4)+=.95f;
                G<float>(ray+8)-=1.2f;
                G<float>(ray+24)=1;
                auto call=ctx; call.ecx=ray; call.edx=R32(0x2d12d0);
                combatLog("fixture shot %x\n",e.key);
                CallGuest(call,0x1db7b0,{R32(gun+0xf4),ray+16,std::bit_cast<uint32_t>(60.f),std::bit_cast<uint32_t>(144.f),0});
                break;
            }
        }
    }
    // Even if a combat packet is lost, reconcile the independent roster.
    // readFight leaves the zero-initialized events untouched on timeout.
    coop::readFight(f);
    // Process a recovered burst in host order, even across ring wrap.
    // A missing gun may still be loading. Leave that shot pending until
    // its record is ready or the host expires it from the snapshot.
    std::sort(std::begin(f.shots),std::end(f.shots),[](auto a,auto b){return a.id<b.id;});
    for(auto& shot:f.shots) {
        auto& seen=seenShot[shot.id%coop::VolleyCount];
        if(!shot.id || seen==shot.id) continue;
        for(auto& e:mission) {
            auto a=e.actor;
            if(e.key!=shot.key || !TrackedEnemy(a) || R32(a+0x384)) continue;
            auto gun=R32(a+0x29c);
            if(!gun || R32(gun+0xf0)!=a) continue;
            auto record=R32(gun+0xf4);
            if(!record || R32(record+4)!=gun) continue;
            seen=shot.id;
            std::copy_n(shot.aim,3,replayAim);
            replayEnemy=true;
            X86Context call=ctx;
            CallGuest(call,0x1dbd50,{record});
            replayEnemy=false;
            combatLog("remote shot %x id %u\n",e.key,shot.id);
            break;
        }
    }
    for(auto& e:mission) {
        auto a=e.actor;
        if(TrackedEnemy(a)!=&e || R32(a+0x384)) continue;
        bool expired=e.absent.expired({e.node,e.spawn,e.wave});
        coop::Encounter live{};
        if(authorityTest) coop::encounter(e.node,live,[&](const coop::Encounter& item) {
            return item.spawn==e.spawn && item.wave==e.wave;
        });
        bool retired=coop::retiredEnemy(e.key);
        static bool dropped=false;
        if(authorityTest && e.key==0x5039cbd3) retired=false;
        if(authorityTest && !dropped && e.key==0x5039c59a && live.spawn==e.spawn && R32(0x2d1980)) {
            dropped=true;
            auto call=ctx;
            CallGuest(call,0x1da1a0,{R32(0x2d1980),a});
            combatLog("fixture local release %x state %u\n",e.key,R32(a+0x384));
            continue;
        }
        if(!e.killed && R32(0x2d1980) && (retired || expired)) {
            if(expired) combatLog("roster release %x\n",e.key);
            auto call=ctx;
            // State 3 leaves the mesh and collision in the level. Release
            // through the same actor manager that recycles script exits.
            CallGuest(call,0x1da1a0,{R32(0x2d1980),a});
            // A failed native release is still a live proxy. Retry on
            // subsequent confirmation rather than permanently skipping it.
            e.killed=R32(a+0x384)!=0 || R32(a+0x374)!=e.serial;
            combatLog("guest retire %x state %u\n",e.key,R32(a+0x384));
            continue;
        }
        for(auto& d:f.dead) if(d.key==e.key && d.id && seenDeath[d.id%24]!=d.id) {
            bool pending=false;
            for(auto& shot:f.shots)
                if(shot.key==e.key && shot.id && seenShot[shot.id%coop::VolleyCount]!=shot.id) pending=true;
            if(pending) break;
            seenDeath[d.id%24]=d.id;
            if(!R32(a+0x384)) {
                KillEnemy(ctx,a);
                combatLog("remote death %x state %u\n",e.key,R32(a+0x384));
            }
            break;
        }
    }
}
static uint32_t SelectedTarget(uint32_t brain) {
    auto selected=R32(brain+0x280),world=R32(0x2d1988);
    if(selected>=3 || !world) return 0;
    auto slot=R32(brain+0x160+selected*0x60);
    if(slot>=32 || R32(world+0xfb0+slot*12)) return 0;
    return R32(world+0xfb4+slot*12);
}
// Spectating keeps the first-person controller alive at one HP. Native
// perception can't distinguish that controller from a living player.
static bool InactivePlayer(uint32_t actor) {
    auto seat=ActorSeat(actor);
    if(!seat) return false;
    if(seat==unsigned(coop::seat()))
        return localFallen || coop::spectating() || coop::joiningInOrbit();
    return !coop::sameArea(seat) || !coop::remoteSoldierReady(seat);
}
// Hearing, damage and scripted alerts also insert targets without running
// the visibility scan. Reject them at the shared native table entrance.
X86_EXTERN_FUNC(__imp__sub_001A7930);
X86_FUNC(sub_001A7930) {
    if(coop::useAlly() && coop::controlsEnemies() && R32(kWorld)) {
        auto world=R32(0x2d1988), table=R32(ctx.esp+4), slot=R32(ctx.esp+8);
        if(world && table && slot<32 && !R32(world+0xfb0+12*slot) &&
           InactivePlayer(R32(world+0xfb4+12*slot))) {
            auto brain=R32(table+0x130);
            if(brain && table==brain+0x160 && TrackedEnemy(R32(brain+0x8c))) {
                ctx.eax=0xffffffffu;
                ctx.esp+=16; // native no-candidate result, ret 0x0C
                return;
            }
        }
    }
    __imp__sub_001A7930(ctx,base);
}
static void ForgetInactivePlayers(X86Context ctx,uint32_t brain,MissionEnemy& enemy) {
    auto world=R32(0x2d1988), table=brain+0x160;
    if(!world || R32(table+0x130)!=brain || R32(brain+0x8c)!=enemy.actor) return;
    for(unsigned i=0;i<3;i++) {
        auto entry=table+i*0x60, slot=R32(entry);
        if(slot>=32 || R32(world+0xfb0+12*slot)) continue;
        auto actor=R32(world+0xfb4+12*slot);
        if(!InactivePlayer(actor)) continue;
        // Native removal releases the aim action, visibility and slot mask
        // together. Clearing just the selected index leaves the gun firing.
        auto call=ctx;
        call.eax=entry;
        call.edx=table;
        CallGuest(call,0x1a7810,{});
        if(enemy.rocketTarget==actor) {
            enemy.rocketTarget=0;
            enemy.rocketSince=enemy.rocketSeen={};
        }
        combatLog("forget inactive target %x seat %u\n",enemy.key,ActorSeat(actor));
    }
}
// Tower and scripted brains can omit the usual squad scan. Keep the
// native visibility test and threat table, including their three-slot cap.
static void OfferPlayers(X86Context original,uint32_t brain,MissionEnemy* enemy,const uint32_t (&targets)[4]) {
    if(R32(brain+0x700)!=brain) return;
    enemy->lastSight=LifeClock::now();
    enemy->seesGuest=false;
    static auto result=mem::AllocSystem(16,16);
    for(auto actor:targets) if(actor && result) {
        auto sight=original;

        sight.edi=brain+0x700;
        sight.eax=result;
        CallGuest(sight,0x19fcd0,{actor});
        if(!G<uint8_t>(result+4)) continue;
        enemy->seesGuest=true;
        if(SelectedTarget(brain)==actor) {
            auto now=LifeClock::now();
            if(enemy->rocketTarget!=actor || now-enemy->rocketSeen>std::chrono::milliseconds(450))
                enemy->rocketSince=now;
            enemy->rocketTarget=actor;
            enemy->rocketSeen=now;
        }
        auto filter=R32(brain+0x28c);
        auto call=original;

        call.ecx=brain+0x160;
        if(filter==1 || filter==2) W32(brain+0x28c,0);
        auto candidate=CallGuest(call,0x1a7bd0,{actor,1});
        if(filter==1 || filter==2) W32(brain+0x28c,filter);
        if(candidate<3) G<uint8_t>(brain+0x160+candidate*0x60+7)=1;
    }
}
// Native first-contact scan walks four world actor slots before scoring.
// Expose the guest only for the duration of this enemy's perception pass.
X86_EXTERN_FUNC(__imp__sub_001AD440);
X86_FUNC(sub_001AD440) {
    auto world=R32(0x2d1988);
    if(!world || !coop::controlsEnemies() || !coop::useAlly())
        return __imp__sub_001AD440(ctx,base);
    auto brain=R32(R32(ctx.esp+4));
    auto enemy=brain?TrackedEnemy(R32(brain+0x8c)):nullptr;
    if(!enemy) return __imp__sub_001AD440(ctx,base);
    ForgetInactivePlayers(ctx,brain,*enemy);

    // Preserve the native squad. Fill vacant scan slots, then scan any
    // overflow separately without dropping an existing friendly NPC.
    auto slots=world+0x22974;
    uint32_t saved[4],scan[4],overflow[4]{},targets[4]{};
    std::memcpy(saved,HostPtr(slots),16);
    for(unsigned i=0;i<4;i++) scan[i]=InactivePlayer(saved[i])?0:saved[i];
    unsigned count=0;
    for(unsigned seat=1;seat<=4;seat++) {
        if(seat==unsigned(coop::seat()) || !coop::sameArea(seat)) continue;
        auto actor=SeatActor(seat);
        if(!actor || !coop::remoteSoldierReady(seat)) continue;
        targets[seat-1]=actor;
        if(std::find(scan,scan+4,actor)!=scan+4) continue;
        auto freeSlot=std::find(scan,scan+4,0u);
        if(freeSlot!=scan+4) *freeSlot=actor;
        else overflow[count++]=actor;
    }
    auto original=ctx;
    std::memcpy(HostPtr(slots),scan,16);
    __imp__sub_001AD440(ctx,base);
    if(count) {
        std::memcpy(HostPtr(slots),overflow,16);
        auto extra=original;
        __imp__sub_001AD440(extra,base);
    }
    std::memcpy(HostPtr(slots),saved,16);
    original.esp=ctx.esp;
    OfferPlayers(original,brain,enemy,targets);
}
// The native scorer gives the current target 50 points. Let a clearly
// closer visible player overcome that lead without replacing AI decisions.
X86_EXTERN_FUNC(__imp__sub_00193CF0);
X86_FUNC(sub_00193CF0) {
    auto entry=ctx.edi, table=R32(ctx.esp+4);
    __imp__sub_00193CF0(ctx,base);
    if(!coop::controlsEnemies() || !coop::useAlly() || !table || !entry ||
       !G<uint8_t>(entry+6) || !R32(kWorld)) return;
    auto brain=R32(table+0x130),pool=R32(0x2d1988),slot=R32(entry);
    if(!brain || table!=brain+0x160 || !pool || slot>=32 || R32(pool+0xfb0+12*slot)) return;
    auto enemy=R32(brain+0x8c), actor=R32(pool+0xfb4+12*slot);
    if(!enemy || !actor || !TrackedEnemy(enemy) || R32(enemy+0x39c)!=1 || !ActorSeat(actor) ||
       R32(actor+0x384)) return;
    float squared=0;
    for(unsigned i=0;i<3;i++) {
        float d=G<float>(actor+0xa0+4*i)-G<float>(enemy+0xa0+4*i);
        squared+=d*d;
    }
    // A four metre gap offsets the native lock bonus. Preserve long-range
    // scoring, last-known positions, recent damage and scripted priorities.
    if(squared<400.f) G<float>(entry+12)+=12.5f*(20.f-std::sqrt(squared));
}
// Use the native player weight for every live guest.
X86_EXTERN_FUNC(__imp__sub_00185F10);
X86_FUNC(sub_00185F10) {
    if(R32(ctx.esp)==0x194162 && coop::controlsEnemies() && coop::useAlly() && R32(kWorld) && ActorSeat(ctx.eax)>=2)
        ctx.eax=Player();
    __imp__sub_00185F10(ctx,base);
}
// A grenade clip calls into the thrower's action stack. Guest brains
// have no action stack. The host sends the resulting blast separately.
X86_EXTERN_FUNC(__imp__sub_001804A0);
X86_FUNC(sub_001804A0) {
    if(coop::useAlly() && !coop::controlsEnemies() && TrackedEnemy(R32(R32(ctx.esp+12)))) {
        ctx.esp+=4;
        return;
    }
    __imp__sub_001804A0(ctx,base);
}
// Resolve clip names against the local soldier's own animation bank.
static void RequestClip(X86Context call,uint32_t ac,const char* name,int layer) {
    if(!name[0] || name[12] || !R32(ac+0x50)) return;
    for(int i=0;i<12 && name[i];i++)
        if(!(name[i]>='A' && name[i]<='Z') && !(name[i]>='0' && name[i]<='9') && name[i]!='_') return;
    if(ReadCString(ac+0x76+layer*13,13)==name) return;
    if(ReadCString(ac+0x5c+layer*13,13)==name) return;
    static uint32_t buf=mem::AllocSystem(16,16);
    std::memcpy(HostPtr(buf),name,13);
    call.eax=ac;
    CallGuest(call,0x17e130,{buf});
}
static void MatchPerformance(X86Context ctx,uint32_t ac) {
    auto a=R32(ac);
    auto e=TrackedEnemy(a);
    if(!e || !coop::useAlly() || R32(a+0x384) || R32(a+0x328)!=ac || !R32(ac+0x54)) return;
    if(coop::controlsEnemies()) {
        coop::Performance state{e->key,e->spawn,e->wave};
        std::memcpy(state.lower,HostPtr(ac+0x5c),12);
        std::memcpy(state.upper,HostPtr(ac+0x69),12);
        coop::publishPerformance(unsigned(e-mission),state);
        return;
    }
    coop::Performance state{};
    if(!coop::readPerformance(e->key,e->spawn,state)) return;
    if(state.key!=e->key) return;
    RequestClip(ctx,ac,state.lower,0);
    RequestClip(ctx,ac,state.upper,1);
}
// A distant host can leave the RPG soldier tracking a visible guest
// indefinitely in the standing idle. Only recover that stalled state.
static void CheckLauncher(X86Context call,MissionEnemy& e,uint32_t target) {
    auto now=LifeClock::now();
    if(!target || target!=e.rocketTarget || now-e.rocketSeen>std::chrono::milliseconds(200) ||
       now-e.rocketSince<std::chrono::seconds(5) || now-e.lastRocket<std::chrono::seconds(8)) return;
    auto ac=R32(e.actor+0x328),gun=R32(e.actor+0x29c);
    if(!ac || !gun || R32(gun+0xf0)!=e.actor || ReadCString(ac+kAnimName,13)!="SH_RPG_S_001") return;
    auto record=R32(gun+0xf4);
    if(!record || R32(record)!=3 || R32(record+4)!=gun || !R32(record+12)) return;
    coop::Pose pose{};
    unsigned seat=ActorSeat(target);
    if(!seat || seat==unsigned(coop::seat()) || !coop::seatPose(seat,pose) || (pose.trigger&coop::Down)) return;
    float dx=pose.eye[0]-G<float>(e.actor+0xa0), dz=pose.eye[2]-G<float>(e.actor+0xa8);
    float range=std::hypot(dx,dz);
    if(!(range>=18 && range<=85 && dx*G<float>(e.actor+0x90)+dz*G<float>(e.actor+0x98)>.95f*range)) return;
    float saved[4];
    std::memcpy(saved,HostPtr(gun+16),16);
    std::memcpy(HostPtr(gun+16),pose.eye,12);
    G<float>(gun+20)-=.27f;
    G<float>(gun+28)=1;
    call.ebx=record;
    e.lastRocket=now;
    combatLog("rocket recover %x P%u range %.2f\n",e.key,seat,range);
    CallGuest(call,0x1e8540,{});
    std::memcpy(HostPtr(gun+16),saved,16);
}
static void SyncEnemy(X86Context ctx,uint32_t actor) {
    auto record=coop::useAlly()?TrackedEnemy(actor):nullptr;
    if (!record || R32(actor+0x384)) return;
    auto &e=*record;
    auto index=unsigned(&e-mission);
    if(e.killed) return;
    auto &hp=G<float>(actor+0x2f0);
    if(!(hp>0 && hp<=1000)) return;
    auto brain=R32(actor+0x324);
    if(brain && coop::controlsEnemies()) {
        // Scripted enemies can skip the first-contact scan entirely.
        ForgetInactivePlayers(ctx,brain,e);
        if(LifeClock::now()-e.lastSight>std::chrono::milliseconds(220) &&
           R32(actor+0x39c)==1 && R32(brain+0x8c)==actor) {
            uint32_t targets[4]{};
            for(unsigned seat=1;seat<=4;seat++) {
                if(seat==unsigned(coop::seat()) || !coop::sameArea(seat)) continue;
                auto peer=SeatActor(seat);
                if(peer && !R32(peer+0x384) && coop::remoteSoldierReady(seat))
                    targets[seat-1]=peer;
            }
            OfferPlayers(ctx,brain,&e,targets);
        }
        auto target=SelectedTarget(brain);
        unsigned seat=ActorSeat(target);
        if(seat && seat!=unsigned(coop::seat())) CheckLauncher(ctx,e,target);
        coop::publishIntent(index,{e.key,seat,G<float>(brain+0x14),G<float>(brain+0x1c)});
        static unsigned prev[coop::EnemyCount]{};
        if(target!=prev[index]) combatLog("target %x -> %x seat %u\n",e.key,target,seat);
        prev[index]=target;
    }
    float* feet=&G<float>(actor+0xa0);
    if (coop::controlsEnemies()) {
        coop::publishEnemy(index,{e.key,{feet[0],feet[1],feet[2]},hp});
        return;
    }
    coop::Combat data{};
    if (!coop::readCombat(data,coop::enemyOwner())) return;
    for (auto& r:data.enemies) {
        if (r.key!=e.key || !(r.health>0 && r.health<=1000 && hp>0 && hp<=1000)) continue;
        float d[3], dist=0;
        for(int i=0;i<3;i++) { d[i]=r.feet[i]-feet[i]; dist+=d[i]*d[i]; }
        if (!(dist<1000000)) continue;
        static int samples=0;
        if (++samples%300==1) combatLog("sync %x dist %.3f hp %.1f -> %.1f\n",e.key,std::sqrt(dist),hp,r.health);
        for (uint32_t offset:{0x20u,0xa0u,0x100u,0x190u,0x210u,0x220u,0x230u})
            for(int i=0;i<3;i++) G<float>(actor+offset+4*i)+=d[i];
        hp=r.health;
        break;
    }
}
// The starting pistol and SPAS-12 have different first-person reload clips.
// Map the whole shell sequence to one native upper-body reload request.
static bool RemoteReload(const coop::Pose& peer) {
    if(peer.equipped&coop::Reloading) return true;
    switch (peer.clip) {
    case 0xee85dd38: // FP_gk1_S_101 (suppressed pistol)
    case 0x6dd7e9d1: // FP_P_S_101
    case 0x317ef3ec: // FP_SG_S_180
    case 0x881f3efe: // FP_SG_S_502
    case 0x337ef712: // FP_SG_S_182
        return true;
    default: return false;
    }
}
// Count individual native hits before health snapshots can combine a burst.
static uint16_t localHeavyHitSerial{};
X86_EXTERN_FUNC(__imp__sub_001ED1E0);
X86_FUNC(sub_001ED1E0) {
    auto player=ctx.esi;
    bool local=coop::useAlly() && player && player==Player();
    float before=local ? G<float>(player+0x2f0) : 0.f;
    __imp__sub_001ED1E0(ctx,base);
    if(local && before-G<float>(player+0x2f0)>=120.f && G<float>(player+0x2f0)>0)
        ++localHeavyHitSerial;
}
struct HandAction {
    uint32_t life=0,spare=0,throwId=0;
    LifeClock::time_point swap{},toss{};
    static float age(LifeClock::time_point start) {
        return start==LifeClock::time_point{}?10.f:std::chrono::duration<float>(LifeClock::now()-start).count();
    }
    void observe(const coop::Pose& peer,unsigned held) {
        auto other=coop::backWeapon(peer),id=coop::tossSerial(peer);
        if(!life || life!=peer.aid.life || (peer.trigger&coop::Down)) {
            swap=toss={};
        } else if(id!=throwId) {
            swap={};toss=LifeClock::now();
        } else if(spare && other!=spare && other==held) {
            toss={};swap=LifeClock::now();
        }
        life=peer.aid.life;spare=other;throwId=id;
    }
    static constexpr float handoff=.36f,swapEnd=.82f;
    bool reaching() const {return age(swap)<handoff;}
    float swapWeight() const {
        float t=age(swap);
        // Hold the grip across the frame where the native socket changes.
        constexpr float hold=.025f;
        float k=std::clamp(std::min(t/(handoff-hold),(swapEnd-t)/(swapEnd-handoff-hold)),0.f,1.f);
        return k*k*(3.f-2.f*k);
    }
};
struct PeerAnimation {
    HandAction hands;
    float health=0;
    bool flinch=false, reloading=false;
    uint16_t heavyHitSerial=0;
    bool heavyHit=false;
    unsigned lightHits=0;
    LifeClock::time_point recoil{},lastHeavy{};
    std::chrono::steady_clock::time_point nextFlinch{},lastFlash{};
    uint32_t round=0;
};
static PeerAnimation animations[5]{};
X86_EXTERN_FUNC(__imp__sub_0017F270);
X86_FUNC(sub_0017F270) {
    auto actor=ctx.eax-0x32c;
    int extra=extraSeat(actor);
    if (actor && coop::useAlly() && (extra || (actor==netActor && R32(actor+0x374)==netSerial &&
        R32(actor+0x324)==netBrain)) && ctx.ecx==R32(actor+0x328)) {
        auto& state=animations[ActorSeat(actor)];
        auto& reloading=state.reloading;
        auto& nextFlinch=state.nextFlinch;
        coop::Pose peer{};
        bool active=(extra?coop::seatPose(extra,peer):coop::remotePose(peer,0)) && RemoteReload(peer);
        if (active && !reloading) {
            X86Context call=ctx;
            static uint32_t request=mem::AllocSystem(32,16);
            std::memset(HostPtr(request),0,32);
            W32(request,10);
            call.eax=request;
            __imp__sub_0017F270(call,base);
            combatLog("remote reload %x queued %x clip %s\n",peer.clip,R32(ctx.ecx+0x94),ReadCString(ctx.ecx+0x83,13).c_str());
        }
        reloading=active;
        auto now=std::chrono::steady_clock::now();
        if(state.flinch && now>=nextFlinch && !(peer.trigger&coop::Down)) {
            // Keep minor hits additive so they don't cancel locomotion or reloads.
            if(!state.heavyHit || active || now-state.lastHeavy<std::chrono::seconds(2)) {
                ++state.lightHits;
                state.recoil=now;
                combatLog("light flinch hp %.1f hit %u\n",state.health,state.lightHits);
                nextFlinch=now+std::chrono::milliseconds(180);
            } else {
                state.lightHits=0;
                state.recoil={};
                state.lastHeavy=now;
                // Nonlethal damage dispatch at 1DFC0C. Animation only, no damage replay.
                static auto reaction=mem::AllocSystem(32,16);
                std::memset(HostPtr(reaction),0,32);
                W32(reaction,5);
                W32(reaction+4,0x2b);
                auto call=ctx;
                call.eax=reaction;
                __imp__sub_0017F270(call,base);
                nextFlinch=now+std::chrono::milliseconds(260);
                combatLog("flinch hp %.1f queued %s %s\n",state.health,ReadCString(ctx.ecx+0x76,13).c_str(),ReadCString(ctx.ecx+0x83,13).c_str());
            }
        }
        state.flinch=false;
    }
    __imp__sub_0017F270(ctx,base);
}
namespace pistolPose {
struct Vec {
    float x,y,z;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(float k) const { return {x*k,y*k,z*k}; }
    float dot(Vec b) const { return x*b.x+y*b.y+z*b.z; }
    Vec cross(Vec b) const { return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x}; }
};
static Vec read(uint32_t at) {
    Vec result;
    std::memcpy(&result,HostPtr(at),12);
    return result;
}
// Rotate the entire downstream chain about a joint in model space.
// Keep the skinning matrices orthogonal and preserve the animation's bone lengths.
static void bend(uint32_t pose, unsigned joint, Vec target) {
    Vec pivot=read(pose+64*joint+48);
    Vec axis=read(pose+64*(joint+2)+48)-pivot;
    float length=std::sqrt(axis.dot(axis));
    if (!(length>.15f && length<.45f)) return;
    axis=axis*(1/length);
    float targetLength=std::sqrt(target.dot(target));
    if(!(targetLength>.0001f)) return;
    target=target*(1/targetLength);
    Vec v=axis.cross(target);
    float denom=1+axis.dot(target);
    if (denom<.001f) return;
    for(unsigned bone=joint;bone<=24;bone+=2) {
        for(unsigned row=0;row<4;row++) {
            uint32_t at=pose+64*bone+16*row;
            Vec origin=row==3?pivot:Vec{};
            Vec p=read(at)-origin;
            Vec q=origin+p+v.cross(p)+v.cross(v.cross(p))*(1/denom);
            std::memcpy(HostPtr(at),&q,12);
        }
    }
}
}
// The 25-bone soldier palette interleaves spine joints with leg joints.
// Rotate the freshly evaluated upper body as a unit so hands and weapon follow.
static void LightHitPose(uint32_t pose,const PeerAnimation& hit,const coop::Pose& peer) {
    using namespace pistolPose;
    float age=std::chrono::duration<float>(LifeClock::now()-hit.recoil).count();
    // Additive co-op clip in seconds and radians. Mirror the roll on
    // successive impacts, then ease through a small counter-motion.
    struct Key { float time,angle; };
    static constexpr Key lightHit[]={{0,0},{.078f,.39f},{.135f,.32f},
                                     {.28f,-.045f},{.38f,0}};
    if(age<0 || age>=lightHit[4].time || (peer.trigger&coop::Down)) return;
    unsigned i=1;
    while(age>lightHit[i].time) ++i;
    auto a=lightHit[i-1], b=lightHit[i];
    float t=(age-a.time)/(b.time-a.time);
    float angle=a.angle+(b.angle-a.angle)*t*t*(3.f-2.f*t);
    float len=std::hypot(peer.aim[0],peer.aim[2]);
    if(!(len>.01f)) return;
    Vec forward{peer.aim[0]/len,0,peer.aim[2]/len};
    Vec right{forward.z,0,-forward.x};
    Vec axis=right*(-.8f)+forward*((hit.lightHits&1)?.6f:-.6f);
    float c=std::cos(angle),sn=std::sin(angle);
    Vec waist=read(pose+64*8+48);
    for(int j : {11,14,15,16,17,18,19,20,21,22,23,24}) {
        for(int row=0;row<4;++row) {
            auto at=pose+64*j+16*row;
            Vec pivot=row==3?waist:Vec{};
            Vec v=read(at)-pivot;
            Vec out=pivot+v*c+axis.cross(v)*sn+axis*(axis.dot(v)*(1.f-c));
            std::memcpy(HostPtr(at),&out,12);
        }
    }
}
// Solve a wrist position in the plane of the preferred elbow direction.
static bool SolveArm(pistolPose::Vec upper,pistolPose::Vec lower,pistolPose::Vec target,
                     pistolPose::Vec pole,pistolPose::Vec& elbow,pistolPose::Vec& forearm) {
    using namespace pistolPose;
    const float a=std::sqrt(upper.dot(upper)), b=std::sqrt(lower.dot(lower));
    const float length=std::sqrt(target.dot(target));
    if(!(a>.15f && a<.45f && b>.15f && b<.45f && length>.05f)) return false;
    const Vec axis=target*(1.f/length);
    const Vec side=pole-axis*axis.dot(pole);
    float sideLen=std::sqrt(side.dot(side));
    if(!(sideLen>.001f)) return false;
    float d=std::clamp(length,std::abs(a-b)+.001f,a+b-.001f);
    float along=(a*a-b*b+d*d)/(2*d);
    elbow=axis*along+side*(std::sqrt(std::max(0.f,a*a-along*along))/sideLen);
    forearm=axis*d-elbow;
    return true;
}
// The native soldier aims from low ready. Lift both wrists together,
// keeping the firing socket orientation and each arm's two segment lengths.
static void AimArm(uint32_t pose,unsigned shoulder,pistolPose::Vec lift,pistolPose::Vec pole={}) {
    using namespace pistolPose;
    const auto wrist=pose+64*(shoulder+4);
    const Vec start=read(pose+64*shoulder+48);
    const Vec upper=read(pose+64*(shoulder+2)+48)-start;
    const Vec reach=read(wrist+48)-start;
    Vec elbow,forearm;
    if(!SolveArm(upper,reach-upper,reach+lift,upper+pole,elbow,forearm)) return;
    float orientation[12];
    std::memcpy(orientation,HostPtr(wrist),sizeof(orientation));
    bend(pose,shoulder,elbow);
    bend(pose,shoulder+2,forearm);
    std::memcpy(HostPtr(wrist),orientation,sizeof(orientation));
}

// Wrist travel in aim space (left, up, forward), in metres. A stock needs
// to seat against the right shoulder rather than follow the pistol to eye level.
static pistolPose::Vec AdsTravel(unsigned weapon) {
    switch(weapon) {
    case 12: case 16: // M16 and M16/M203 have a high comb and carry handle.
        return {.002f,.096f,.023f};
    case 3: case 4: case 5: // SMG, G36C, AK-47
    case 7: case 9: case 10: case 13: case 15: // launcher, P90, M249, pump, MP5
        return {.007f,.112f,.012f};
    default:
        return {.085f,.157f,.035f};
    }
}

// Apply on the fresh, actor-local palette before weapon and helmet sockets.
// +X is left. Keep the feet in the native directional locomotion tree.
static void SquadStance(uint32_t pose,const coop::Pose& peer) {
    using namespace pistolPose;
    auto s=coop::stance(peer);
    if(peer.trigger&coop::Down) return;
    if(RemoteReload(peer)) s.aim=s.carry=0;
    if(s.aim>0) {
        const auto travel=AdsTravel((peer.equipped&255u)-1u);
        const float c=std::hypot(peer.aim[0],peer.aim[2]),sn=peer.aim[1];
        Vec lift=Vec{travel.x,travel.y*c+travel.z*sn,travel.z*c-travel.y*sn}*s.aim;
        AimArm(pose,19,lift);
        AimArm(pose,20,lift);
    }
    if(!s.lean && !s.carry && !s.aim) return;
    Vec hip=read(pose+64+48), neck=read(pose+64*15+48);
    Vec shoulders=(read(pose+64*19+48)+read(pose+64*20+48))*.5f;
    float roll=.59f*s.lean, tilt=.18f*s.carry;
    float cr=std::cos(roll),sr=std::sin(roll),ct=std::cos(tilt),st=std::sin(tilt);
    // Roll the arms around the line of fire. Rolling around horizontal
    // forward alone would point the muzzle sideways on an incline.
    Vec aim{0,peer.aim[1],std::hypot(peer.aim[0],peer.aim[2])};
    aim=aim*(1.f/std::sqrt(aim.dot(aim)));
    auto rollTorso=[&](Vec v) { return Vec{cr*v.x-sr*v.y,sr*v.x+cr*v.y,v.z}; };
    auto pitch=[&](Vec v) { return Vec{v.x,ct*v.y-st*v.z,st*v.y+ct*v.z}; };
    Vec center=pitch(shoulders-hip);
    for(int j:{5,8,11,14,15,16,17,18,19,20,21,22,23,24}) {
        float angle=j>=19?.32f*s.carry:(j==18?.16f*s.aim:0.f);
        float c=std::cos(angle),sn=std::sin(angle);
        for(int row=0;row<4;row++) {
            auto at=pose+64*j+16*row;
            Vec pivot=row==3?(j==18?neck:shoulders):Vec{};
            Vec v=read(at)-pivot;
            v=pivot+Vec{v.x,c*v.y-sn*v.z,sn*v.y+c*v.z};
            if(row==3) v=v-hip;
            v=pitch(v);
            if(j>=19 && s.lean) {
                Vec origin=row==3?center:Vec{};
                v=v-origin;
                v=rollTorso(origin)+v*cr+aim.cross(v)*sr+aim*(aim.dot(v)*(1.f-cr));
            } else v=rollTorso(v);
            if(row==3) v=v+hip;
            std::memcpy(HostPtr(at),&v,12);
        }
    }
}
struct SlingFrame {
    using Vec=pistolPose::Vec;
    Vec grip,side,up,front;
    Vec slope() const {return up*.9972f+front*.0748f;}
    Vec muzzle() const {return side*.53f-slope()*.848f;}
    Vec top() const {return slope()*.53f+side*.848f;}
};
static SlingFrame BackFrame(uint32_t pose) {
    using namespace pistolPose;
    // The pack follows the upper spine. The shoulder line twists separately
    // when aiming, which would drive the slung barrel through the pack.
    auto spine=pose+64*11;
    Vec right=read(spine),up=read(spine+16),back=read(spine+32);
    Vec grip=read(spine+48)+right*.174f+up*.070f+back*.278f;
    return {grip,right*(-1.f),up,back*(-1.f)};
}
// Move the gun around the outside of the shoulder, muzzle down. The same
// socket must land on the sling on both sides of the inventory hand-off.
static void SwapHands(uint32_t pose,const SlingFrame& pack,float weight) {
    using namespace pistolPose;
    using namespace DirectX;
    auto shoulder=pose+64*19,elbow=pose+64*21,wrist=pose+64*23;
    auto right=pack.side*(-1.f),up=pack.up,front=pack.front;
    auto rotation=[](Vec x,Vec y,Vec z) {
        XMMATRIX m(x.x,x.y,x.z,0,y.x,y.y,y.z,0,z.x,z.y,z.z,0,0,0,0,1);
        return XMQuaternionNormalize(XMQuaternionRotationMatrix(m));
    };
    // Inverse of the Squad A rig's Gun_Loc transform in wrist coordinates.
    auto hand=[&](Vec top,Vec barrel) {
        Vec cross=top.cross(barrel);
        return rotation(cross*(-.573f)-top*.708f+barrel*.413f,
                        cross*.004f+top*.502f+barrel*.865f,
                        cross*(-.819f)+top*.497f-barrel*.285f);
    };
    auto hold=rotation(read(wrist),read(wrist+16),read(wrist+32));
    auto carry=hand(pack.side,front*.28f-up*.96f);
    auto stow=hand(pack.top(),pack.muzzle());
    auto axes=XMMatrixRotationQuaternion(stow);
    auto vec=[](FXMVECTOR v){return Vec{XMVectorGetX(v),XMVectorGetY(v),XMVectorGetZ(v)};};
    Vec target=pack.grip+vec(axes.r[0])*.053f-vec(axes.r[1])*.108f-vec(axes.r[2])*.009f;
    // Blend the two limb directions separately. Interpolating the wrist
    // directly across the shoulder makes the elbow fold back on itself.
    Vec upper=read(elbow+48)-read(shoulder+48),lower=read(wrist+48)-read(elbow+48);
    Vec span=target-read(shoulder+48);
    float arc=4*weight*(1-weight);
    Vec out,fold;
    if(!SolveArm(upper,lower,span,right+up*.38f,out,fold)) return;
    bend(pose,19,upper*(1-weight)+out*weight+(right*.06f+up*.08f+front*.10f)*arc);
    bend(pose,21,lower*(1-weight)+fold*weight+(right*.08f-up*.20f+front*.09f)*arc);
    auto q=XMQuaternionSlerp(XMQuaternionSlerp(hold,carry,weight),
                             XMQuaternionSlerp(carry,stow,weight),weight);
    auto turned=XMMatrixRotationQuaternion(q);
    for(int i=0;i<3;++i) {
        auto v=vec(turned.r[i]);
        std::memcpy(HostPtr(wrist+16*i),&v,12);
    }
    // Release the fore-end early and keep the free hand beside the hip
    // through the handoff. Rotate the palm with the relaxed forearm.
    float relax=weight*(2.f-weight);
    Vec arm=read(pose+64*22+48)-read(pose+64*20+48);
    Vec forearm=read(pose+64*24+48)-read(pose+64*22+48);
    Vec down{0,-1,0};
    Vec hanging=down*.31f+pack.side*.09f-front*.055f;
    Vec bent=down*.22f+pack.side*.025f+front*.105f;
    // Take the arc at a steady angular rate even when aiming high.
    auto swing=[relax](Vec from,Vec to) {
        float length=std::sqrt(from.dot(from)*to.dot(to));
        if(!(length>.001f)) return from;
        float angle=std::acos(std::clamp(from.dot(to)/length,-1.f,1.f));
        if(angle<.001f) return from;
        return from*(std::sin(angle*(1-relax))/std::sqrt(from.dot(from)))+
               to*(std::sin(angle*relax)/std::sqrt(to.dot(to)));
    };
    bend(pose,20,swing(arm,hanging));
    bend(pose,22,swing(forearm,bent));
}

static void SquadHands(uint32_t pose,const HandAction& hands) {
    using namespace pistolPose;
    if(auto weight=hands.swapWeight();weight>0) return SwapHands(pose,BackFrame(pose),weight);
    float t=HandAction::age(hands.toss);
    if(t>=.8f) return;
    auto [grip,side,up,front]=BackFrame(pose);
    auto ease=[](float x){x=std::clamp(x,0.f,1.f);return x*x*(3.f-2.f*x);};
    auto right=pose+64*23;
    auto left=read(pose+64*24+48);
    Vec shoulder=read(pose+64*20+48);
    Vec cock=shoulder+up*.32f+side*.16f-front*.21f;
    Vec release=shoulder+up*.30f+front*.49f+side*.08f;
    Vec follow=shoulder-up*.23f+front*.44f-side*.12f;
    auto mix=[](Vec a,Vec b,float k){return a+(b-a)*k;};
    Vec hand=mix(left,cock,ease(t/.135f));
    hand=mix(hand,release,ease((t-.135f)/.115f));
    hand=mix(hand,follow,ease((t-.25f)/.19f));
    hand=mix(hand,left,ease((t-.44f)/.36f));
    AimArm(pose,20,hand-left,side*(.24f*ease(t/.12f)*(1-ease((t-.3f)/.24f))));
    float lower=ease(t/.21f)*(1-ease((t-.46f)/.34f));
    AimArm(pose,19,(up*(-.13f)-side*.09f)*lower);
    float angle=.41f*lower;
    float c=std::cos(angle),s=std::sin(angle);
    for(int i=0;i<3;i++) {
        auto at=right+16*i;
        Vec v=read(at);
        G<float>(at+4)=c*v.y-s*v.z;
        G<float>(at+8)=s*v.y+c*v.z;
    }
}
// 16DA0 computes the weapon socket from the active bone palette via
// 96760. Install the shared palette before attachments are evaluated.
X86_EXTERN_FUNC(__imp__sub_00016DA0);
X86_FUNC(sub_00016DA0) {
    auto ac=ctx.eax;
    // MOV is a blend tree. Its clip label does not contain the locomotion
    // weights, which depend on the host's AI. Transfer the evaluated rig.
    const auto actor=coop::useAlly() && ac ? R32(ac) : 0;
    auto ally=Ally(actor);
    auto e=actor?TrackedEnemy(actor):nullptr;
    if((ally || (e && !e->killed)) && !R32(actor+0x384)) {
        auto st=R32(ac+0x54);
        unsigned count=st?G<uint16_t>(st+0x5e):0;
        auto pose=st?R32(st+0x50):0;
        if(pose && count && count<=32) {
            coop::Skeleton packet{ally?ally->key:e->key};
            bool host=ally?coop::seat()==1:coop::controlsEnemies();
            if(host) {
                packet.count=count;
                for(unsigned i=0;i<count;i++) for(unsigned j=0;j<12;j++) {
                    float v=G<float>(pose+64*i+16*(j/3)+4*(j%3));
                    if(!(std::abs(v)<7.99f)) {packet.count=0;break;}
                    packet.matrix[i][j]=int16_t(v*4096);
                }
            }
            // A culled or partially updated rig can contain collapsed bones.
            // Keep the last complete pose instead of sending zero-scale limbs.
            if(host && ally && packet.count) {
                for(unsigned i=0;i<count;i++) for(unsigned j=0;j<9;j+=3) {
                    auto v=&packet.matrix[i][j];
                    float len=float(v[0])*v[0]+float(v[1])*v[1]+float(v[2])*v[2];
                    if(len<1024.f) packet.count=0;
                }
            }
            if(!ally) coop::shareSkeleton(unsigned(e-mission),packet);
            else if(host) {if(packet.count) ally->frame.bones=packet;}
            else packet=ally->frame.bones;
            if(!host && packet.count==count)
                for(unsigned i=0;i<count;i++) for(unsigned j=0;j<12;j++)
                    G<float>(pose+64*i+16*(j/3)+4*(j%3))=packet.matrix[i][j]/4096.f;
        }
    }
    // Evaluate on the animation palette before 96760 samples the sockets.
    // 17F670 runs after those transforms are cached for the frame.
    if(actor && !R32(actor+0x384) && R32(actor+0x328)==ac) {
        int extra=extraSeat(actor);
        if(extra || (actor==netActor && PrimaryLive())) {
            auto& hit=animations[ActorSeat(actor)];
            auto state=R32(ac+0x54);
            coop::Pose peer{};
            if(state && G<uint16_t>(state+0x5e)==25 && R32(state+0x50) &&
               (extra?coop::seatPose(extra,peer):coop::soldierPose(peer))) {
                SquadStance(R32(state+0x50),peer);
                SquadHands(R32(state+0x50),hit.hands);
                if(hit.recoil!=LifeClock::time_point{}) LightHitPose(R32(state+0x50),hit,peer);
            }
        }
    }
    __imp__sub_00016DA0(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_0017F670);
X86_FUNC(sub_0017F670) {
    uint32_t ac=R32(ctx.esp+4);
    __imp__sub_0017F670(ctx,base);
    if (!coop::useAlly()) return;
    auto actor=R32(ac);
    int extra=extraSeat(actor);
    if (!extra && (actor!=netActor || !PrimaryLive())) return;
    uint32_t gun=R32(actor+0x29c), state=R32(ac+0x54);
    if (!gun || !state || G<uint16_t>(state+0x5e)!=25) return;
    const auto& hands=animations[ActorSeat(actor)].hands;
    if(HandAction::age(hands.toss)<.8f) return;
    const auto weapon=G<uint8_t>(gun);
    coop::Pose peer{};
    if (!(extra?coop::seatPose(extra,peer):coop::remotePose(peer,0))) return;
    if (weapon!=0 && weapon!=14 && weapon!=8 && weapon!=5) {
        // Match the native ammo lookup at 1CE549. Ammo slot 9 is MAGNUM.
        auto wm=R32(0x2d12d0),pm=R32(0x2d0d64);
        auto table=wm?R32(wm):0,items=pm?R32(pm+0x5844):0;
        if(!table || !items || weapon>=G<uint8_t>(table+1) || G<uint8_t>(items+1)<=9) return;
        auto defs=R32(table+4),ammo=R32(items+12);
        auto def=defs?R32(defs+32*weapon+8):0;
        if(!def || !ammo || R32(def+0x64)!=R32(ammo+24*9)) return;
    }
    // The native upper-body reload ends well before the first-person clip.
    // Return the support hand on the upswing of the actual reload.
    float grip=std::max(0.f,1.f-3.f*hands.swapWeight());
    if(grip<=0.f) return;
    uint32_t upperState=R32(ac+0x58);
    if (upperState && R32(ac+0x94) && ReadCString(ac+0x69,13)=="SH_AR_U_101") {
        float frame=G<float>(upperState+0x14);
        auto ease=[](float t) {
            t=std::clamp(t,0.f,1.f);
            return t*t*(3.f-2.f*t);
        };
        grip*=1.f-ease(frame/9.f)+ease((frame-43.f)/30.f);
        if (grip<=0.f) return;
    }
    auto pose=R32(state+0x50);
    if (!pose) return;
    // Veblensk rig. Keep the native firing hand and bring the support
    // wrist alongside it, with clearance for the width of the palms.
    using namespace pistolPose;
    Vec shoulder=read(pose+64*20+48), elbow=read(pose+64*22+48);
    Vec left=read(pose+64*24+48), right=read(pose+64*23+48);
    Vec upper=elbow-shoulder, lower=left-elbow;
    float a=std::sqrt(upper.dot(upper)), b=std::sqrt(lower.dot(lower));
    // Neutral grip offsets measured in the firing wrist's animated basis.
    // The same socket follows pitch, lean and recoil without a frame of lag.
    const Vec offset=weapon==5 ? Vec{.050f,.291f,-.129f} :
                     weapon==8 ? Vec{-.046f,.168f,-.121f} : Vec{-.004f,.0285f,-.082f};
    const auto wrist=pose+64*23;
    Vec target=right+read(wrist)*offset.x+read(wrist+16)*offset.y+read(wrist+32)*offset.z;
    if(weapon==5) {
        // AK-47 fore-end. Keep the rifle palm orientation, including pitch.
        return AimArm(pose,20,(target-left)*grip);
    }
    Vec reach=left+(target-left)*grip-shoulder;
    float distance=std::sqrt(reach.dot(reach));
    if (!(a>.15f && a<.45f && b>.15f && b<.45f && distance>.08f)) return;
    Vec axis=reach*(1/distance);
    // Solve the two-link arm in the plane of the animated elbow.
    Vec pole=upper+Vec{.105f,-.045f,0}*grip;
    Vec side=pole-axis*axis.dot(pole);
    float sideLength=std::sqrt(side.dot(side));
    if (sideLength<.001f) return;
    float d=std::clamp(distance,std::abs(a-b)+.001f,a+b-.001f);
    float along=(a*a-b*b+d*d)/(2*d);
    Vec arm=axis*along+side*(std::sqrt(std::max(0.f,a*a-along*along))/sideLength);
    bend(pose,20,arm);
    bend(pose,22,axis*d-arm);
    // Level forward in firing-wrist coordinates. Follow the animated gun
    // instead of camera pitch so the support hand tracks recoil as well.
    const Vec barrel=read(wrist)*.450f+read(wrist+16)*.849f-read(wrist+32)*.275f;
    const float gunPitch=std::atan2(barrel.y,barrel.z);
    auto palm=pose+64*24;
    Vec normal=read(palm+32);
    if(normal.y*normal.y+normal.z*normal.z>.01f && barrel.y*barrel.y+barrel.z*barrel.z>.01f) {
        constexpr float neutral=-.495f; // level grip, both pistol and SM3
        // Elevation rotates +Z toward +Y, a negative rotation about X.
        const float delta=neutral-gunPitch-std::atan2(normal.z,normal.y);
        const float angle=grip*std::atan2(std::sin(delta),std::cos(delta));
        const float c=std::cos(angle),sn=std::sin(angle);
        for(unsigned row=0;row<3;row++){
            auto at=palm+row*16;
            Vec v=read(at);
            G<float>(at+4)=c*v.y-sn*v.z;
            G<float>(at+8)=sn*v.y+c*v.z;
        }
    }
    static unsigned gripSamples=0;
    if (combatTrace && (RemoteReload(peer) || ++gripSamples%60==1)) {
        Vec error=read(pose+64*24+48)-target;
        combatLog("grip %.3f error %.4f upper %s frame %.1f weapon %u gun %.3f relative %.3f\n",grip,std::sqrt(error.dot(error)),
                  ReadCString(ac+0x69,13).c_str(),upperState?G<float>(upperState+0x14):0.f,unsigned(weapon),gunPitch,gunPitch+std::atan2(read(palm+32).z,read(palm+32).y));
    }
}
// The NPC turn selector (17CAF0) requests stepping clips even at zero
// speed. The network already sets heading directly, so use the native
// standing idle suffix for those requests only. Leave upper-body aim live.
X86_EXTERN_FUNC(__imp__sub_0017A7A0);
X86_FUNC(sub_0017A7A0) {
    const auto caller = R32(ctx.esp);
    // The stock S_MOV tree stands upright even when the AI stance bit is set.
    // Use the native low steps while the network soldier moves crouched.
    auto actor=ctx.ecx-0x3b1;
    if(actor && coop::useAlly() && (extraSeat(actor) ||
       (actor==netActor && R32(actor+0x374)==netSerial && R32(actor+0x324)==netBrain))) {
        auto brain=R32(actor+0x324);
        bool crouch=G<uint8_t>(brain+0x40)!=0;
        if(caller>=0x17fc50 && caller<=0x180041 && crouch && G<float>(brain+0x20)>0) {
            float side=G<float>(brain+0x60)*G<float>(actor+0x70)+G<float>(brain+0x68)*G<float>(actor+0x78);
            W32(ctx.esp+16,side<-.4f?0x28fcc8:0x28fcc0);
        }
        if(caller>=0x17caf0 && caller<0x17ce58 && G<float>(brain+0x20)==0)
            W32(ctx.esp+16,crouch?0x28fe18:0x28fe20);
    }
    __imp__sub_0017A7A0(ctx, base);
}
// The host alone runs the perception, navigation and action stack for
// mission enemies. Preserve the guest's native physics and animation update.
static bool DriveEnemy(uint32_t brain) {
    if(!brain || !coop::useAlly()) return false;
    auto actor=R32(brain+0x8c);
    auto enemy=TrackedEnemy(actor);
    auto ally=Ally(actor);
    if(ally ? coop::seat()==1 : (!enemy || coop::controlsEnemies())) return false;
    if(R32(actor+0x324)!=brain || R32(actor+0x384)) return false;
    coop::Motion m{};
    if(ally) m=ally->frame.motion;
    else coop::readMotion(enemy->key,m);
    if(m.key && std::abs(m.body)<=720 && std::abs(m.yaw)<=720 && std::abs(m.pitch)<=180 &&
       std::abs(m.speed)<=30 && std::abs(m.dir[0])<=2 && std::abs(m.dir[1])<=2 && std::abs(m.dir[2])<=2) {
        G<float>(brain+0x10)=m.body;
        G<float>(brain+0x14)=G<float>(brain+0x18)=m.yaw;
        G<float>(brain+0x1c)=m.pitch;
        G<float>(brain+0x20)=m.speed;
        std::memcpy(HostPtr(brain+0x60),m.dir,12);
        G<uint8_t>(brain+0x40)=m.stance&1;
        if(!ally && (m.stance&coop::LocalBlend) && ((m.stance>>8)&65535)<=30000){
            float actual=((m.stance>>8)&65535)*.001f;
            G<float>(actor+0x2d8)=actual;
            for(unsigned i=0;i<3;i++) G<float>(brain+0x70+i*4)=actual>.01f?m.dir[i]:0.f;
        }
    } else G<float>(brain+0x20)=0;
    return true;
}
namespace peerAI {
constexpr unsigned turnCount=0xa40, turn=0xa44, brainTurn=0x1fdc;
static const bool stress=combatTrace && std::getenv("BLACK_TEST_PAD") &&
    std::getenv("BLACK_TEST_BRAINS") && std::getenv("BLACK_TEST_NASZRAN");
static thread_local uint64_t due;
}
static thread_local uint64_t completedAI;
X86_EXTERN_FUNC(__imp__sub_001E5EF0);
X86_FUNC(sub_001E5EF0) {
    for(auto& peer:extras) if(peer.brain==ctx.eax && peer.live() && coop::useAlly()) {
        ctx.esp+=4;
        return;
    }
    if(standalonePeer && coop::useAlly() && ctx.eax==netBrain && netActor &&
       R32(netActor+0x374)==netSerial && R32(netActor+0x324)==netBrain) {
        ctx.esp+=4;
        return;
    }
    if(coop::useAlly() && coop::seat()>1 && ctx.eax && Ally(R32(ctx.eax+0x8c))) {
        DriveEnemy(ctx.eax);
        static unsigned skips;
        if(++skips%120==1) combatLog("ally brain skipped %x\n",ctx.eax);
        ctx.esp+=4;
        return;
    }
    if(DriveEnemy(ctx.eax)) {
        static unsigned count=0;
        if(++count%120==1) combatLog("brain skipped %x speed %.3f\n",ctx.eax,G<float>(ctx.eax+0x20));
        ctx.esp+=4;
        return;
    }
    auto index=combatTrace && coop::enabled() && ctx.eax ? R32(ctx.eax+0x1f04):64u;
    if(peerAI::stress && index<64 && R32(ctx.eax+peerAI::brainTurn)==R32(R32(0x2d1988)+peerAI::turn))
        peerAI::due|=1ull<<index;
    __imp__sub_001E5EF0(ctx,base);
    if(combatTrace && index<64) completedAI|=1ull<<index;
}
X86_EXTERN_FUNC(__imp__sub_001CE270);
X86_FUNC(sub_001CE270) {
    auto a=ctx.esi;
    // Only lifetime-expiry paths. Streaming unloads share this routine.
    auto caller=R32(ctx.esp);
    if(coop::useAlly() && (caller==0x1e4239 || caller==0x1ea582)){
        auto key=PropKey(a);
        auto it=propSamples.find(key);
        if(key && R32(a)==0x28eca8 && R32(a+0x1a4)==0xffffffff &&
           it!=propSamples.end() && it->second.object==a && it->second.definition==R32(a+0x114) &&
           it->second.stages.size()==1){
            // Expiry can run before the next sample. A sentinel in the
            // previous sample means the removal was already observed.
            auto old=it->second.stages.front();
            if(old<=65535) coop::recordBreak({key,uint16_t(old),0});
        }else if(key) coop::damageProp({key,0xffffffff,0,0,3});
    }
    if(combatTrace && coop::useAlly() && G<uint8_t>(a+0x13b))
        combatLog("removed caller %x key %x type %u vt %x xyz %.2f %.2f %.2f\n",R32(ctx.esp),PropKey(a),R32(a+0xc4),R32(a),G<float>(a+0xa0),G<float>(a+0xa4),G<float>(a+0xa8));
    __imp__sub_001CE270(ctx,base);
}
// Native NPC updates may be culled on either machine. Sample and apply
// registered allies even when the joining camera is in a different area.
static void SyncCampaignAllies(X86Context ctx) {
    if(failedMission || !R32(kWorld)) return;
    for(auto& entry:allies) {
        auto a=&entry;
        auto actor=a->actor;
        if(!actor || R32(actor+0x374)!=a->serial || R32(actor+0x384)) continue;
        auto b=R32(actor+0x324);
        if(!b || R32(b+0x8c)!=actor) continue;
        auto& f=a->frame;
        auto feet=&G<float>(actor+0xa0);
        if(coop::seat()==1) {
            f.actor={a->key,{feet[0],feet[1],feet[2]},G<float>(actor+0x2f0)};
            f.motion={a->key,G<float>(b+0x10),G<float>(b+0x14),G<float>(b+0x1c),
                G<float>(b+0x20),{G<float>(b+0x60),G<float>(b+0x64),G<float>(b+0x68)},G<uint8_t>(b+0x40)};
            auto now=std::chrono::steady_clock::now();
            for(unsigned j=0;j<6;j++) if(now-a->fired[j]>std::chrono::milliseconds(300)) f.shots[j]={};
            coop::sendFollower(unsigned(a-allies),f);
        } else if(coop::receiveFollower(a->key,f)) {
            float delta[3],d=0;
            for(int j=0;j<3;j++) {delta[j]=f.actor.feet[j]-feet[j]; d+=delta[j]*delta[j];}
            if(d<4000000) {
                for(auto off:{0x20u,0xa0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                    for(int j=0;j<3;j++) G<float>(actor+off+j*4)+=delta[j];
                if(f.actor.health>0 && f.actor.health<=100000) G<float>(actor+0x2f0)=f.actor.health;
                DriveEnemy(b);
                AllyEffects(ctx,*a);
                static unsigned samples;
                if(++samples%60==1) combatLog("ally sync %x dist %.3f speed %.2f bones %u\n",a->key,std::sqrt(d),f.motion.speed,f.bones.count);
            }
        } else f={};
    }
}

// S_MOV blends to a forward-only sprint at high player_move_rate.
// Keep off-axis runs in the directional blend. The independent run rate
// and physics still see the actual speed.
X86_EXTERN_FUNC(__imp__sub_0017A4D0);
X86_FUNC(sub_0017A4D0) {
    if(coop::useAlly()) {
        auto owner=R32(R32(ctx.esp+4)+0x84);
        auto actor=owner?R32(owner):0;
        auto seat=ActorSeat(actor);
        if(seat && seat!=unsigned(coop::seat())) {
            auto brain=R32(actor+0x324);
            float speed=G<float>(actor+0x2d8);
            if(brain && speed>3.f && !G<uint8_t>(brain+0x40)) {
                float forward=G<float>(brain+0x60)*G<float>(actor+0x90)
                             +G<float>(brain+0x68)*G<float>(actor+0x98);
                float weight=std::clamp((forward-.75f)*5.f,0.f,1.f);
                G<float>(actor+0x2d8)=3.f+(speed-3.f)*weight;
                __imp__sub_0017A4D0(ctx,base);
                G<float>(actor+0x2d8)=speed;
                return;
            }
        }
    }
    __imp__sub_0017A4D0(ctx,base);
}

// The S_MOV tree reads player_direction via 180350, independently of
// player_move_rate. Sample the displayed motion at evaluation time.
X86_EXTERN_FUNC(__imp__sub_001D2020);
X86_FUNC(sub_001D2020) {
    auto brain=ctx.esi;
    if(coop::useAlly() && brain && R32(ctx.esp)==0x18037d) {
        auto actor=R32(brain+0x8c);
        unsigned seat=ActorSeat(actor);
        coop::Pose pose{};
        float v[3]{};
        if(seat && seat!=unsigned(coop::seat()) && coop::seatPose(seat,pose,v)) {
            float speed=std::hypot(v[0],v[2]);
            float scale=speed>.15f?1.f/speed:0.f;
            G<float>(brain+0x70)=v[0]*scale;
            G<float>(brain+0x74)=0;
            G<float>(brain+0x78)=v[2]*scale;
            __imp__sub_001D2020(ctx,base);
            if(combatTrace && speed>.2f && std::getenv("BLACK_TEST_WALK"))
                combatLog("stride P%u speed %.2f angle %.1f aim %.2f %.2f travel %.2f %.2f clip %s\n",seat,speed,ctx.xmm[0].f[0],pose.aim[0],pose.aim[2],v[0],v[2],ReadCString(R32(actor+0x328)+kAnimName,13).c_str());
            return;
        }
    }
    __imp__sub_001D2020(ctx,base);
}

X86_EXTERN_FUNC(__imp__sub_001F0860);
X86_FUNC(sub_001F0860) {
    uint32_t actor=ctx.esi;
    if(coop::useAlly() && coop::seat()>1 && Ally(actor)) DriveEnemy(R32(actor+0x324));
    if(coop::useAlly()) if(auto e=TrackedEnemy(actor)) {
        auto b=R32(actor+0x324);
        if(b && coop::controlsEnemies()) {
            coop::publishMotion(unsigned(e-mission),{e->key,G<float>(b+0x10),G<float>(b+0x14),G<float>(b+0x1c),
                G<float>(b+0x20),{G<float>(b+0x60),G<float>(b+0x64),G<float>(b+0x68)},coop::blendState(G<uint8_t>(b+0x40),G<float>(actor+0x2d8))});
        } else DriveEnemy(b);
    }
    int extra=extraSeat(actor);
    if (coop::useAlly() && actor && (extra || (actor==netActor && R32(actor+0x374)==netSerial && R32(actor+0x324)==netBrain))) {
        auto brain=R32(actor+0x324);
        coop::Pose peer{};
        float velocity[3]{};
        if (extra?coop::seatPose(extra,peer,velocity):coop::soldierPose(peer,velocity)) {
            float len=std::hypot(velocity[0],velocity[2]);
            float speed=len<.15f?0.f:std::min(5.f,len);
            if(speed>0) {
                G<float>(brain+0x60)=velocity[0]/len;
                G<float>(brain+0x64)=0;
                G<float>(brain+0x68)=velocity[2]/len;
            }
            float yaw=std::atan2(peer.aim[0],peer.aim[2])*57.29578f;
            float pitch=std::atan2(peer.aim[1],std::hypot(peer.aim[0],peer.aim[2]))*57.29578f;
            G<uint8_t>(brain+0x40)=(peer.trigger&coop::Crouch)!=0;
            G<float>(brain+0x20)=speed;
            if(standalonePeer || extra) {
                // Standalone actors skip the AI pass that supplies the
                // animation selector with an alert stance and travel vector.
                G<uint8_t>(brain+0x4a)=1;
                // 17AC80 selects locomotion from actor speed, separately
                // from the requested movement speed on the brain.
                G<float>(actor+0x2d8)=speed;
                W32(brain+0x90,0);
                for(unsigned i=0;i<3;i++)
                    G<float>(brain+0x70+i*4)=speed>0?G<float>(brain+0x60+i*4):0.f;
            }
            for (auto angle:{0x10u,0x14u,0x18u}) G<float>(brain+angle)=yaw;
            G<float>(brain+0x1c)=-pitch;
            static int ticks=0;
            if (++ticks%30==0) combatLog("drive speed %.2f yaw %.1f pitch %.1f clip %s\n",speed,yaw,pitch,ReadCString(R32(actor+0x328)+kAnimName,13).c_str());
        }
    }
    __imp__sub_001F0860(ctx,base);
}
// Test living teammates against the original box and radial script volumes.
// Zone visibility (4) and streaming gates stay local. In particular never
// sweep a segment from one player's position to another player's position.
// Check the same local-space bounds as 1BF4E0 / 1BEE60. A client can
// cross a thin box between packets. Sweep only that player's last short
// movement, never a respawn, reconnect or a segment from P1 to a peer.
struct TriggerBody {
    float feet[3],previous[3];
    unsigned session,life;
    void sample(const coop::Pose& p,bool continuous) {
        unsigned id=(p.equipped>>8)&0x3fffff;
        float distance2=0;
        for(int j=0;j<3;j++) {
            previous[j]=feet[j];
            feet[j]=p.eye[j]-(j==1?coop::eyeHeight(p):0.f);
            float delta=feet[j]-previous[j];
            distance2+=delta*delta;
        }
        if(!continuous || session!=id || life!=p.aid.life || distance2>4.f)
            std::copy_n(feet,3,previous);
        session=id;
        life=p.aid.life;
    }
    bool inside(uint32_t trigger,bool extended) const {
        float enter=0,exit=1;
        auto bounds=trigger+(extended?0x140:0x130);
        for(int j=0;j<3;j++) {
            auto axis=trigger+0x70+j*4;
            float from=G<float>(axis+0x30),to=from;
            for(int k=0;k<3;k++) {
                float component=G<float>(axis+16*k);
                from+=previous[k]*component;
                to+=feet[k]*component;
            }
            if(j==1) {
                float center=G<float>(R32(kWorld)+0x310)*.5f;
                from+=center;
                to+=center;
            }
            float lo=G<float>(bounds+16+j*4),hi=G<float>(bounds+j*4);
            if((from<lo && to<lo) || (from>hi && to>hi)) return false;
            if(from==to) continue;
            float a=(lo-from)/(to-from),b=(hi-from)/(to-from);
            enter=std::max(enter,std::min(a,b));
            exit=std::min(exit,std::max(a,b));
            if(enter>exit) return false;
        }
        return true;
    }
};
static bool PeerInsideTrigger(uint32_t trigger,uint32_t caller) {
    // The separate enter/leave dispatcher at 1CE830 sends action lists
    // directly. Only the ordinary dispatchers also handle streaming zones.
    if(!trigger || !R32(kWorld)) return false;
    auto kind=R32(trigger+0x120);
    if(caller!=0x1ce83f && (kind==4 || R32(trigger+0x124))) return false;
    static TriggerBody bodies[4]{};
    static uint32_t frame=~0u,epoch=0,mask=0;
    auto tick=R32(kFrameCount);
    if(tick!=frame || epoch!=attempt) {
        coop::Pose poses[4]{};
        unsigned active=coop::triggerPoses(poses);
        for(int i=0;i<4;i++) if(active&(1u<<i))
            bodies[i].sample(poses[i],epoch==attempt && tick-frame<=2 && (mask&(1u<<i)));
        mask=active;
        epoch=attempt;
        frame=tick;
    }
    for(int i=0;i<4;i++) if((mask&(1u<<i)) && bodies[i].inside(trigger,caller==0x1c8b4c)) {
        if(combatTrace && !G<uint8_t>(trigger+0x11d))
            combatLog("P%d entered script %x kind %u caller %x\n",i+1,R32(trigger+8),kind,caller);
        return true;
    }
    return false;
}
X86_EXTERN_FUNC(__imp__sub_001C9270);
X86_FUNC(sub_001C9270) {
    auto caller=R32(ctx.esp), trigger=ctx.eax;
    __imp__sub_001C9270(ctx,base);
    if(!(ctx.eax&255) && (caller==0x1c937f || caller==0x1c94cf || caller==0x1ce83f) && coop::useAlly() &&
       PeerInsideTrigger(trigger,caller)) ctx.eax|=1;
    if(caller==0x1c937f && trigger && R32(trigger+8)==0x6e0fb16b && R32(trigger+12)==0x72ae4aff &&
       coop::enabled() && !dockFinished && !dockCamera && R32(kWorld) && G<uint8_t>(R32(kWorld)+0x5aec)==6) {
        auto world=R32(kWorld);
        const bool ready=R32(world+0x49d8)==7 && G<uint8_t>(world+0x49d0+0x38) &&
            R32(world+0x5af0)==7 && !R32(world+0x5ae8);
        auto flags=coop::dockScene(((ctx.eax&1)?unsigned(coop::DockRequest):0u) |
                                   (ready?unsigned(coop::DockReady):0u));
        if(!(flags&coop::DockRequest)) return;
        ctx.eax&=~255u;
        if(!ready || !(flags&coop::DockStart)) return;
        ctx.eax|=1;
    }
}
X86_EXTERN_FUNC(__imp__sub_001BEE60);
X86_FUNC(sub_001BEE60) {
    auto caller=R32(ctx.esp), trigger=ctx.esi;
    __imp__sub_001BEE60(ctx,base);
    if(!(ctx.eax&255) && caller==0x1c8b4c && coop::useAlly() &&
       PeerInsideTrigger(trigger,caller)) ctx.eax|=1;
}
// The campaign polls each encounter even before its trigger becomes active.
// A client can signal activation but only a host-created wave may enter its factory.
static const bool npcRoute=combatTrace && std::getenv("BLACK_TEST_PAD") &&
    std::getenv("BLACK_TEST_TRENESKA") && std::getenv("BLACK_TEST_NPC_ROUTE");
static const uint32_t routeSpawn=std::getenv("BLACK_TEST_RPG")?0x3137ea1e:0x1237cb5a;
static uint32_t encounterNode;
static bool repairing;
static float repairDamage;
static coop::Encounter permit,selectedWave;
static bool MissingWave(const coop::Encounter& item) {
    for(auto& unit:mission) {
        if(unit.node==item.node && unit.spawn==item.spawn && unit.wave==item.wave &&
           TrackedEnemy(unit.actor)==&unit && R32(unit.actor+0x384)<=1) return false;
    }
    return true;
}
static uint32_t EncounterSpawn(uint32_t def,uint32_t overrideId) {
    auto spawn=overrideId?overrideId:R32(R32(def+4)+0x20);
    return coop::soldierKey(spawn,R32(def+8));
}
X86_EXTERN_FUNC(__imp__sub_001B2BC0);
X86_FUNC(sub_001B2BC0) {
    auto sp=ctx.esp,d=R32(sp+8);
    if(arena::active && d && R32(d)<=9) {ctx.eax=0;ctx.esp+=24;return;}
    if(!coop::useAlly() || !d || R32(d)>9)
        return __imp__sub_001B2BC0(ctx,base);
    auto previous=encounterNode;
    if(R32(d)<3) {
        // Asylum and Dockyard have anonymous allies. Pass their node
        // through to the factory without applying the enemy spawn gates.
        encounterNode=R32(d+8);
        __imp__sub_001B2BC0(ctx,base);
        encounterNode=previous;
        return;
    }
    auto node=R32(d+8),spawn=EncounterSpawn(d,R32(sp+16));
    auto prior=permit;
    if(!coop::controlsEnemies()) {
        coop::Encounter e{};
        if(!coop::encounter(node,e,[&](const coop::Encounter& item) {
            return item.spawn==spawn && (!selectedWave.node ||
                (selectedWave.node==node && selectedWave.wave==item.wave)) && MissingWave(item);
        }) || !e.spawn) {
            if(R32(sp)==0x1eb1a5) coop::requestEncounter({node,spawn,spawnCounts[spawn]});
            ctx.eax=0;ctx.esp+=24;return;
        }
        permit=e;
    }
    encounterNode=node;
    __imp__sub_001B2BC0(ctx,base);
    encounterNode=previous;
    permit=prior;
}
// Consume the committed briefing once, including post-Results launches.
X86_EXTERN_FUNC(__imp__sub_001EDC90);
X86_FUNC(sub_001EDC90) {
    if(coop::seat()>1 && !attempt && std::getenv("BLACK_TEST_PAD") &&
       std::getenv("BLACK_TEST_LATE_ORBIT") && !coop::pendingJoin().late &&
       coop::titleLobby(true,true)!=coop::StartState::Launch){
        ctx.eax=0;ctx.esp+=8;return;
    }
    if(coop::seat() && !coop::prepareMissionLoad()) {
        ctx.eax=0;
        ctx.esp+=8;
        return;
    }
    if(coop::seat()==1 && R32(kGame)) {
        int map=coop::takeMission();
        if(map>=0) {
            G<uint8_t>(R32(kGame)+0x2020c)=uint8_t(map);
            G<uint8_t>(R32(kGame)+0x2020d)=1;
            combatLog("lobby selected map %d\n",map);
        }
    }
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && (std::getenv("BLACK_TEST_TRENESKA") || std::getenv("BLACK_TEST_NASZRAN")) &&
       !attempt && R32(kGame) && coop::enabled()) {
        G<uint8_t>(R32(kGame)+0x2020c)=std::getenv("BLACK_TEST_NASZRAN") ? 5 : 1;
    }
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_VEBLENSK") &&
       !attempt && R32(kGame) && coop::enabled()) {
        G<uint8_t>(R32(kGame)+0x2020c)=0;
        G<uint8_t>(R32(kGame)+0x2020d)=1;
    }
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_ASYLUM") && !attempt && R32(kGame)){
        G<uint8_t>(R32(kGame)+0x2020c)=4;
        G<uint8_t>(R32(kGame)+0x2020d)=1;
    }
    if(combatTrace && std::getenv("BLACK_TEST_PAD") && !attempt && R32(kGame) && coop::seat()==1){
        if(auto level=std::getenv("BLACK_TEST_BREAKS")){
            int index=std::atoi(level);
            if(index>=1 && index<=8){
                G<uint8_t>(R32(kGame)+0x2020c)=uint8_t(coop::missionMaps[index-1]);
                G<uint8_t>(R32(kGame)+0x2020d)=1;
            }
        }
    }
    auto join=coop::pendingJoin();
    if(join.mission && R32(kGame) && (G<uint8_t>(R32(kGame)+0x2020c)!=join.mission-1 ||
       G<uint8_t>(R32(kGame)+0x2020d)!=1)) {
        // A local Continue save may refer to a different map's streaming unit.
        G<uint8_t>(R32(kGame)+0x2020d)=1;
        G<uint8_t>(R32(kGame)+0x2020c)=join.mission-1;
        combatLog("join load mission %u attempt %u\n",join.mission,join.attempt);
    }
    if(coop::enabled() && R32(kGame)) W32(R32(kGame)+0x2014c,coop::nativeSkill(coop::difficulty()));
    game::SetOddsHealth(coop::againstAllOdds());
    __imp__sub_001EDC90(ctx,base);
}
// Level data is rebuilt even when the world allocation is reused.
static uint32_t lootKey[64]{};
// The native cinematic dispatcher (1FD2DF) recognizes the eight campaign
// openings by the first two words of the camera track. Keep this local to
// the loading client. No shared film skip or controller input is generated.
static bool lateOpening=false;
static uint32_t openingAction=0;
bool SkipLateOpeningSpeech(X86Context& ctx) {
    if(R32(ctx.esp)!=0x1fd23d) return false;
    if(coop::enabled() && R32(ctx.edx) && R32(R32(ctx.edx))==0xe7e91791 &&
       R32(R32(ctx.edx)+4)==0x594c3af7 && R32(kWorld) && G<uint8_t>(R32(kWorld)+0x5aec)==6) {
        // Unit 4 normally activates the goal that unit 7 completes when the
        // camera ends. A separated player can stream past that activation.
        // Arm only the missing goal and let the native script finish it.
        auto world=R32(kWorld), table=R32(world+0x930), count=R32(world+0x934);
        for(unsigned i=0;table && count<=128 && i<count;i++) {
            auto row=table+i*12, def=R32(row);
            if(!def || R32(def)!=0x08860000 || R32(def+4)!=0x8d270d32) continue;
            if(!R32(row+8) && (G<uint8_t>(def+0x15)&1)) {
                auto call=ctx;
                call.eax=row;
                CallGuest(call,0x1ba580,{1});
                combatLog("Dockyard final objective activated at camera start\n");
            }
            break;
        }
        dockCamera=ctx.ebx;
        dockPoll={};
    }
    openingAction=0;
    if(coop::seat()<2 || (!lateOpening && !coop::pendingJoin().late)) return false;
    auto track=R32(ctx.edx);
    if(!track) return false;
    for(unsigned id=0x2884a0;id<0x2884e0;id+=8){
        if(R32(id)!=R32(track) || R32(id+4)!=R32(track+4)) continue;
        openingAction=ctx.ebx;
        lateOpening=false;
        combatLog("late join suppress opening speech %x\n",openingAction);
        return true;
    }
    return false;
}
X86_EXTERN_FUNC(__imp__sub_001F14A0);
X86_FUNC(sub_001F14A0) {
    if(dockCamera && ctx.ebx==dockCamera && R32(ctx.esp)==0x1fd44a && coop::enabled()){
        dockPoll=LifeClock::now();
        const auto state=R32(ctx.ebx+0x18);
        __imp__sub_001F14A0(ctx,base);
        const bool pressed=(ctx.eax&255)!=0 || state==4;
        auto flags=coop::dockScene(pressed?unsigned(coop::DockSkip):0u);
        if(state!=4 && (flags&coop::DockSkip)) {
            // The campaign profile can block skipping on a first playthrough.
            // Mirror 1FD4C4's accepted transition once for this track only.
            auto call=ctx;
            call.esi=R32(ctx.ebp+0xc);
            call.edi=0;
            W32(ctx.ebx+0x18,4);
            CallGuest(call,0x1f29b0,{});
            auto mode=R32(ctx.ebx+0x20);
            if(mode==1 || mode==2) {
                call=ctx;
                call.esi=R32(ctx.ebp+0xc);
                call.edi=mode==1?4:8;
                CallGuest(call,0x1f2960,{});
            }
            W32(ctx.ebx+0x1c,R32(0x2893f4));
            auto scene=R32(0x2d12b8),ui=R32(0x2d199c),renderer=R32(0x2d1990);
            if(scene && ui && renderer && G<uint8_t>(scene+0x16b8)) {
                W32(ui+0x3948,R32(0x295c74));
                G<uint8_t>(ui+0x394c)=1;
                call=ctx;
                call.eax=renderer+0x830a0;
                CallGuest(call,0x1571c0,{0,0x3f400000,0x3fa00000});
            }
            combatLog("dock accepted skip %.3f\n",G<float>(ctx.ebx+0x1c));
            ctx.eax&=~255u;
        }
        return;
    }
    if(openingAction && ctx.ebx==openingAction && R32(ctx.esp)==0x1fd44a &&
       coop::seat()>1 && R32(0x2d12b8) && G<uint8_t>(R32(0x2d12b8)+0x16b8)) {
        // Let the stock skip handler finish the camera track and signal the script.
        // State 4 means the skip was accepted. Repeating it resets the
        // native fade timer every frame and leaves the orbit view black.
        if(R32(ctx.ebx+0x18)==4) {
            openingAction=0;
            return __imp__sub_001F14A0(ctx,base);
        }
        combatLog("late join skip title %x state %u\n",ctx.ebx,R32(ctx.ebx+0x18));
        ctx.eax=1;
        ctx.esp+=4;
        return;
    }
    __imp__sub_001F14A0(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001C2420);
X86_FUNC(sub_001C2420) {
    __imp__sub_001C2420(ctx,base);
    ResetCoopAttempt();
}
static void ResetCoopAttempt() {
    replayMap=-1;
    openingAction=0;
    joinGoals={};
    lateOpening=coop::seat()>1 && coop::pendingJoin().late;
    std::memset(lootKey,0,sizeof(lootKey));
    for(auto& ally:allies) ally={};
    standalonePeer=false;
    stageAllyTemplate=soldierTemplate=0;
    pausedPlayer=0;
    failureWorld=0;
    failedMission=localFallen=false;
    dockCamera=0; dockMoved=dockFinished=false; dockPoll={};
    retryBodyAt={};
    for(auto& dropped:droppedBody) dropped=false;
    coop::setEndScreen(false);
    for(auto& peer:extras) peer={};
    netActor=netBrain=netSerial=0;
    if(!coop::useAlly()) return;
    std::memset(seenDeath,0,sizeof(seenDeath));
    std::memset(seenShot,0,sizeof(seenShot));
    for(auto& item:recentBlasts) item={};
    for(auto& item:objectBlasts) item={};
    for(auto& t:rocketEnded) t={};
    std::memset(rocketTags,0,sizeof(rocketTags));
    std::memset(visualRocket,0,sizeof(visualRocket));
    std::memset(seenRocket,0,sizeof(seenRocket));
    std::memset(seenBlast,0,sizeof(seenBlast));
    pushes.clear();
    restingProps.clear();
    publishedActions.clear();
    barrierNodes.clear();
    appliedParts.clear();
    propSamples.clear();
    objectFx.clear();
    for(auto& unit:mission) unit={};
    spawnCounts.clear(); instantiatedWaves.clear(); appliedWaves.clear(); retryAt.clear();
    aid={}; heldLife=0;
    for(auto& pending:donatedPack) pending={};
    coop::setWatch(0); fullHealth=0; clearSince={};
    for(auto& state:animations) state={};
    auto join=coop::pendingJoin();
    attempt=join.mission ? join.attempt : attempt+1;
    waitingForTerrain=false;
    asylumActivate=asylumAdvance=0;
    heldStairs=activateNeighbor=advanceUnit=restoreUnit=townTarget=townSeat=0;
    joinReady=joinTunnel=joinTown=false;
    coop::resetPickups();
    combatLog("mission reset %u\n",attempt);
}
static void InstallPeer(uint32_t brain) {
    if(!brain || !R32(brain+0x8c)) return;
    netBrain=brain;
    netActor=R32(brain+0x8c);
    netSerial=R32(netActor+0x374);
    combatLog("new actor %x brain %x serial %x\n",netActor,netBrain,netSerial);
}
// Treneska and several later stages omit the Veblensk ally entirely.
// Resolve the player's own USA stage archive using the game's relocation
// and character registration routines. Only install the ally descriptor.
static uint32_t AllySkin(X86Context call) {
    auto manager=R32(0x2d1980),resources=R32(0x2d45d8);
    if(!manager || !resources) return false;
    // The previous stage can leave a non-null descriptor pointing into freed storage.
    static uint32_t archive=0;
    static bool failed=false;
    if(failed) return 0;
    if(!archive) {
        failed=true;
        std::vector<uint8_t> file;
        if(!ReadGameFile(R"(D:\levels\level_00\stg_0001\StLevel.bin)",file) ||
           file.size()!=2378464) return false;
        // Vertex buffers must survive the native physical address mask.
        auto addr=mem::AllocContiguous(uint32_t(file.size()),0,0xffffffff,4096);
        if(!addr) return false;
        std::memcpy(HostPtr(addr),file.data(),file.size());
        auto stage=addr+0xa00;
        if(R32(addr+12)!=0xa00 || R32(stage+0x20)!=0x78700 ||
           R32(addr+0x78aa0)!=0x7cc40000 || R32(addr+0x78aa4)!=0x53b1113a) return false;
        // Keep the stage's own resource lookup order. The extra archive
        // has process lifetime, independent of campaign streaming.
        uint32_t dictionaries[22];
        std::memcpy(dictionaries,HostPtr(resources+0xc64),sizeof(dictionaries));
        call.edi=stage;
        CallGuest(call,0xb5e10,{});
        std::memcpy(HostPtr(resources+0xc64),dictionaries,sizeof(dictionaries));
        // The loader masks graphics addresses to physical Xbox memory.
        auto texture=addr+0x23300,mesh=addr+0xb6700;
        W32(texture+4,(texture+128)&0xfffffff);
        if(ReadCString(texture+0x44,16)!="squad_A" || R32(mesh+0x24)!=3) return false;
        for(unsigned i=0;i<3;i++) {
            auto material=R32(mesh+0x38)+G<int16_t>(R32(mesh+0x20)+6*i);
            if(G<uint8_t>(material)!=5) return false;
            W32(material+4,texture);
        }
        // Squad A's Breath_Loc attachment is a separate rigid goggle mesh.
        auto lenses=addr+0xb80, goggles=addr+0xb5e80;
        if(ReadCString(lenses+0x44,24)!="bc1_asr_goggles" || R32(goggles+0x24)!=2) return 0;
        W32(lenses+4,(lenses+128)&0xfffffff);
        for(unsigned i=0;i<2;i++){
            auto material=R32(goggles+0x38)+8*i;
            if(G<uint8_t>(material)!=2) return 0;
            W32(material+4,lenses);
        }
        archive=addr;
        failed=false;
    }
    return archive;
}
static void DressPeer(X86Context call,uint32_t archive,uint32_t actor) {
    // A dead soldier retains its class descriptor after its seat respawns.
    // Key by actor address so neither a respawn nor a test body rewrites it.
    static std::unordered_map<uint32_t,uint32_t> classes;
    auto original=R32(actor+0x320);
    if(!original) return;
    auto& slot=classes[actor];
    if(!slot) slot=mem::AllocSystem(64,16);
    if(!slot || original==slot) return;
    // Keep the stage's animation class. Only this actor gets the ally mesh.
    std::memcpy(HostPtr(slot),HostPtr(original),64);
    W32(slot,archive+0xb6700);
    call.edi=slot;
    W32(slot+4,0x1d);
    CallGuest(call,0x1bde80,{});
    W32(slot+4,R32(original+4));
    W32(slot+0x38,archive+0x78d00);
    W32(actor+0x320,slot);
    call.edx=actor;
    CallGuest(call,0x1c5c60,{});
    // Body already includes the helmet. Replace the template's headgear
    // in slot 1 (J_B_Breath_Loc), leaving the hand and weapon slots alone.
    if(auto head=R32(actor+0x25c)){
        combatLog("peer head %x old %x count %u index %u\n",head,R32(head+12),
                  G<uint8_t>(head+0x1a),G<uint8_t>(head+0x19));
        W32(head+12,archive+0xb5e80);
        W32(head+16,0);
        W32(head+20,0);
        G<uint8_t>(head+0x19)=0;
        G<uint8_t>(head+0x1a)=1;
        G<uint8_t>(actor+0x3a5)=1;
    }
    combatLog("Veblensk skin %x mesh %x\n",archive,R32(slot));
}
// 1D5E00 fills four pointer lists after clearing the previous mission.
// The embedded actor array ends immediately before those list headers.
// Keep the extra actors, their animation workspaces and the pointer lists
// outside the original allocation. The AI's 32-bit handle mask is separate.
namespace {
constexpr unsigned OriginalActors=32, ExtraActors=96, ActorStride=0x3c0;
constexpr unsigned ListSizes[]={128,67,16,48}, NativeSizes[]={32,16,8,8};
constexpr unsigned AnimSlots=44, AnimStride=0x3f9a;
constexpr unsigned ExtraBytes=0x3000;
static thread_local uint32_t extraCursor=0,extraEnd=0;
// The weapon initialiser at 1C280C assumes 13FB70 never fails.
// Its 32 records can stay attached until the dead actor is recycled.
// Extend both parallel arrays before the first NPC takes a record.
struct WeaponStorage {
    uint32_t owner{},records{},order{},block{};
    void restore() {
        if(!owner) return;
        if(R32(0x2d0d60) && R32(R32(0x2d0d60)+0xd3c8) &&
           owner==R32(R32(R32(0x2d0d60)+0xd3c8)+0x14) && R32(owner+0x268)==block) {
            W32(owner+0x268,records);
            W32(owner+0x26c,order);
            W32(owner+0x270,OriginalActors);
        }
        owner=0;
    }
    void install(uint32_t pool) {
        if(owner || !pool || R32(pool+0x270)!=OriginalActors) return;
        records=R32(pool+0x268);
        order=R32(pool+0x26c);
        if(!records || !order) return;
        for(unsigned i=0;i<OriginalActors;i++)
            if(G<uint8_t>(records+128*i+0x78)) return;
        constexpr unsigned capacity=ListSizes[0];
        if(!block) block=mem::AllocSystem(132*capacity,128);
        if(!block) return;
        auto pointers=block+128*capacity;
        for(unsigned i=0;i<capacity;i++) {
            auto dst=block+128*i;
            std::memcpy(HostPtr(dst),HostPtr(records+128*(i%OriginalActors)),128);
            W32(pointers+4*i,dst);
        }
        owner=pool;
        W32(pool+0x268,block);
        W32(pool+0x26c,pointers);
        W32(pool+0x270,capacity);
        combatLog("weapon records %u\n",capacity);
    }
};
static WeaponStorage weapons;
struct SoldierStorage {
    uint32_t block{}, manager{}, anim{}, lists[4]{}, bank{}, used{};
    void restore() {
        if(!manager) return;
        if(manager==R32(0x2d1980) && R32(manager+0x79ac)==block) {
            for(unsigned i=0;i<4;i++) {
                auto list=manager+0x79a0+i*16;
                W32(list+4,NativeSizes[i]);
                W32(list+8,0);
                W32(list+12,lists[i]);
                std::memset(HostPtr(lists[i]),0,NativeSizes[i]*4);
            }
        }
        if(anim==R32(0x2d12c8) && R32(anim+0x8fc)==block+0x500) {
            std::memcpy(HostPtr(used),HostPtr(block+0x700),4*AnimSlots);
            W32(anim+0x8fc,bank);
            W32(anim+0x900,used);
            W32(anim+0x90c,AnimSlots);
        }
        manager=0;
    }
    void install(X86Context call,uint32_t m) {
        auto ac=R32(0x2d12c8);
        if(!m || !ac || manager || m!=R32(0x2d1980) || R32(m+0x79a8)!=OriginalActors ||
           R32(m+0xa0)!=0x28c1e8 || R32(ac+0xf4)!=33 || R32(ac+0x90c)!=AnimSlots ||
           R32(ac+0x908)!=AnimStride || !R32(ac+0x8fc) || !R32(ac+0x900)) {
            combatLog("soldier storage: unsupported manager layout\n");
            return;
        }
        for(unsigned i=0;i<4;i++) {
            auto list=m+0x79a0+i*16;
            lists[i]=R32(list+12);
            if(!lists[i] || R32(list+4)!=NativeSizes[i] || (i && R32(list+8))) return;
        }
        constexpr unsigned bytes=0x1000+ExtraActors*(ExtraBytes+AnimStride);
        if(!block) block=mem::AllocSystem(bytes,128);
        if(!block) return;
        std::memset(HostPtr(block),0,bytes);
        bank=R32(ac+0x8fc);
        used=R32(ac+0x900);
        auto keys=block+0x500, active=block+0x700;
        auto data=block+0x1000, buffers=data+ExtraActors*ExtraBytes;
        std::memcpy(HostPtr(keys),HostPtr(bank),4*AnimSlots);
        // Reserve the original indices while 17EAE0 chooses free workspaces.
        std::memcpy(HostPtr(active),HostPtr(bank),4*AnimSlots);
        for(unsigned i=0;i<ExtraActors;i++) W32(keys+4*(AnimSlots+i),buffers+AnimStride*i);
        W32(ac+0x8fc,keys);
        W32(ac+0x900,active);
        W32(ac+0x90c,AnimSlots+ExtraActors);
        auto oldSlot=R32(ac+0xf0),oldIndex=R32(ac+0x8f8);
        auto oldArena=R32(0x2d164c),oldMode=R32(0x2d1654);
        auto align0=R32(0x2d1300),align1=R32(0x2d148c);
        bool ready=true;
        for(unsigned i=0;i<ExtraActors;i++) {
            auto actor=data+ExtraBytes*i;
            W32(actor,0x28c1e8);
            // The constructor obtains its controller through the last
            // pointer of a 33-entry table, then advances its cursor.
            W32(ac+0xf0,actor+ActorStride);
            W32(ac+0xf4,32);
            extraCursor=actor+0x700;
            extraEnd=actor+ExtraBytes;
            call.ebx=actor;
            CallGuest(call,0x1e03d0,{0});
            extraCursor=extraEnd=0;
            if(R32(actor+0x328)!=actor+ActorStride ||
               R32(actor+ActorStride+0xac)!=AnimSlots+i || !R32(actor+0x354) ||
               !R32(actor+0x34c) || !R32(actor+0x350)) {ready=false;break;}
            G<uint8_t>(actor+0x2ba)=2;
            W32(actor+0x298,actor+0x600);
            W32(actor+0x250,m+0x79a0);
            W32(block+4*(OriginalActors+i),actor);
        }
        W32(ac+0xf0,oldSlot);
        W32(ac+0xf4,33);
        W32(ac+0x8f8,oldIndex);
        W32(0x2d164c,oldArena);
        W32(0x2d1654,oldMode);
        W32(0x2d1300,align0);
        W32(0x2d148c,align1);
        std::memcpy(HostPtr(active),HostPtr(used),4*AnimSlots);
        manager=m;
        anim=ac;
        if(!ready) {
            restore();
            combatLog("soldier storage: constructor rejected\n");
            return;
        }
        std::memcpy(HostPtr(block),HostPtr(lists[0]),OriginalActors*4);
        auto cursor=block;
        for(unsigned i=0;i<4;i++) {
            auto list=m+0x79a0+i*16;
            W32(list+4,ListSizes[i]);
            W32(list+12,cursor);
            cursor+=ListSizes[i]*4;
        }
        W32(m+0x79a8,ListSizes[0]);
        W32(m+0x8530,ListSizes[1]+ListSizes[2]);
        combatLog("soldier storage: %u free, %u active, %u dying, %u dead\n",
                  ListSizes[0],ListSizes[1],ListSizes[2],ListSizes[3]);
    }
};
static SoldierStorage soldiers;
}
// Redirect only allocations made by the extra constructors on this thread.
X86_EXTERN_FUNC(__imp__sub_001F3FC0);
X86_FUNC(sub_001F3FC0) {
    if(extraCursor) {
        auto start=(extraCursor+127u)&~127u;
        if(start<=extraEnd && ctx.edi<=extraEnd-start) {
            extraCursor=start+ctx.edi;
            ctx.eax=start;
            ctx.esp+=4;
            return;
        }
    }
    __imp__sub_001F3FC0(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_0013FB70);
X86_FUNC(sub_0013FB70) {
    if(soldiers.manager && !weapons.owner) weapons.install(ctx.eax);
    __imp__sub_0013FB70(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001D5E00);
X86_FUNC(sub_001D5E00) {
    auto manager=ctx.edi;
    __imp__sub_001D5E00(ctx,base);
    if((ctx.eax&255) && coop::enabled()) soldiers.install(ctx,manager);
}
X86_EXTERN_FUNC(__imp__sub_001DA3A0);
X86_FUNC(sub_001DA3A0) {
    auto manager=ctx.esi;
    __imp__sub_001DA3A0(ctx,base);
    if(manager && manager==soldiers.manager) {weapons.restore(); soldiers.restore();}
}
// Native gun and fire-mode allocators scan signed byte indices without
// bounds checks. Replace both arrays only when the game resets all flags.
// Restore before the next solo mission, after native weapon teardown.
static uint32_t gunMemory{}, originalGuns[4]{};
X86_EXTERN_FUNC(__imp__sub_001CEED0);
X86_FUNC(sub_001CEED0) {
    auto pool=ctx.esi;
    if(gunMemory && R32(pool+4)==gunMemory)
        std::memcpy(HostPtr(pool+4),originalGuns,sizeof(originalGuns));
    __imp__sub_001CEED0(ctx,base);
    if(!coop::enabled() || !(ctx.eax&255) || pool!=R32(0x2d12d0)) return;
    constexpr unsigned count=128, bytes=count*(0x110+1+0x24+1);
    if(!gunMemory) gunMemory=mem::AllocSystem(bytes,128);
    if(!gunMemory) return;
    std::memcpy(originalGuns,HostPtr(pool+4),sizeof(originalGuns));
    std::memset(HostPtr(gunMemory),0,bytes);
    W32(pool+4,gunMemory);
    W32(pool+8,gunMemory+count*0x110);
    W32(pool+12,gunMemory+count*0x111);
    W32(pool+16,gunMemory+count*0x135);
}
static bool GunRoom() {
    auto pool=R32(0x2d12d0);
    if(!pool) return false;
    // A failed upgrade must not let the allocator hand 1457C0 a null
    // record. Leave headroom for equipment changes and the local player.
    auto service=R32(0x2d0d60);
    auto owner=service?R32(service+0xd3c8):0;
    auto resources=owner?R32(owner+0x14):0;
    if(resources && R32(resources+0x268)) {
        unsigned free=0;
        for(unsigned i=0;i<R32(resources+0x270) && free<2;i++)
            if(!G<uint8_t>(R32(resources+0x268)+128*i+0x78)) ++free;
        if(free<2) return false;
    }
    bool extended=gunMemory && R32(pool+4)==gunMemory;
    auto available=[](uint32_t flags,unsigned count,unsigned need) {
        if(flags) for(unsigned i=0;i<count;i++)
            if(!G<uint8_t>(flags+i) && !--need) return true;
        return false;
    };
    return available(R32(pool+8),extended?128:47,5) &&
           available(R32(pool+16),extended?128:50,10);
}

// The native eviction policy excludes friendly actors. A full list of
// co-op bodies then returns null, stranding new corpses in the dying list.
X86_EXTERN_FUNC(__imp__sub_001C4A90);
X86_FUNC(sub_001C4A90) {
    auto list=ctx.edx,caller=R32(ctx.esp);
    __imp__sub_001C4A90(ctx,base);
    if(ctx.eax || !soldiers.manager || (caller!=0x1e68d1 && caller!=0x1da26a)) return;
    if(list!=soldiers.manager+(caller==0x1e68d1?0x79d0:0x79c0)) return;
    for(unsigned i=0;i<R32(list+4);i++) {
        auto a=R32(R32(list+12)+4*i);
        if(!a || a==Player() || R32(a+0x250)!=list || !R32(a+0x384)) continue;
        if(!ctx.eax || R32(a+0x374)<R32(ctx.eax+0x374)) ctx.eax=a;
    }
}
// Death controllers are embedded in groups of eight. Append a second
// group to the native free chain and run its update and teardown passes.
static uint32_t moreDeaths{};
static bool extraDeathsActive{};
X86_EXTERN_FUNC(__imp__sub_001F62E0);
X86_FUNC(sub_001F62E0) {
    auto owner=ctx.eax;
    __imp__sub_001F62E0(ctx,base);
    if(!soldiers.manager || owner!=R32(0x2d19b0)) return;
    if(!moreDeaths) moreDeaths=mem::AllocSystem(0x2ca0,128);
    if(!moreDeaths) return;
    auto call=ctx;
    std::memset(HostPtr(moreDeaths),0,0x2ca0);
    CallGuest(call,0x14650,{moreDeaths});
    call.eax=moreDeaths;
    CallGuest(call,0x1f9a50,{});
    CallGuest(call,0x1f62e0,{});
    W32(owner+0xc0,R32(moreDeaths+0x18));
    extraDeathsActive=true;
    combatLog("death controllers ready\n");
}
// Ragdolls bypass 1801B0 entirely. Sample the native constraints while
// they still belong to this soldier, even if its render update was culled.
static void SyncFallingBodies(X86Context call,uint32_t owner) {
    struct Watch { uint32_t actor,serial; float upright; unsigned nudges; };
    static Watch watch[16]{};
    for(unsigned i=0;i<8;i++) {
        auto& w=watch[i+(owner==moreDeaths?8:0)];
        auto controller=owner+0x20+i*0x590;
        if(!G<uint8_t>(controller+0x88)) { w={}; continue; }
        auto actor=R32(controller+0x8c);
        if(!actor || actor==Player() || R32(actor+0x324)!=controller ||
           R32(actor+0x384)!=1 || !G<uint8_t>(actor+0x3a8)) continue;
        auto physics=R32(actor+0x348),ac=R32(actor+0x328);
        if(!physics || !ac || R32(ac)!=actor) continue;
        auto rig=R32(ac+0x50),state=R32(ac+0x54);
        if(!rig || !state || !R32(state+0x50) || !R32(rig+0x34)) continue;
        CallGuest(call,0xdd6a0,{physics,R32(state+0x50),R32(rig+0x34)});

        // A frozen standing rig has both an upright root and a tall
        // world-space bone span. Ignore kneeling, tumbling and settled rigs.
        auto serial=R32(actor+0x374);
        if(w.actor!=actor || w.serial!=serial) w={actor,serial,0,0};
        if(w.nudges>=2) continue;
        auto n=G<uint16_t>(state+0x5e);
        if(n!=25 || !(G<float>(actor+0x84)>.90f)) { w.upright=0; continue; }
        float low=999,high=-999;
        for(unsigned j=0;j<n;j++) {
            auto bone=R32(state+0x50)+64*j+48;
            float y=0;
            for(unsigned k=0;k<3;k++) y+=G<float>(bone+4*k)*G<float>(actor+0x74+16*k);
            low=std::min(low,y); high=std::max(high,y);
        }
        if(!(high-low>1.3f && high-low<2.2f)) { w.upright=0; continue; }
        auto clock=R32(0x2d45d4);
        if(!clock) continue;
        w.upright+=std::clamp(G<float>(clock+0x1c),0.f,.1f);
        if(w.upright<(w.nudges ? .35f : .22f)) continue;
        // Reuse the native death impulse at zero local offset while still upright.
        // Never re-enter the kill factory or touch released constraints.
        static const auto center=mem::AllocSystem(16,16);
        if(!center) continue;
        std::memset(HostPtr(center),0,16);
        w.upright=0;
        ++w.nudges;
        call.eax=actor+0x90;
        CallGuest(call,0xdc960,{physics,1,center,std::bit_cast<uint32_t>(3.5f)});
        combatLog("ragdoll recovery P%d %x span %.2f\n",coop::seat(),actor,high-low);
    }
}
X86_EXTERN_FUNC(__imp__sub_001F6280);
X86_FUNC(sub_001F6280) {
    auto owner=ctx.eax;
    auto call=ctx;
    if(coop::useAlly() && owner && owner==R32(0x2d19b0)) {
        SyncFallingBodies(ctx,owner);
        if(extraDeathsActive) SyncFallingBodies(ctx,moreDeaths);
    }
    __imp__sub_001F6280(ctx,base);
    if(!extraDeathsActive || owner!=R32(0x2d19b0)) return;
    call.eax=moreDeaths;
    __imp__sub_001F6280(call,base);
}
X86_EXTERN_FUNC(__imp__sub_001F6230);
X86_FUNC(sub_001F6230) {
    if(extraDeathsActive && R32(ctx.esp+4)==R32(0x2d19b0)) {
        extraDeathsActive=false;
        auto call=ctx;
        CallGuest(call,0x1f6230,{moreDeaths});
    }
    __imp__sub_001F6230(ctx,base);
}
// The physics world reserves two full-body constraints. During a burst,
// retry the transition instead of finalising a standing animation when
// both are busy. Keep updating the other controllers and the simulation.
X86_EXTERN_FUNC(__imp__sub_001FCB30);
X86_FUNC(sub_001FCB30) {
    if(coop::useAlly()) {
        auto controller=R32(ctx.ecx+0x10), world=R32(0x2d45f4);
        auto actor=controller?R32(controller+0x8c):0;
        if(world && actor && actor!=Player() && R32(actor+0x324)==controller &&
           R32(actor+0x384)==1 && !R32(actor+0x348) && R32(actor+0x328) &&
           G<uint8_t>(R32(actor+0x328)+0x235) && R32(controller+0x57c)<9) {
            // State 8 requests full physics. The native allocator also
            // requires a slot priority above its -1 sentinel.
            auto ready=[&](uint32_t i) {
                return !G<uint8_t>(world+0x8b40+i) && G<float>(world+0x8b1c+i*0x1c)>-1.f;
            };
            if(!ready(0) && !ready(1)) {
                ctx.esp+=4;
                return;
            }
            G<uint8_t>(controller+0x585)=1;
            combatLog("ragdoll request P%d %x\n",coop::seat(),actor);
        }
    }
    __imp__sub_001FCB30(ctx,base);
}
// The first three extension entries are puppets. The following 48
// extend the inline NPC array for the generated AI passes.
namespace peerAI {
constexpr unsigned N=51, peers=3, stride=0x1fe0;
static uint32_t owner,storage;
static bool expanded;
static uint32_t spare(uint32_t ai) {
    if(!expanded || ai!=owner || !storage || !coop::enabled() || R32(ai+0x22ccc)!=16+N) return 0;
    // Native teardown pushes released controllers back on the shared
    // stack. Detach puppet entries before any campaign factory can pop one.
    auto link=ai+0x22cdc;
    for(unsigned i=0;i<16+N;++i) {
        auto b=R32(link);
        if(!b) break;
        if(b>=storage && b<storage+peers*stride) W32(link,R32(b+0x1f00));
        else link=b+0x1f00;
    }
    for(unsigned i=0;i<peers;i++) {
        auto b=storage+i*stride;
        if(!G<uint8_t>(b+0x88)) return b;
    }
    return 0;
}
}
uint32_t coopBrainExtension() {
    using namespace peerAI;
    return expanded && owner && coop::enabled() && R32(0x2d1988)==owner &&
           R32(owner+0x22ccc)==16+N ? storage+peers*stride:0;
}
X86_EXTERN_FUNC(__imp__sub_001AE8D0);
X86_FUNC(sub_001AE8D0) {
    using namespace peerAI;
    auto ai=ctx.esi;
    static auto boot=mem::AllocSystem(0x200000,128);
    extraCursor=boot;
    extraEnd=boot+0x200000;
    __imp__sub_001AE8D0(ctx,base);
    extraCursor=extraEnd=0;
    expanded=R32(ai+0x22ccc)==16+N;
    if(!expanded) return;
    if(!storage) storage=mem::AllocSystem(N*stride+16,128);
    if(!storage) { W32(ai+0x22ccc,16); expanded=false; return; }
    auto temp=storage+N*stride;
    const auto nativeTurns=R32(ai+turnCount);
    auto call=ctx;
    for(unsigned i=0;i<N;i++) {
        auto b=storage+i*stride;
        call.ecx=b;
        CallGuest(call,0x145a0,{});
        CallGuest(call,0x1c4550,{b});
        // The constructor appends one scheduler turn per controller. Share
        // each native NPC's turn with three more, leaving the engine's other
        // turns untouched. Puppets never think, even on the ~0u skip tick.
        W32(ai+turnCount,nativeTurns);
        W32(b+brainTurn,i<peers ? ~1u : R32(ai+0x2b00+((i-peers)%16)*stride+brainTurn));
        W32(b+0x1f04,i<peers?64+i:16+i-peers);
        for(auto off:{0x970u,0x9e0u}) {
            W32(temp,0);
            call.ecx=R32(0x2b7518);
            auto status=CallGuest(call,R32(R32(call.ecx)+0x14),{0x28,temp});
            auto addr=R32(temp);
            if(R32(0x2b751c)) CallGuest(call,R32(0x2b751c),{addr,0x28,status});
            if(!addr) { W32(ai+0x22ccc,16); expanded=false; return; }
            call.ecx=addr;
            auto handle=CallGuest(call,0x58190,{});
            W32(b+off,handle);
            call.ecx=handle;
            CallGuest(call,0x58220,{0x32});
            W32(b+off-0x50,R32(b+0x8c4));
        }
    }
    owner=ai;
}
X86_EXTERN_FUNC(__imp__sub_00190E00);
X86_FUNC(sub_00190E00) {
    using namespace peerAI;
    auto ai=ctx.edi;
    __imp__sub_00190E00(ctx,base);
    if(!(ctx.eax&255) || !expanded || owner!=ai) return;
    auto reg=ai+0x22cc4;
    for(unsigned i=0;i<N;i++) {
        auto b=storage+i*stride;
        G<uint8_t>(b+0x88)=0;
        W32(b+0x8c,0);
    }
    if(coop::enabled()) {
        std::memset(HostPtr(R32(reg+4)),0,16+N);
        auto link=ai+0x22cdc;
        for(unsigned i=0;i<16 && R32(link);++i) link=R32(link)+0x1f00;
        for(unsigned i=peers;i<N;i++) {
            auto b=storage+i*stride;
            W32(link,b);
            link=b+0x1f00;
        }
        W32(link,0);
    }
    W32(reg+8,coop::enabled()?16+N:16);
    combatLog("peer controllers %x registry %u\n",storage,R32(reg+8));
}
X86_EXTERN_FUNC(__imp__sub_001CC980);
X86_FUNC(sub_001CC980) {
    auto b=ctx.ecx;
    __imp__sub_001CC980(ctx,base);
    if(peerAI::storage && b>=peerAI::storage && b<peerAI::storage+peerAI::peers*peerAI::stride)
        peerAI::spare(R32(0x2d1988));
}
X86_EXTERN_FUNC(__imp__sub_001B3420);
void CoopAiTick(X86Context& ctx,uint8_t* base) {
    using namespace peerAI;
    completedAI=0;
    due=0;
    const auto manager=ctx.ebx;
    const auto current=R32(manager+turn);
    __imp__sub_001B3420(ctx,base);
    if(!expanded || !owner || manager!=owner || !coop::enabled() || owner!=R32(0x2d1988)) return;
    // The native loop advances its cursor after the first 16 brains.
    // Extended brains must observe the same turn, including skipped frames.
    const auto next=R32(manager+turn);
    W32(manager+turn,current);
    for(unsigned i=0;i<N;++i) {
        auto b=storage+i*stride;
        if(!G<uint8_t>(b+0x88)) continue;
        auto call=ctx;
        call.ecx=b;
        CallGuest(call,R32(R32(b)),{});
    }
    W32(manager+turn,next);
    if(stress && (current!=~0u || due))
        combatLog("AI turn %u/%u due %016llx\n",current,R32(manager+turnCount),static_cast<unsigned long long>(due));
    if(combatTrace) {
        static unsigned samples;
        if(++samples%60==0) combatLog("native AI per tick %016llx\n",static_cast<unsigned long long>(completedAI));
    }
}
static bool CoopNpcSlotAvailable();
// The corpse list and active list share the type-1 registry. Only recycle
// registered bodies already handed to the native dead-actor manager.
static bool MakeSoldierRoom(X86Context call,uint32_t manager) {
    if(CoopNpcSlotAvailable()) return true;
    auto dead=manager+0x79d0, entries=R32(dead+12), capacity=R32(dead+4);
    if(!entries || !capacity || capacity>ListSizes[3] || !R32(dead+8)) return false;
    uint32_t victim=0;
    auto registry=R32(0x2d1988)+0x22cc4;
    for(unsigned i=0;i<capacity;++i) {
        auto actor=R32(entries+4*i);
        if(!actor || actor==Player() || R32(actor+0x384)!=2 || R32(actor+0xc4)!=1 ||
           G<float>(actor+0x2f0)>0) continue;
        auto entry=R32(actor+0x344);
        if(!entry || R32(entry+0x20)!=actor) continue;
        for(unsigned n=0;n<R32(registry+8);++n) {
            if(R32(R32(registry)+4*n)!=entry || !G<uint8_t>(R32(registry+4)+n)) continue;
            if(!victim || R32(actor+0x374)<R32(victim+0x374)) victim=actor;
            break;
        }
    }
    if(!victim) return false;
    CallGuest(call,0x1da1a0,{manager,victim});
    bool freed=CoopNpcSlotAvailable();
    combatLog("soldier recycled corpse %x available %d\n",victim,int(freed));
    return freed;
}
// Encounter and ally descriptors live in recyclable streaming units.
// 1AF880 reads descriptor+8/+12 and definition+16, then retains the
// definition on the actor. Never carry the streamed addresses into death.
static bool SoldierData(uint32_t addr,unsigned size) {
    if(addr<mem::kUserLow || addr>UINT32_MAX-size) return false;
    return mem::IsCommitted(addr) && mem::IsCommitted(addr+size-1);
}
static uint32_t SaveSoldierTemplate(uint32_t d,bool ally) {
    if(!SoldierData(d,16)) return 0;
    const auto def=R32(d+4);
    if(!SoldierData(def,0x60) || (def&15)) return 0;
    // Separate, aligned, process-lifetime storage for both spawn sources.
    static uint32_t slots[2]{};
    auto& dst=slots[ally];
    if(!dst) dst=mem::AllocSystem(0x70,16);
    if(!dst) return 0;
    std::memcpy(HostPtr(dst),HostPtr(d),16);
    std::memcpy(HostPtr(dst+16),HostPtr(def),0x60);
    W32(dst+4,dst+16);
    return dst;
}
static ExtraPeer CreateSoldier(X86Context call,uint32_t d,int index) {
    if(stageAllyTemplate) d=stageAllyTemplate;
    if(!SoldierData(d,16) || (!stageAllyTemplate && (R32(d)<3 || R32(d)>9 || R32(d)==6))) return {};
    auto manager=R32(0x2d1988),def=R32(d+4);
    if(!manager || !SoldierData(def,0x60) || (def&15) || (!peerAI::spare(manager) && !R32(manager+0x22cdc)) || !R32(kWorld)) return {};
    auto gun=R32(Player()+0x29c);
    auto weapon=gun?R32(gun+0xe8):0;
    if(!weapon) return {};
    auto type=stageAllyTemplate?0x1fu:R32(d)+0x21;
    auto model=stageAllyTemplate?1u:unsigned(G<uint8_t>(def+0x57));
    auto classes=R32(0x2d1980);
    if(!classes || !R32(classes+0x7a20+64*type)) return {};
    if(index==4 && R32(classes+0x79b8)>=R32(classes+0x79b4)) return {};
    if(!MakeSoldierRoom(call,classes)) return {};
    auto archive=AllySkin(call);
    if(!archive) return {};
    call.edx=R32(0x2d1980);
    if(!(CallGuest(call,0x1e6860,{})&255)) return {};
    call.ecx=d;
    call.edi=manager+0xfa4;
    combatLog("fallback template %x model %u class %x\n",d,model,type);
    auto reserved=peerAI::spare(manager);
    if(reserved) {
        W32(reserved+0x1f00,R32(manager+0x22cdc));
        W32(manager+0x22cdc,reserved);
    }
    auto brain=CallGuest(call,0x1af880,{type,model,0x434f4f50u+unsigned(index),0x50454552,def,R32(weapon),R32(weapon+4),0,0,0,0xffffffff,0});
    auto actor=brain?R32(brain+0x8c):0;
    if(!actor) return {};
    DressPeer(call,archive,actor);
    return {actor,brain,R32(actor+0x374)};
}
static void EnsurePeer(X86Context call,uint32_t d) {
    // Prefer a class already instantiated by the stage. Naszran starts
    // with a friendly soldier and an unloaded enemy encounter template.
    if(netActor && !PrimaryLive()) {
        combatLog("released peer %x serial %u\n",netActor,netSerial);
        netActor=netBrain=netSerial=0;
        standalonePeer=false;
    }
    if(failedMission) return;
    // Class 0x27 requires an encounter object at +0x48 (1D2271).
    // Stand-ins have no encounter. Wait for a compatible template and
    // keep the previous one available for local death bodies.
    if(!stageAllyTemplate && R32(d)+0x21==0x27) return;
    if(!stageAllyTemplate && !soldierTemplate)
        soldierTemplate=SaveSoldierTemplate(d,false);
    int index=0;
    int mainSeat=coop::seat()==1?2:1;
    // A reserved seat, lobby connection or orbiting joiner has no soldier.
    if(netActor || droppedBody[mainSeat] || !coop::remoteSoldierReady(mainSeat)) {
        for(int i=1;i<4;i++) {
            if(i+1==mainSeat || extras[i].live() || droppedBody[i+1]) continue;
            if(coop::remoteSoldierReady(i+1)) {index=i;break;}
        }
        if(!index) return;
    }
    auto peer=CreateSoldier(call,d,index);
    if(!peer.actor) return;
    if(index) {
        extras[index]=peer;
        combatLog("extra P%d actor %x brain %x\n",index+1,peer.actor,peer.brain);
    } else {
        InstallPeer(peer.brain);
        standalonePeer=netActor!=0;
    }
}
X86_EXTERN_FUNC(__imp__sub_001B3070);
X86_FUNC(sub_001B3070) {
    auto a=ctx.eax,d=R32(a+0x18);
    if(arena::active && d && R32(d)>=3 && R32(d)<=9) {ctx.esp+=4;return;}
    if(!coop::useAlly() || !d || R32(d)<3 || R32(d)>9)
        return __imp__sub_001B3070(ctx,base);
    EnsurePeer(ctx,d);
    auto node=R32(d+8),spawn=EncounterSpawn(d,R32(a+0x40));
    auto actor=R32(a+0x24);
    bool occupied=actor && R32(actor+0x384)<=1;
    coop::Encounter remote{};
    bool fresh=coop::encounter(node,remote,MissingWave);
    bool fixture=authorityTest && spawn==0x5039c59a;
    if(coop::controlsEnemies()) {
        // Optional load test. Offer each mission encounter once to the
        // native allocator, preserving its actor and resource limits.
        static const bool spread=authorityTest==false && combatTrace &&
            std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_SPREAD");
        if(spread && !occupied && !spawnCounts[spawn] && netActor) {
            static auto start=std::chrono::steady_clock::now();
            static auto next=start+std::chrono::seconds(25);
            auto now=std::chrono::steady_clock::now();
            if(now>=next && now-start<std::chrono::seconds(55)) {
                next=now+std::chrono::milliseconds(300);
                G<uint8_t>(a+0x28)=1;
                G<uint16_t>(a+0x2a)=0x101;
                W32(a+0x2c,1);
                G<float>(a+0x30)=0;
            }
        }
        if(npcRoute && spawn==routeSpawn && !occupied && !spawnCounts[spawn] && netActor) {
            static unsigned polls=0;
            if(++polls%15==0) if(auto file=std::fopen("npc.txt","r")) {
                unsigned id=0;
                if(std::fscanf(file,"%u",&id)==1 && id) {
                    G<uint8_t>(a+0x28)=1;
                    G<uint16_t>(a+0x2a)=0x101;
                    W32(a+0x2c,1);
                    G<float>(a+0x30)=0;
                }
                std::fclose(file);
            }
        }
        unsigned sharedNext=0;
        auto history=coop::waveProgress(node,spawn,&sharedNext);
        auto& next=spawnCounts[spawn];
        next=std::max(next,sharedNext);
        auto& applied=appliedWaves[WaveId(node,spawn)];
        if(history.next>applied){
            // Reconcile once on takeover. Afterwards the native script can
            // legitimately re-arm the same node for a later objective.
            if(history.remaining!=0xffffffffu && R32(a+0x2c)>history.remaining)
                W32(a+0x2c,history.remaining);
            applied=history.next;
        }
        auto pollSpawner=[&](){
            unsigned before=spawnCounts[spawn];
            __imp__sub_001B3070(ctx,base);
            unsigned after=spawnCounts[spawn];
            if(after>before){
                applied=after;
                coop::recordWave({node,spawn,after,R32(a+0x2c)});
            }
        };
        int requester=coop::requestingSeat({node,spawn,spawnCounts[spawn]});
        // The remote script reached the native activation gates. The owner
        // still decides occupancy, wave identity, cooldown and final creation.
        coop::Pose visitor{};
        bool requested=requester && !occupied && R32(a+0x2c) &&
                       (!history.next || G<uint8_t>(a+0x28) || R32(a+0x3c)!=1) && coop::seatPose(requester,visitor) &&
                       !(visitor.trigger&coop::Down) && !(visitor.equipped&coop::Fallen);
        // Fixture holds the parking encounter on P1 until P2 requests it.
        if(fixture && !occupied && !requested) {G<uint8_t>(a+0x28)=0;ctx.esp+=4;return;}
        if(requested) {
            auto gates=G<uint16_t>(a+0x2a);
            auto active=G<uint8_t>(a+0x28);
            auto wave=spawnCounts[spawn];
            // A client may cross a local activation volume before the owner.
            // Borrow its gates for one poll only. Never reset a native timer.
            G<uint16_t>(a+0x2a)=0x101;
            G<uint8_t>(a+0x28)=1;
            pollSpawner();
            G<uint16_t>(a+0x2a)=gates;
            if(!active) G<uint8_t>(a+0x28)=0;
            if(spawnCounts[spawn]>wave)
                combatLog("host accepts trigger %x wave %u P%d\n",spawn,wave,requester);
            return;
        }
        return pollSpawner();
    }
    if(authorityTest && spawn==0x5039d1eb) G<uint8_t>(a+0x28)=0;
    if(occupied) {
        auto unit=TrackedEnemy(actor);
        // A released slot can already belong to a different encounter.
        if(!fresh || !remote.spawn || !unit) {ctx.esp+=4;return;}
    }
    // A script can queue the next soldier before the current wave dies.
    // Match the full native ID captured at creation, not the queued ID.
    auto overrideId=R32(a+0x40),overrideGroup=R32(a+0x44);
    bool approved=fresh && remote.spawn;
    if(approved) spawn=remote.spawn;
    bool useDefault=approved && spawn==EncounterSpawn(d,0) &&
                    remote.spawnHigh==R32(R32(d+4)+0x24);
    // Distinct encounter nodes may share a spawn ID. Arriving at a
    // later wave first cannot invalidate older, still-authorized soldiers.
    bool restore=approved && instantiatedWaves.count(WaveId(spawn,remote.wave));
    if(restore) {
        // Native script cleanup can free the local proxy early. Wait for a
        // second snapshot before rebuilding it, and never duplicate an actor.
        auto& retry=retryAt[node];
        auto now=std::chrono::steady_clock::now();
        if(!retry.time_since_epoch().count()) retry=now+std::chrono::milliseconds(350);
        if(now<retry) {ctx.esp+=4;return;}
        retry=now+std::chrono::seconds(1);
    } else retryAt.erase(node);
    if(approved) {
        // An old body may still own a registry entry here even though
        // the area owner already recycled it. Leave the wave pending if full.
        auto manager=R32(0x2d1980);
        if(!manager || !MakeSoldierRoom(ctx,manager)) {ctx.esp+=4;return;}
        // Consume the local script slot only after native construction succeeds.
        auto active=G<uint8_t>(a+0x28);
        auto gates=G<uint16_t>(a+0x2a);
        auto remaining=R32(a+0x2c),timer=R32(a+0x30);
        repairing=restore;
        repairDamage=0;
        if(restore) for(auto& e:mission)
            if(e.node==node && e.spawn==spawn && e.wave==remote.wave) repairDamage=e.guestDamage;
        G<uint8_t>(a+0x28)=1;
        G<uint16_t>(a+0x2a)=0x101;
        if(!R32(a+0x2c)) W32(a+0x2c,1);
        G<float>(a+0x30)=0;
        if(spawn!=EncounterSpawn(d,overrideId))
            combatLog("host node %x spawn %x wave %u override %x\n",node,spawn,remote.wave,overrideId);
        W32(a+0x40,useDefault?0:spawn);
        W32(a+0x44,useDefault?0:remote.spawnHigh);
        auto priorWave=selectedWave;
        selectedWave=remote;
        if(occupied) W32(a+0x24,0);
        __imp__sub_001B3070(ctx,base);
        if(occupied && !R32(a+0x24)) W32(a+0x24,actor);
        selectedWave=priorWave;
        W32(a+0x40,overrideId);
        W32(a+0x44,overrideGroup);
        repairing=false;
        if(restore) {
            W32(a+0x2c,remaining);
            W32(a+0x30,timer);
            G<uint8_t>(a+0x28)=active;
            if(auto current=TrackedEnemy(R32(a+0x24));current && current->node==node && !R32(current->actor+0x384)) combatLog("roster repair %x wave %u\n",spawn,remote.wave);
        }
        G<uint16_t>(a+0x2a)=gates;
        if(!active) G<uint8_t>(a+0x28)=0;
        if(!restore && instantiatedWaves.count(WaveId(spawn,remote.wave)))
            combatLog("guest accepted %x wave %u active %d\n",spawn,remote.wave,active);
        return;
    }
    if(G<uint8_t>(a+0x28) && R32(a+0x2c) && G<uint8_t>(a+0x2a) && G<uint8_t>(a+0x2b))
        coop::requestEncounter({node,spawn,spawnCounts[spawn]});
    ctx.esp+=4;
}
// 1899F0 uses a separate type-1 registry, smaller than the actor pool.
// Return the factory's normal out-of-space result before consuming a brain
// or advancing the wave. Removal also requires a valid registry entry.
static bool CoopNpcSlotAvailable() {
    const auto world=R32(0x2d1988);
    if(!world || !GunRoom()) return false;
    // All lists share 128 actors. Simultaneous deaths can leave the
    // free list empty even with room in the active list.
    if(soldiers.manager && !R32(soldiers.manager+0x79a8)) return false;
    const auto pool=world+0x22c48+0x7c;
    const auto flags=R32(pool+4), slots=R32(pool), count=R32(pool+8);
    if(!flags || !slots) return false;
    for(uint32_t n=0;n<count;++n)
        if(!G<uint8_t>(flags+n)) return R32(slots+4*n)!=0;
    return false;
}
X86_EXTERN_FUNC(__imp__sub_001AF880);
X86_FUNC(sub_001AF880) {
    if(coop::enabled() && R32(ctx.esp+16)!=0x50454552) peerAI::spare(R32(0x2d1988));
    if(coop::enabled() && !CoopNpcSlotAvailable()) {
        if(combatTrace) combatLog("NPC registry full, declined factory %x\n",R32(ctx.esp));
        ctx.eax=0;
        ctx.esp+=0x34;
        return;
    }
    X86Context copy=ctx;
    uint32_t sp=ctx.esp;
    __imp__sub_001AF880(ctx,base);
    if(!ctx.eax || !coop::enabled()) return;
    uint32_t actor=R32(ctx.eax+0x8c);
    if(!actor) return;
    float* pos=&G<float>(actor+0xa0);
    if(coop::useAlly() && (R32(sp)==0x1b2b48 || R32(sp)==0x1b2ab4 || R32(sp)==0x1b2a24)) {
        if(failedMission) return;
        auto key=R32(sp+12);
        if(!key) key=R32(sp+16);
        key=coop::soldierKey(key,encounterNode);
        for(auto& a:allies) if(a.key==key) a={};
        for(auto& a:allies) if(key && (!a.actor || a.serial!=R32(a.actor+0x374) || R32(a.actor+0x384))) {
            a={actor,R32(actor+0x374),key,{}};
            combatLog("campaign ally %x actor %x brain %x seat %d\n",key,actor,ctx.eax,coop::seat());
            break;
        }
    }
    if(coop::useAlly() && !stageAllyTemplate && R32(sp)==0x1b2b48 && R32(sp+4)==0x1f &&
       SoldierData(copy.ecx,16) && R32(copy.ecx+4)==R32(sp+20))
        stageAllyTemplate=SaveSoldierTemplate(copy.ecx,true);
    if (R32(sp)==0x1b26a5 || (R32(sp)==0x1b2615 && R32(actor+0x39c)==1 && R32(sp+12))) {
        auto spawn=coop::soldierKey(R32(sp+12),encounterNode);
        auto& nextWave=spawnCounts[spawn];
        auto wave=permit.node && permit.spawn==spawn ? permit.wave : nextWave;
        nextWave=std::max(nextWave,wave+1);
        instantiatedWaves.insert(WaveId(spawn,wave));
        uint32_t key=spawn^(wave*0x9e3779b9u);
        // Corpses can outlive several waves. Never alias two live soldiers
        // just because their addresses differ by a multiple of 32 strides.
        MissionEnemy* record=nullptr;
        for(auto& e:mission) {
            if(e.actor==actor) {record=&e;break;}
            if(!record && (!e.key || e.killed || e.serial!=R32(e.actor+0x374) || R32(e.actor+0x384))) record=&e;
        }
        if(!record) {combatLog("enemy records full %x\n",key);return;}
        auto& unit=*record;
        Retire(unit);
        unit={actor,R32(actor+0x374),key};
        unit.spawn=spawn; unit.wave=wave; unit.node=encounterNode; unit.spawnHigh=R32(sp+16);
        if(repairing) unit.guestDamage=repairDamage;
        if(encounterNode && coop::controlsEnemies()) coop::authorize(unsigned(record-mission),{encounterNode,spawn,wave,unit.spawnHigh});
        if(combatTrace) combatLog("archetype %x class %x model %x brain %x\n",key,R32(sp+4),R32(sp+8),ctx.eax);
        combatLog("spawn %x wave %u key %x actor %x\n",spawn,wave,key,actor);
    }
    if(combatTrace) combatLog("factory %x id %x at %.1f %.1f %.1f world %x\n",R32(sp),R32(sp+12),pos[0],pos[1],pos[2],R32(kWorld));
    if(R32(sp)!=0x1b2ab4 || R32(sp+12)!=0x5038cad0 || netActor || !coop::useAlly()) return;
    int mainSeat=coop::seat()==1?2:1;
    if(droppedBody[mainSeat] || !coop::remoteSoldierReady(mainSeat)) return;
    auto head=R32(0x2d1988)+0x22cdc;
    auto reserved=peerAI::spare(R32(0x2d1988));
    if(!CoopNpcSlotAvailable() || (!reserved && !R32(head))) return;
    uint32_t localGun=R32(Player()+0x29c);
    uint32_t a=R32(sp+24), b=R32(sp+28);
    if(localGun){
        uint32_t def=R32(localGun+0xe8);
        combatLog("player gun %x idx %d %x %x\n",localGun,G<uint8_t>(localGun),R32(def),R32(def+4));
        W32(sp+24,R32(def)); W32(sp+28,R32(def+4));
    }
    if(reserved) {
        W32(reserved+0x1f00,R32(head));
        W32(head,reserved);
    }
    __imp__sub_001AF880(copy,base);
    W32(sp+24,a); W32(sp+28,b);
    InstallPeer(copy.eax);
}
// Death drops move independently on each machine. Associate the native
// pickup slot with the dead soldier instead of hashing its final position.
static thread_local uint32_t droppingEnemy;
static thread_local unsigned lootOrdinal[8]{};
X86_EXTERN_FUNC(__imp__sub_001EA8A0);
X86_FUNC(sub_001EA8A0) {
    if(!coop::useAlly()) return __imp__sub_001EA8A0(ctx,base);
    auto actor=R32(ctx.esp+4);
    auto e=TrackedEnemy(actor);
    if(!e) return __imp__sub_001EA8A0(ctx,base);
    auto previous=droppingEnemy;
    droppingEnemy=e->key;
    std::fill_n(lootOrdinal,8,0u);
    auto& mode=G<uint8_t>(actor+0x2c5);
    auto old=mode;
    // Native mode 0 rolls 25% locally. Preserve forced and disabled drops.
    uint32_t roll=(e->key^(e->key>>16))*0x9e3779b9u;
    if(!old) mode=(roll>>30)==0 ? 1 : 2;
    __imp__sub_001EA8A0(ctx,base);
    mode=old;
    droppingEnemy=previous;
}
// 1E2A45 is the inventory swap. Enemy deaths use this same allocator
// from a different caller and already have deterministic loot keys.
static thread_local unsigned droppedSlot=64;
static thread_local bool replayDrop;
X86_EXTERN_FUNC(__imp__sub_001E0EB0);
X86_FUNC(sub_001E0EB0){
    if(!coop::useAlly() || replayDrop || R32(ctx.esp)!=0x1e2a4a)
        return __imp__sub_001E0EB0(ctx,base);
    coop::GunDrop d{};
    d.weapon=G<uint8_t>(ctx.esp+4);
    d.ammo=G<uint16_t>(ctx.esp+20);
    std::memcpy(d.transform,HostPtr(R32(ctx.esp+8)),64);
    std::memcpy(d.linear,HostPtr(R32(ctx.esp+12)),12);
    std::memcpy(d.spin,HostPtr(R32(ctx.esp+16)),12);
    droppedSlot=64;
    __imp__sub_001E0EB0(ctx,base);
    if(droppedSlot<64){
        lootKey[droppedSlot]=coop::publishDrop(d);
        combatLog("swap drop %x gun %u ammo %u slot %u\n",lootKey[droppedSlot],d.weapon,d.ammo,droppedSlot);
    }
}
X86_EXTERN_FUNC(__imp__sub_001DDD90);
X86_FUNC(sub_001DDD90) {
    if(coop::useAlly()) {
        auto manager=R32(0x2d0d64),item=R32(ctx.esp+4);
        auto offset=item-manager;
        if(manager && offset<64*0x160 && offset%0x160==0) {
            if(R32(ctx.esp)==0x1e0f95) droppedSlot=offset/0x160;
            auto& key=lootKey[offset/0x160];
            key=0; // Native slots are recycled for static pickups, too.
            if(droppingEnemy && ctx.ecx<8) {
                unsigned kind=ctx.ecx,ordinal=lootOrdinal[kind]++;
                key=droppingEnemy^0x4845414cu^(kind*0x9e3779b9u)^(ordinal*0x85ebca6bu);
                if(!key) key=1;
                combatLog("loot %x enemy %x kind %u ordinal %u slot %u\n",key,droppingEnemy,kind,ordinal,offset/0x160);
            }
        }
    }
    __imp__sub_001DDD90(ctx,base);
}
// 1E1DF7 filters type 44 entries by difficulty before allocating the pickup.
// PVP1 keeps the base stage for the player spawn but excludes campaign pickups.
// Against All Odds uses the Normal mask only for inventory packs.
X86_EXTERN_FUNC(__imp__sub_001E1800);
X86_FUNC(sub_001E1800) {
    const bool skipPickups=arena::active;
    if(!skipPickups && !coop::againstAllOdds()) return __imp__sub_001E1800(ctx,base);
    auto area=R32(ctx.esp+4),manager=R32(0x2d0d64);
    auto catalog=manager?R32(manager+0x5844):0;
    auto health=catalog?R32(catalog+0x10):0;
    auto entries=area?R32(area+4):0;
    std::vector<std::pair<uint32_t,uint8_t>> restore;
    if(entries && (skipPickups || health)) for(unsigned i=0;i<R32(area);++i) {
        auto row=entries+16*i;
        if(R32(row)!=44) continue;
        auto def=R32(row+4);
        if(!def) continue;
        if(!skipPickups) {
            if(R32(def+0x50)!=0) continue;
            auto variant=G<uint8_t>(def+0x54);
            if(variant>=G<uint8_t>(catalog+2) || R32(health+16*variant+8)!=0) continue;
        }
        auto& mask=G<uint8_t>(def+0x57);
        const auto filtered=skipPickups ? uint8_t(mask & ~7u) : coop::oddsPackMask(mask);
        if(filtered==mask) continue;
        restore.emplace_back(def+0x57,mask);
        mask=filtered;
    }
    __imp__sub_001E1800(ctx,base);
    for(auto [address,mask]:restore) G<uint8_t>(address)=mask;
    if(skipPickups && combatTrace && manager) {
        unsigned active=0;
        for(unsigned i=0;i<64;++i) active+=G<uint8_t>(manager+0x5804+i)==1;
        combatLog("arena filtered %u campaign pickups, %u active slots\n",unsigned(restore.size()),active);
    }
}
// The USA pickup manager has 64 slots. Slot order can differ across peers.
static uint32_t PickupKey(uint32_t item) {
    auto kind=R32(item+0x140);
    {
        auto slot=(item-R32(0x2d0d64))/0x160;
        if(slot<64 && lootKey[slot]) return lootKey[slot];
    }
    // Kind 3 is the physical collectible. Its script advances the shared
    // objective separately, so peers only retire the matching world item.
    if (kind>4) return 0;
    uint32_t hash=(2166136261u ^ kind)*16777619u;
    hash=(hash ^ G<uint8_t>(item+0x148))*16777619u;
    for (int i=0;i<3;i++) {
        float value=G<float>(item+0xa0+i*4);
        if (!(std::abs(value)<100000)) return 0;
        hash=(hash ^ uint32_t(int32_t(std::round(value*10))))*16777619u;
    }
    return hash;
}
X86_EXTERN_FUNC(__imp__sub_001BED90);
X86_FUNC(sub_001BED90) {
    uint32_t item=ctx.esi, key=0;
    if (coop::useAlly() && coop::enabled() && ctx.ecx==R32(0x2d0d64) &&
        item-ctx.ecx<64*0x160 && G<uint8_t>(ctx.esp+4)) {
        key=PickupKey(item);
        combatLog("pickup local %x kind %u variant %u flags %x\n",key,R32(item+0x140),G<uint8_t>(item+0x148),G<uint8_t>(item+0x152));
    }
    __imp__sub_001BED90(ctx,base);
    if (key && G<uint8_t>(item+0x154)) coop::consume(key);
}
static void SyncFloorGuns(X86Context ctx,uint32_t manager){
    coop::GunDrop list[64];
    auto n=coop::currentDrops(list,64);
    if(!n) return;
    auto table=R32(manager+0x5844);
    if(!table || !R32(table+8)) return;
    for(unsigned j=0;j<n;j++){
        auto& d=list[j];
        bool present=false;
        for(unsigned i=0;i<64;i++) if(lootKey[i]==d.key && G<uint8_t>(manager+0x5804+i)==1) present=true;
        if(present) continue;
        bool supported=false;
        for(unsigned i=0;i<G<uint8_t>(table);i++)
            if(G<uint8_t>(R32(table+8)+24*i+16)==d.weapon) supported=true;
        if(!supported) continue;
        static auto buf=mem::AllocSystem(96,16);
        std::memcpy(HostPtr(buf),d.transform,64);
        std::memcpy(HostPtr(buf+64),d.linear,16);
        std::memcpy(HostPtr(buf+80),d.spin,16);
        ctx.eax=manager;
        droppedSlot=64;
        replayDrop=true;
        CallGuest(ctx,0x1e0eb0,{d.weapon,buf,buf+64,buf+80,d.ammo});
        replayDrop=false;
        if(droppedSlot<64){
            lootKey[droppedSlot]=d.key;
            combatLog("swap replay %x gun %u ammo %u slot %u\n",d.key,d.weapon,d.ammo,droppedSlot);
        }
        break;
    }
}
static void SyncPickups(X86Context ctx) {
    auto manager=R32(0x2d0d64);
    if (!manager) return;
    SyncFloorGuns(ctx,manager);
    for (unsigned i=0;i<64;i++) {
        auto item=manager+i*0x160;
        if (G<uint8_t>(manager+0x5804+i)!=1 || G<uint8_t>(item+0x154)) continue;
        auto key=PickupKey(item);
        if (!key) continue;
        if(lootKey[i]) coop::syncLoot(i,key,&G<float>(item+0xa0));
        if (coop::collected(key)) {
            // Invalidate the local interact target if it was the collected gun.
            if (R32(manager+0x5848)==item) W32(manager+0x5848,0);
            if (G<uint8_t>(item+0x152)&8) {
                ctx.ecx=item;
                CallGuest(ctx,0x1e4530,{0});
            } else {
                ctx.ecx=manager;
                ctx.esi=item;
                CallGuest(ctx,0x1bed90,{0}); // retire silently, no second inventory grant
            }
            combatLog("pickup remote %x slot %u removed %u\n",key,i,G<uint8_t>(item+0x154));
        }
    }
}
// The full actor pool at 1E68B0 calls 1C4A90 to pick a removal
// candidate. It can return null when every entry is protected.
// Skip only that empty removal, before 1ABCC0 reads actor+378.
// The caller still performs the incoming actor's normal teardown.
X86_EXTERN_FUNC(__imp__sub_001DA1A0);
X86_FUNC(sub_001DA1A0) {
    if(R32(ctx.esp)==0x1e68d8 && !R32(ctx.esp+8) && coop::enabled()) {
        if(combatTrace) combatLog("actor cleanup: no eligible removal candidate\n");
        ctx.eax=0;
        ctx.esp+=12; // ret 8
        return;
    }
    // 1ABCC0 returns early for actors without a world-roster index.
    // Their independent type-1 registration still needs its native unlink
    // before the actor address can be reused by a later wave.
    auto actor=R32(ctx.esp+8);
    if(coop::enabled() && actor && R32(actor+0x378)==0xffffffffu &&
       R32(actor+0xc4)==1 && R32(0x2d1988) && R32(0x2b8164)) {
        auto entry=R32(actor+0x344),pool=R32(0x2d1988)+0x22cc4;
        if(entry && R32(pool) && R32(pool+4)) {
            for(unsigned i=0;i<R32(pool+8);++i) {
                if(R32(R32(pool)+i*4)!=entry || !G<uint8_t>(R32(pool+4)+i) ||
                   R32(entry+0x20)!=actor) continue;
                auto call=ctx;
                call.edx=actor;
                CallGuest(call,0x183170,{});
                call.ecx=pool-0x7c;
                CallGuest(call,0x189970,{actor});
                combatLog("unlinked unindexed actor %x\n",actor);
                break;
            }
        }
    }
    __imp__sub_001DA1A0(ctx,base);
}
// An in-flight bullet outlives its weapon when a soldier drops it.
// Both native paths (1E2824 and 1E2893) follow bullet->shot->gun
// without checking the gun. Retire like the native timeout at 1E28AD.
static bool RetireDetachedBullet(uint32_t bullet) {
    if(!bullet || !G<uint8_t>(bullet+0x88)) return false;
    auto shot=R32(bullet+0x70);
    if(!coop::retireDetachedBullet(G<uint8_t>(bullet+0x88),shot,
          [](uint32_t addr){return R32(addr);})) return false;
    if(combatTrace) combatLog("retired detached bullet %x shot %x\n",bullet,shot);
    return true;
}
X86_EXTERN_FUNC(__imp__sub_001E26E0);
X86_FUNC(sub_001E26E0) {
    if(coop::enabled() && RetireDetachedBullet(ctx.eax)) {
        ctx.esp+=8; // ret 4
        return;
    }
    __imp__sub_001E26E0(ctx,base);
}
// Collision callbacks can release the weapon during this same tick.
// Recheck before the native active flag test at 1E27E2.
X86_EXTERN_FUNC(__imp__sub_001E2630);
X86_FUNC(sub_001E2630) {
    auto bullet=ctx.ecx,caller=R32(ctx.esp);
    __imp__sub_001E2630(ctx,base);
    if(caller==0x1e278d && coop::enabled()) RetireDetachedBullet(bullet);
}
X86_EXTERN_FUNC(__imp__sub_001E2520);
X86_FUNC(sub_001E2520) {
    auto bullet=ctx.eax,caller=R32(ctx.esp);
    __imp__sub_001E2520(ctx,base);
    if(caller==0x1e27e2 && coop::enabled()) RetireDetachedBullet(bullet);
}
static thread_local float replayDistance;
static thread_local bool replaying=false;
X86_EXTERN_FUNC(__imp__sub_001DB600);
X86_FUNC(sub_001DB600) {
    auto bullet=ctx.esi,caller=R32(ctx.esp);
    __imp__sub_001DB600(ctx,base);
    if(caller==0x1e27cf && coop::enabled()) RetireDetachedBullet(bullet);
    if (replaying) {
        replayDistance=G<float>(bullet+0x78);
        if (G<uint8_t>(bullet+0x8a)) replayDistance*=G<float>(bullet+0x20);
    }
    if (combatTrace && coop::useAlly()) {
        auto victim=R32(bullet+0x24);
        if(victim) combatLog("object %x vt %x type %u pos %.1f %.1f %.1f key %x\n",victim,R32(victim),R32(victim+0xc4),G<float>(victim+0xa0),G<float>(victim+0xa4),G<float>(victim+0xa8),PropKey(victim));
        combatLog("hit remote %d victim %x type %u distance %.3f\n",int(replaying),victim,victim?R32(victim+0xc4):0,G<float>(bullet+0x20)*G<float>(bullet+0x78));
    }
}
// Preserve the packet layout. Native weapon IDs occupy only the low byte.
static constexpr uint32_t suppressedRound=1u<<8;
X86_EXTERN_FUNC(__imp__sub_001DB7B0);
X86_FUNC(sub_001DB7B0) {
    if (replaying || !coop::useAlly()) return __imp__sub_001DB7B0(ctx,base);
    auto shot=R32(ctx.esp+4);
    float *v=&G<float>(ctx.ecx), *d=&G<float>(R32(ctx.esp+8));
    if (combatTrace && shot && R32(shot+4)) combatLog("fire actor %x pos %.1f %.1f %.1f dir %.2f %.2f %.2f\n",R32(R32(shot+4)+0xf0),v[0],v[1],v[2],d[0],d[1],d[2]);
    if (shot && R32(shot+4) && R32(R32(shot+4)+0xf0)==Player()) {
        const auto gun=R32(shot+4);
        // A secondary launch gets its own audio cue and blast, never a rifle replay.
        if(G<uint8_t>(gun)==16 && shot==R32(gun+0xf8) && shot!=R32(gun+0xf4))
            return __imp__sub_001DB7B0(ctx,base);
        coop::Round round{};
        round.weapon=G<uint8_t>(gun);
        if(G<uint8_t>(R32(shot+4)+0x108)) round.weapon|=suppressedRound;
        std::memcpy(round.origin,v,12);
        std::memcpy(round.direction,d,12);
        round.speed=G<float>(ctx.esp+12);
        round.range=G<float>(ctx.esp+16);
        coop::fire(round);
        combatLog("sent gun %u %.2f %.2f %.2f dir %.3f %.3f %.3f speed %.2f range %.2f\n",round.weapon,v[0],v[1],v[2],d[0],d[1],d[2],round.speed,round.range);
    }
    __imp__sub_001DB7B0(ctx,base);
}

// Reuse the soldier's weapon slot. Never free a shot record still used by a flying bullet.
// Third-person LODs have no separate silencer node. Extend one rigid
// triangle strip on a private mesh so drops and other actors stay unchanged.
struct PeerBarrel { float height,tip,length; };
static PeerBarrel Barrel(unsigned id) {
    switch(id) {
    case 0: return {.023f,.221f,.155f};
    case 3: return {.023f,.427f,.18f};
    case 4: return {.042f,.593f,.20f};
    case 5: return {.026f,.746f,.20f};
    case 8: return {.017977f,nativeCanBase,nativeCanLength-connectorLength};
    case 9: return {.023f,.390f,.17f};
    case 12:return {.042f,.791f,.20f};
    case 14:return {.022f,.196f,.15f};
    case 15:return {.053f,.534f,.18f};
    case 16:return {.078f,.785f,.20f};
    default:return {};
    }
}
// Use the native SM3 LOD texture even on maps without an Uzi.
static uint32_t PeerCanTexture() {
    auto load=[](bool silver)->uint32_t {
        std::vector<uint8_t> bank;
        if(!ReadGameFile(silver ? R"(D:\levels\level_06\stg_0001\guns_s.bin)" :
                                  R"(D:\levels\level_06\stg_0001\guns.bin)",bank)) return 0;
        constexpr unsigned size=128+128*128; // 128x128 DXT3
        for(size_t i=0;i+size<=bank.size();i+=128){
            auto src=bank.data()+i;
            if(std::memcmp(src+72,silver?"mc5_LOD":"sm3_LOD",8) || src[13]!=14) continue;
            auto addr=mem::AllocContiguous(size,0,0xffffffff,4096);
            if(!addr) return 0;
            std::memcpy(HostPtr(addr),src,size);
            W32(addr+4,(addr+128)&0xfffffff);
            return addr;
        }
        return 0;
    };
    if(coop::silverWeapons()) {
        static const auto silver=load(true);
        return silver;
    }
    static const auto standard=load(false);
    return standard;
}
struct PeerGunMesh { uint32_t copy,original; unsigned weapon,attempt; };
static void PeerSilencer(int seat,uint32_t actor,unsigned weapon,bool on) {
    static PeerGunMesh meshes[5]{};
    auto attachment=R32(actor+0x258);
    if(!attachment || seat<1 || seat>4) return;
    auto& cache=meshes[seat];
    auto mesh=R32(attachment+12);
    if(!mesh) return;
    const bool shorten=weapon==8;
    const bool useCopy=shorten?!on:on;
    if(mesh==cache.copy) {
        if(!useCopy && cache.attempt==attempt) W32(attachment+12,cache.original);
        return;
    }
    auto barrel=Barrel(weapon);
    if(!useCopy || !barrel.length) return;
    if(cache.original==mesh && cache.weapon==weapon && cache.attempt==attempt){
        W32(attachment+12,cache.copy);
        return;
    }
    auto groups=R32(mesh+0x1c),count=R32(mesh+0x24);
    if(!groups || !count || count>4) return;
    auto group=groups+(count-1)*28, strip=R32(group+12);
    if(!strip || R32(group+16)!=1 || R32(group+20)!=24 || R32(strip+32)!=6) return;
    auto vertices=(mesh&0xf0000000u)|(R32(group+4)&0xfffffff);
    auto indices=R32(strip+40), n=R32(strip+36);
    if(vertices<mesh || indices<=vertices || indices-mesh>65536 || !n || n>2048) return;
    auto nv=(indices-vertices)/24;
    if(!nv || nv>900) return;
    if(!cache.copy) cache.copy=mem::AllocContiguous(32768+128+2*256*128,0,0xffffffff,4096);
    if(!cache.copy) return;
    const auto copy=cache.copy, batch=copy+256, draw=copy+416, vb=copy+512, ib=copy+25600;
    std::memcpy(HostPtr(copy),HostPtr(mesh),128);
    std::memcpy(HostPtr(batch),HostPtr(groups),count*28);
    std::memcpy(HostPtr(draw),HostPtr(strip),48);
    std::memcpy(HostPtr(vb),HostPtr(vertices),nv*24);
    std::memcpy(HostPtr(ib),HostPtr(indices),n*2);
    W32(copy+28,batch);
    W32(batch+(count-1)*28+4,vb&0xfffffff);
    W32(batch+(count-1)*28+12,draw);
    W32(draw+40,ib);
    if(shorten){
        // Scale the native sleeve, cap and recessed bore around the barrel axis.
        // Keep the original bounds and leave the sights and receiver untouched.
        constexpr float centerX=-.003242f;
        for(unsigned j=0;j<nv;j++){
            auto at=vb+j*24;
            float dx=G<float>(at)-centerX, dy=G<float>(at+4)-barrel.height;
            float dz=G<float>(at+8)-barrel.tip;
            if(dx*dx+dy*dy>.027f*.027f) continue;
            if(std::abs(dz)>.0001f && std::abs(dz-nativeCanLength)>.0001f &&
               std::abs(G<float>(at+8)-.292182f)>.0001f) continue;
            G<float>(at)=centerX+dx*.55f;
            G<float>(at+4)=barrel.height+dy*.55f;
            G<float>(at+8)=barrel.tip+dz*(connectorLength/nativeCanLength);
        }
        cache={copy,mesh,weapon,attempt};
        W32(attachment+12,copy);
        return;
    }
    G<float>(copy+12)+=barrel.length;
    G<float>(draw+8)=barrel.tip+barrel.length;
    // Keep the native draw list. Pack the sleeve alongside the weapon in a
    // private DXT3 atlas, copying whole 4x4 blocks without recompression.
    auto materials=R32(mesh+56),texture=PeerCanTexture();
    if(!materials || !texture) return;
    const auto slot=count-1; // Material order follows the draw list, not bone indices.
    auto original=R32(materials+8*slot+4);
    if(!original || G<uint8_t>(original+13)!=14) return;
    auto w=R32(original+56),h=R32(original+60);
    if((w!=64 && w!=128 && w!=256) || (h!=64 && h!=128)) return;
    const auto mat=copy+160, atlas=copy+32768;
    std::memcpy(HostPtr(mat),HostPtr(materials),8*count);
    W32(mat+8*slot+4,atlas);
    W32(copy+56,mat);
    if(R32(mesh+100)==materials) W32(copy+100,mat);
    std::memcpy(HostPtr(atlas),HostPtr(original),128);
    W32(atlas+4,(atlas+128)&0xfffffff);
    W32(atlas+12,R32(original+12)+(1u<<20));
    W32(atlas+56,w*2);
    auto pixels=(original&0xf0000000u)|(R32(original+4)&0xfffffff);
    for(unsigned row=0;row<h/4;row++){
        auto dst=atlas+128+row*8*w;
        std::memcpy(HostPtr(dst),HostPtr(pixels+row*4*w),4*w);
        std::memcpy(HostPtr(dst+4*w),HostPtr(texture+128+(row*128/h)*512),128);
    }
    for(unsigned j=0;j<nv;j++) G<float>(vb+j*24+16)*=.5f;
    auto out=&G<uint16_t>(ib);
    constexpr unsigned sides=12;
    const float radii[]={.012f,.018f,.018f,.020f,.020f,.018f,.005f,.005f};
    const float z[]={-.012f,0,.014f,.017f,barrel.length-.004f,barrel.length,barrel.length,barrel.length-.016f};
    for(unsigned ring=0;ring<8;ring++){
        for(unsigned j=0;j<sides;j++){
            // The strip advances along +Z first, so wind clockwise for exterior faces.
            float angle=-6.2831853f*j/sides,x=std::cos(angle),y=std::sin(angle);
            auto at=vb+24*(nv+ring*sides+j);
            G<float>(at)=x*radii[ring];
            G<float>(at+4)=barrel.height+y*radii[ring];
            G<float>(at+8)=barrel.tip+z[ring];
            auto normal=[](float v){return uint32_t(int(v*1023))&2047u;};
            const float radial=ring==7?-1.f:1.f; // Inside wall of the bore.
            W32(at+12,ring==6?0x7fc00000u:normal(radial*x)|(normal(radial*y)<<11));
            // Native sleeve uses a mirrored projection with the highlight on top.
            float u=.0993f-.083f*y*(radii[ring]/.020f);
            G<float>(at+16)=.5f+u*64.f/w;
            G<float>(at+20)=-.986f+.833f*std::clamp(z[ring]/barrel.length,0.f,1.f);
        }
        if(!ring) continue;
        unsigned first=nv+(ring-1)*sides;
        if(n){auto last=out[n-1]; out[n++]=last; out[n++]=uint16_t(first);}
        if(n&1) out[n++]=uint16_t(first);
        for(unsigned j=0;j<=sides;j++){
            out[n++]=uint16_t(first+j%sides);
            out[n++]=uint16_t(first+sides+j%sides);
        }
    }
    W32(draw+36,n);
    cache={copy,mesh,weapon,attempt};
    W32(attachment+12,copy);
    combatLog("silencer P%d weapon %u mesh %x vertices %u\n",seat,weapon,mesh,nv);
}
// Native attachment rendering, with a separate socket for each squadmate.
// Never insert a fake gun into the simulation, inventory or drop lists.
X86_EXTERN_FUNC(__imp__sub_001C6110);
X86_FUNC(sub_001C6110) {
    auto actor=R32(ctx.esp+4),lod=R32(ctx.esp+8);
    __imp__sub_001C6110(ctx,base);
    if(!coop::useAlly() || !actor || actor==Player() || R32(actor+0x384)) return;
    unsigned seat=ActorSeat(actor);
    coop::Pose peer{};
    if(!seat || seat>4 || !coop::seatPose(seat,peer) || (peer.trigger&coop::Down)) return;
    auto controller=R32(actor+0x328),state=controller?R32(controller+0x54):0;
    auto pose=state?R32(state+0x50):0;
    if(!pose || G<uint16_t>(state+0x5e)!=25) return;
    auto id=coop::backWeapon(peer);
    if(animations[seat].hands.reaching()) id=peer.equipped&255;
    auto manager=R32(0x2d12d0),table=manager?R32(manager):0;
    auto gun=R32(actor+0x29c);
    if(!id || id>17 || !table || id>G<uint8_t>(table+1) || !R32(table+4) ||
       !gun || id-1==G<uint8_t>(gun)) return;
    auto def=R32(table+4)+(id-1)*32;
    if(!R32(def+8)) return;
    static uint32_t storage[5]{};
    auto& scratch=storage[seat];
    if(!scratch) {
        scratch=mem::AllocSystem(0x500,16);
        if(scratch) std::memset(HostPtr(scratch),0,0x500);
    }
    if(!scratch) return;
    auto socket=scratch+0x400,matrix=socket+0x80;
    // Use the current level's gun bank (including silver variants). The
    // resolver writes through actor+258 and also sets actor flags, so give
    // it private scratch. Never keep a mesh pointer across a streaming change.
    W32(scratch+0x258,socket);
    W32(socket+8,matrix-64);
    W32(socket+12,0);
    G<uint8_t>(socket+0x19)=0;
    G<uint8_t>(socket+0x1a)=1;
    auto call=ctx;
    call.ebx=scratch;
    CallGuest(call,0x1c5cd0,{R32(def),R32(def+4)});
    if(!R32(socket+12)) return;
    using namespace pistolPose;
    auto pack=BackFrame(pose);
    auto root=actor+0x70;
    auto world=[&](Vec v){return read(root)*v.x+read(root+16)*v.y+read(root+32)*v.z;};
    Vec forward=pack.muzzle(),top=pack.top();
    Vec rows[]={world(top.cross(forward)),world(top),world(forward),world(pack.grip)+read(root+48)};
    for(int i=0;i<4;++i) {
        std::memcpy(HostPtr(matrix+16*i),&rows[i],12);
        G<float>(matrix+16*i+12)=i==3?1.f:0.f;
    }
    call.eax=socket;
    CallGuest(call,0x1c3ce0,{lod,actor+0x2c8});
}
static void EquipPeer(X86Context ctx, uint32_t gun, const coop::Combat& peer,uint32_t actor) {
    if (!peer.armed || R32(gun+0xf0)!=actor || peer.weapon==G<uint8_t>(gun)) return;
    uint32_t manager=R32(0x2d12d0), table=R32(manager);
    if (peer.weapon>=G<uint8_t>(table+1) || peer.weapon>=128) return;
    uint32_t def=R32(table+4)+peer.weapon*32;
    if (!R32(def+8) || !R32(actor+0x298) || R32(R32(actor+0x298))!=gun) return;
    for (unsigned i=0;i<16;i++) {
        uint32_t bullet=manager+0x6e0+i*0x90;
        if (G<uint8_t>(bullet+0x88) && (R32(bullet+0x70)==R32(gun+0xf4) || R32(bullet+0x70)==R32(gun+0xf8))) return;
    }
    combatLog("equip %u -> %u\n",G<uint8_t>(gun),peer.weapon);
    ctx.ebx=gun;
    CallGuest(ctx,0x1c2a30,{});
    ctx.ecx=actor; ctx.edx=gun; ctx.eax=peer.weapon;
    CallGuest(ctx,0x1c9fa0,{0});
    ctx.ecx=actor+0x278; ctx.edx=gun;
    CallGuest(ctx,0x1c2690,{});
    if (R32(actor+0x258)) {
        ctx.ebx=actor;
        CallGuest(ctx,0x1c5cd0,{R32(def),R32(def+4)});
        combatLog("attachment gun %u mesh %x\n",peer.weapon,R32(R32(actor+0x258)+12));
    }
}
// NPC audio banks are mission-specific. Player-only variants can have a
// valid model and an allocated voice with no sound bound to it.
// The first entry of the original first-person weapon bank is its firing
// sample. Keep the native 3D mixer, without touching the local gun's voice.
static bool PeerShotAudio(uint32_t gun,uint32_t actor,int overrideId=-1,bool suppressed=false) {
    struct Bank { const char* name; unsigned bytes,quietBytes=0; };
    static constexpr Bank banks[]={
        {"pst",15264,3348},{"shg",16380},{"snr",18036},{"smg",9000,1620},{"asr",13212,2484},
        {"ak1",14076,2088},{"rpg",18144},{"grl",9396},{"sm3",3672,1800},{"P90",7236,1620},
        {"hvy",10692},{"mgn",15264},{"m16",14112,3708},{"rm1",14076},{"gk1",10332,2628},
        {"mp1",9252,2124},{"bns",14112,3708}
    };
    unsigned id=overrideId<0?G<uint8_t>(gun):overrideId;
    if(id>=std::size(banks)) return false;
    static sound::PeerClip data[2*std::size(banks)];
    static bool tried[2*std::size(banks)]{};
    const auto& bank=banks[id];
    // The sLF sample follows LF on a 256-byte boundary in these WDD banks.
    const bool quiet=suppressed && bank.quietBytes;
    const unsigned slot=id+(quiet?std::size(banks):0);
    const unsigned offset=quiet?((bank.bytes+255u)&~255u):0;
    const unsigned size=quiet?bank.quietBytes:bank.bytes;
    if(!tried[slot]){
        tried[slot]=true;
        for(int level:{0,1,3,4,5,6,7,8}){
            char path[96];
            std::snprintf(path,sizeof path,R"(D:\levels\level_%02d\fpguns\bg1_%s.wdd)",level,bank.name);
            std::vector<uint8_t> bytes;
            if(!ReadGameFile(path,bytes) || bytes.size()<offset+size) continue;
            data[slot]=sound::DecodePeerClip(bytes.data()+offset,size);
            break;
        }
    }
    if(data[slot].empty()) return false;
    auto listener=Player();
    if(!listener) return false;
    sound::PeerFire(data[slot],&G<float>(actor+0xa0),
                    coop::spectating()?orbitListener:&G<float>(listener+0xa0),&G<float>(listener+0xf0));
    combatLog("peer audio %u %s %u\n",id,bank.name,size);
    return true;
}
static void PeerMuzzle(X86Context ctx,uint32_t gun,unsigned weapon,bool suppressed) {
    auto shot=R32(gun+0xf4);
    if(!shot || R32(shot+4)!=gun) return;
    auto voice=R32(shot+0x10), def=R32(gun+0xe8);
    if(!def || !R32(gun+0xf0)) return;
    if(suppressed) {
        PeerShotAudio(gun,R32(gun+0xf0),weapon,true);
        return; // The native muzzle routine also emits an unsuppressed flash.
    }
    if(PeerShotAudio(gun,R32(gun+0xf0),weapon)){
        if(G<uint8_t>(gun)==6) return;
        W32(shot+0x10,0);
        ctx.eax=shot;
        CallGuest(ctx,0x1db860,{});
        W32(shot+0x10,voice);
        return;
    }
    if(voice && !R32(voice+0x58)){
        auto table=R32(R32(0x2d12d0));
        auto id=G<uint8_t>(gun);
        unsigned family=4;
        switch(id){
            case 0: case 11: case 14: family=0; break;
            case 1: case 2: case 13: family=1; break;
            case 3: case 8: case 9: case 15: family=3; break;
            case 6: case 7: family=6; break;
        }
        for(unsigned alt:{family,5u,4u,3u,1u}){
            if(alt==id || alt>=G<uint8_t>(table+1)) continue;
            auto row=R32(table+4)+32*alt;
            auto call=ctx;
            call.eax=0;
            CallGuest(call,0x1457c0,{voice,R32(row),R32(row+4),0});
            if(R32(voice+0x58)) break;
        }
    }
    // The native sniper muzzle callback returns before starting its voice.
    if(voice && R32(def)==0xb8230000 && R32(def+4)==0x54461524 && R32(shot+12)){
        auto call=ctx;
        call.eax=voice;
        CallGuest(call,0x13fc20,{R32(gun+0xf0)+0xa0,R32(R32(shot+12)+0x20)});
    }
    ctx.eax=shot;
    CallGuest(ctx,0x1db860,{});
}
static void ReplayRounds(X86Context ctx, uint32_t actor, const coop::Pose& peer,int source) {
    auto gun=R32(actor+0x29c);
    auto& state=animations[source];
    state.hands.observe(peer,gun?1u+G<uint8_t>(gun):0u);
    auto& last=state.round;
    coop::Combat data{};
    if (!coop::readCombat(data,source)) return;
    if (data.health>0 && data.health<=1200) {
        if(state.health<=0) {
            state.lightHits=0;
            state.recoil={};
        }
        if(data.health<state.health) {
            state.flinch=true;
            state.heavyHit=state.heavyHitSerial!=data.heavyHitSerial;
        }
        state.heavyHitSerial=data.heavyHitSerial;
        state.health=G<float>(actor+0x2f0)=data.health;
    }
    if(!gun || !R32(gun+0xf4)) return;
    if(!state.hands.reaching()) EquipPeer(ctx,gun,data,actor);
    if(data.armed && data.weapon==G<uint8_t>(gun) && R32(gun+0xf0)==actor)
        PeerSilencer(source,actor,data.weapon,(data.armed&coop::SuppressorAttached)!=0);
    if (!R32(gun+0xf4)) return;
    for (unsigned n=0;n<coop::RoundCount;n++) {
        const coop::Round* next=nullptr;
        for (auto& r:data.rounds)
            if (r.id && int32_t(r.id-last)>0 && (!next || int32_t(r.id-next->id)<0)) next=&r;
        if (!next) break;
        auto r=*next;
        last=r.id;
        const bool suppressed=(r.weapon&suppressedRound)!=0;
        r.weapon&=~suppressedRound;
        if(r.weapon>=17) continue;
        if(r.weapon==7){
            PeerShotAudio(gun,actor,7);
            continue;
        }
        // Audio uses the local soldier locator, never the network ray.
        // A delayed volley can fail the origin check for every pellet.
        auto now=std::chrono::steady_clock::now();
        if(now-state.lastFlash>std::chrono::milliseconds(38)){
            state.lastFlash=now;
            if(r.weapon==6 && G<uint8_t>(gun)!=6) {
                auto table=R32(R32(0x2d12d0));
                if(table && G<uint8_t>(table+1)>6) PeerShotAudio(gun,actor,6);
            } else PeerMuzzle(ctx,gun,r.weapon,suppressed);
            combatLog("muzzle %u gun %u\n",last,r.weapon);
        }
        float norm=0, dist=0;
        for (int i=0;i<3;i++) {
            norm+=r.direction[i]*r.direction[i];
            float d=r.origin[i]-peer.eye[i];
            dist+=d*d;
        }
        if (!(norm>.98f && norm<1.02f && dist<16 && coop::validRoundSpeed(r.speed) && r.range>0 && r.range<=500)) continue;
        if(r.weapon==6) {
            // Launch only the native trail carrier. The shooter already
            // sends the authoritative explosion over the blast channel.
            auto pool=R32(0x2d1998),table=R32(R32(0x2d12d0));
            if(!pool || !table || G<uint8_t>(table+1)<=6 || !R32(table+4)) continue;
            auto fx=R32(R32(table+4)+32*6+16);
            int index=FreeRocket(pool);
            if(!fx || index<0) continue;
            static auto trail=mem::AllocSystem(80,16);
            if(!trail) continue;
            auto m=&G<float>(trail);
            std::memset(m,0,80);
            const auto* f=r.direction;
            float h=std::hypot(f[0],f[2]);
            m[0]=h>.0001f?f[2]/h:1.f;
            m[2]=h>.0001f?-f[0]/h:0.f;
            m[4]=f[1]*m[2];m[5]=f[2]*m[0]-f[0]*m[2];m[6]=-f[1]*m[0];
            m[15]=1;
            for(int j=0;j<3;j++){
                m[8+j]=f[j];m[12+j]=r.origin[j];m[16+j]=f[j]*r.speed;
            }
            auto call=ctx;
            call.ecx=pool;call.edi=1;
            CallGuest(call,0x1e35f0,{trail,trail+64,R32(fx+8),R32(fx+12)});
            visualRocket[index]=pool+0x2400+index*0x120;
            combatLog("peer rocket replay P%d slot %d\n",source,index);
            continue;
        }
        static uint32_t buf=mem::AllocSystem(32,16);
        std::memset(HostPtr(buf),0,32);
        std::memcpy(HostPtr(buf),r.origin,12);
        std::memcpy(HostPtr(buf+16),r.direction,12);
        X86Context call=ctx;
        call.ecx=buf;
        call.edx=R32(0x2d12d0);
        combatLog("replay %u gun %u local %u P%d\n",last,r.weapon,G<uint8_t>(gun),source);
        auto shot=R32(gun+0xf4);
        if(!shot || R32(shot+4)!=gun) continue;
        replayDistance=-1;
        replaying=true;
        CallGuest(call,0x1db7b0,{shot,buf+16,std::bit_cast<uint32_t>(r.speed),std::bit_cast<uint32_t>(r.range),0});
        replaying=false;
        // Use the animated weapon locator, and stop the tracer at the local hit.
        if (replayDistance>0 && replayDistance<=500 && R32(0x2d1990)) {
            static uint32_t matrix=mem::AllocSystem(80,16);
            call=ctx;
            call.ecx=actor;
            std::memset(HostPtr(matrix),0,64);
            CallGuest(call,R32(R32(actor)+0x4c),{matrix});
            // CallGuest restores the caller registers. Read the output matrix.
            AdvancePeerMuzzle(matrix,peer.aim,PeerMuzzleOffset(r.weapon)+(suppressed?Barrel(r.weapon).length:0.f));
            auto start=matrix+48;
            float error=0;
            for(int i=0;i<3;i++){
                auto d=G<float>(start+4*i)-r.origin[i];
                error+=d*d;
            }
            if (!(error<2.25f)) start=buf;
            for (int i=0;i<3;i++)
                G<float>(matrix+64+i*4)=r.origin[i]+r.direction[i]*std::min(30.f,replayDistance);
            W32(matrix+76,0);
            combatLog("tracer %.2f %.2f %.2f distance %.2f\n",G<float>(start),G<float>(start+4),G<float>(start+8),replayDistance);
            call=ctx;
            call.edx=R32(0x2d1990)+0x4e2c0;
            call.ebx=1;
            CallGuest(call,0x168e20,{start,matrix+64});
        }
    }
}
static void PlaceSoldier(uint32_t actor,const coop::Pose& other) {
    auto body=other;
    coop::shiftLean(body,-1);
    float length=std::hypot(other.aim[0],other.aim[2]);
    if (length<.01f) return;
    float x=other.aim[0]/length,z=other.aim[2]/length;
    float right[]={z,0,-x}, forward[]={x,0,z}, up[]={-x*other.aim[1],length,-z*other.aim[1]};
    for (uint32_t i=0; i<3; ++i) {
        auto put=[&](uint32_t at,float value){G<float>(actor+at+4*i)=value;};
        float feet=body.eye[i]-(i==1?coop::eyeHeight(other):0);
        for (uint32_t offset:{0xA0u,0x190u,0x210u,0x220u,0x230u}) put(offset,feet);
        put(0x20,feet+(i==1?1.15f:0));
        put(0x100,other.eye[i]);
        put(0x70,right[i]); put(0xD0,right[i]);
        put(0xE0,up[i]); put(0x90,forward[i]); put(0xF0,other.aim[i]);
    }
}
// The first-person controller must survive spectating. Hand a separate
// soldier to the native ragdoll manager, which owns its lifetime from here.
static void DropSoldier(X86Context ctx,uint32_t actor,int seat) {
    if(!actor || actor==Player() || R32(actor+0x384) || !R32(actor+0x324) || !R32(0x2d19b0)) return;
    G<uint8_t>(actor+0x2c5)=2; // no random medical kit
    G<uint8_t>(actor+0x2c6)=0; // no ammo
    auto serial=R32(actor+0x374);
    // Never leave a hidden stand-in or its stale locomotion velocity
    // driving the pose handed to the physics controller.
    G<float>(actor+0x300)=1.f;
    G<float>(actor+0x2d8)=0;
    // A first-person death creates its stand-in and kills it in one tick.
    // Run the initial pose before 1F97E0 checks for socket history (+235).
    auto ac=R32(actor+0x328);
    if(ac && R32(ac)==actor && !G<uint8_t>(ac+0x235) && R32(ac+0x54) &&
       R32(R32(ac+0x54)+0x50) && R32(ac+0x50)) {
        auto call=ctx;
        constexpr auto step=std::bit_cast<uint32_t>(1.f/60.f);
        auto mask=G<uint8_t>(ac+0xb6);
        G<uint8_t>(ac+0xb6)=1;
        call.eax=ac;
        CallGuest(call,0x1801b0,{step,0});
        if(!G<uint8_t>(ac+0x235)) {
            call=ctx;
            call.eax=ac;
            CallGuest(call,0x16da0,{step});
        }
        G<uint8_t>(ac+0xb6)=mask;
        combatLog("body pose P%d %x ready %u\n",coop::seat(),actor,unsigned(G<uint8_t>(ac+0x235)));
    }
    KillEnemy(ctx,actor);
    combatLog("body P%d actor %x serial %u state %u controller %x at %.2f %.2f %.2f\n",
        seat,actor,serial,R32(actor+0x384),R32(actor+0x324),G<float>(actor+0xa0),G<float>(actor+0xa4),G<float>(actor+0xa8));
}
static void TryLocalBody(X86Context ctx) {
    auto now=LifeClock::now();
    if(!retryBodyAt.time_since_epoch().count() || now<retryBodyAt) return;
    retryBodyAt={};
    if(!localFallen || !R32(kWorld) || R32(R32(kWorld)+0x5af0)!=deathUnit || now>bodyDeadline) return;
    Flight("creating death body seat=%d",coop::seat());
    auto body=CreateSoldier(ctx,soldierTemplate,4);
    Flight("death body actor=%x",body.actor);
    if(!body.live()) {
        retryBodyAt=now+std::chrono::milliseconds(150);
        return;
    }
    PlaceSoldier(body.actor,deathPose);
    DropSoldier(ctx,body.actor,coop::seat());
}
static void DropLocalSoldier(X86Context ctx) {
    if(!coop::useAlly() || localFallen || !R32(kWorld) || !R32(0x2d19b0)) return;
    localFallen=true;
    if(!failedMission) coop::playerDeath();
    auto p=Player();
    deathPose={};
    std::memcpy(deathPose.eye,HostPtr(p+0xa0),12);
    deathPose.eye[1]+=1.45f;
    std::memcpy(deathPose.aim,HostPtr(p+0xf0),12);
    if(std::hypot(deathPose.aim[0],deathPose.aim[2])<.01f) deathPose.aim[2]=1;
    deathUnit=R32(R32(kWorld)+0x5af0);
    retryBodyAt=LifeClock::now();
    bodyDeadline=retryBodyAt+std::chrono::seconds(2);
    TryLocalBody(ctx);
}
static void DropRemoteSoldiers(X86Context ctx,bool all) {
    for(int seat=1;seat<=4;seat++) {
        if(seat==coop::seat()) continue;
        auto actor=SeatActor(seat);
        coop::Pose peer{};
        if(!coop::seatPose(seat,peer)) continue;
        if(!all && !(peer.equipped&coop::Fallen)) {
            if(!(peer.trigger&coop::Down)) droppedBody[seat]=false;
            continue;
        }
        if(!actor || droppedBody[seat]) continue;
        if((peer.trigger&coop::Down) && !(peer.equipped&coop::Fallen)) continue;
        droppedBody[seat]=true;
        // Clear references before this actor loses its co-op seat identity.
        if(coop::controlsEnemies()) for(auto& e:mission) {
            if(!e.actor || e.killed || TrackedEnemy(e.actor)!=&e || R32(e.actor+0x384)) continue;
            if(auto brain=R32(e.actor+0x324)) ForgetInactivePlayers(ctx,brain,e);
        }
        PlaceSoldier(actor,peer);
        if(actor==netActor) {
            netActor=netBrain=netSerial=0;
            standalonePeer=false;
        } else extras[seat-1]={};
        DropSoldier(ctx,actor,seat);
    }
}
// The native pause dispatcher gates simulation on two pause latches and
// a deferred request. Keep its housekeeping and native resume path intact.
// Never touch frontend, streaming teardown or loading states.
X86_EXTERN_FUNC(__imp__sub_0020D400);
X86_FUNC(sub_0020D400) {
    if(coop::enabled()) {
        HoldPausePosition();
        const auto game=R32(ctx.esp+4),world=R32(kWorld);

        if(game && game==R32(kGame) && world && R32(world+0x5ae0)==28 &&
           R32(game+0x21070)==game+0x20f78) {
            const auto state=R32(game+0x20f80)-game;
            // Native retries can reuse the world without running 1C2420.
            // Wait for the live mission state before clearing failure input.
            if(failedMission && state==0x21028) {
                auto retry=coop::pendingRetry();
                if(retry==coop::Retry::Restart || retry==coop::Retry::Continue) {
                    if(retry==coop::Retry::Restart) std::memset(collected,0,sizeof(collected));
                    ResetCoopAttempt();
                }
            }
            auto ui=R32(0x2d199c);
            if(ui && state==0x21028 && coop::pausePage() && !coop::originalPause()) {
                auto call=ctx;
                call.esi=ui;
                CallGuest(call,0x122630,{});
                coop::originalPause(true);
            } else if(coop::originalPause() && (!coop::pausePage() || R32(game+0x21088)==2)) {
                coop::setPausePage(false);
                coop::originalPause(false);
                W32(game+0x21088,0);
            }
            // The paused update normally pumps the Flash subpage assets.
            // Advance that loader alone until it enables native input.
            if(ui && coop::originalPause() && (R32(ui+0x3924)==1 || R32(ui+0x3924)==2)) {
                auto call=ctx;
                CallGuest(call,0x120940,{ui});
            }
            if(state==0x2103c || state==0x2104c)
                coop::setEndScreen(true);
            if(state==0x21028 || state==0x2103c || state==0x2104c || state==0x21058) {
                // The native Flash page stays live without either simulation pause latch.
                for(unsigned i=0;i<2;++i) {
                    const auto request=game+0x21088+i*4;
                    if(G<uint8_t>(game+0x210c8+i)) W32(request,2);
                    else if(R32(request)==1) W32(request,0);
                }
                if(R32(game+0x21094)==1) W32(game+0x21094,0);
                if(R32(game+0x21090)==2 && R32(game+0x21094)==2) W32(game+0x21090,0);
            }
        }
        if(!world || !coop::inMission()) coop::setPausePage(false);
        if(!world || !game || R32(game+0x21070)!=game+0x20f78) coop::setEndScreen(false);
    }
    __imp__sub_0020D400(ctx,base);
}
// Ask the running mission state to enter its own failure path. A dropped
// link or a guest still loading is not evidence of a squad wipe.
X86_EXTERN_FUNC(__imp__sub_0020EB60);
X86_FUNC(sub_0020EB60) {
    if(coop::useAlly() && !failedMission && R32(kGame) && ctx.ecx==R32(kGame)+0x20f78 &&
       R32(ctx.ecx+8)==R32(kGame)+0x21028) {
        bool fail=coop::hostFailed();
        if(coop::seat()==1 && coop::spectating()) {
            bool fallen=false,living=false;
            for(int seat=2;seat<=4;seat++) {
                coop::Pose peer{};
                if(!coop::seatPose(seat,peer)) continue;
                if(peer.equipped&coop::Fallen) fallen=true;
                else living=true;
            }
            fail=fallen && !living;
        }
        if(fail) W32(ctx.ecx+12,R32(ctx.ecx+12)|1u);
    }
    __imp__sub_0020EB60(ctx,base);
}
// This game state opens MissionFailed, including non-combat failures.
X86_EXTERN_FUNC(__imp__sub_0020C630);
X86_FUNC(sub_0020C630) {
    if(coop::useAlly() && !failedMission && R32(kWorld)) {
        failedMission=true;
        coop::reportMissionFailure();
        coop::setEndScreen(true);
        // Damage to the retained controller must not re-enter death
        // handling while the failure menu owns input.
        G<uint8_t>(Player()+0x8f2)=1;
        combatLog("mission failed bodies\n");
        DropRemoteSoldiers(ctx,true);
        DropLocalSoldier(ctx);
        failureWorld=R32(kWorld);
        failurePose=deathPose;
        if(!localFallen || deathUnit!=R32(failureWorld+0x5af0)){
            // Spectating can leave the original body in unloaded scenery.
            std::memcpy(failurePose.eye,HostPtr(Player()+0xa0),12);
            failurePose.eye[1]+=1.45f;
        }
    }
    __imp__sub_0020C630(ctx,base);
}
static void FlightSample() {
    static auto next=LifeClock::time_point{};
    auto now=LifeClock::now();
    if(now<next || !coop::enabled() || !R32(kWorld) || !Player()) return;
    next=now+std::chrono::seconds(1);
    auto board=coop::scores();
    unsigned enemies=0;
    for(auto& e:mission) if(e.actor && !e.killed) ++enemies;
    Flight("map=%u attempt=%u route=%s seat=%d authority=%d mask=%x enemies=%u failed=%d",
        unsigned(G<uint8_t>(R32(kWorld)+0x5aec)),attempt,online::active()?"EOS":"LAN",
        coop::seat(),coop::enemyOwner(),board.mask,enemies,int(failedMission));
    for(int i=1;i<=4;++i) {
        coop::Pose pose{};
        if(i==coop::seat()) {
            std::memcpy(pose.eye,HostPtr(Player()+0x100),12);
            pose.vitality=fullHealth>0 ? std::clamp(G<float>(Player()+0x2f0)/fullHealth,0.f,1.f) : 0.f;
        } else if(!coop::seatPose(i,pose)) continue;
        Flight("P%d xyz=%.2f,%.2f,%.2f health=%.1f%% ping=%u",i,pose.eye[0],pose.eye[1],
            pose.eye[2],pose.vitality*100.f,board.seats[i-1].ping);
    }
}
// Network simulation must survive the engine releasing a teammate actor.
static void TickCoopWorld(X86Context ctx) {
    static thread_local bool ticking=false;
    if(ticking) return;
    ticking=true;
    FlightSample();
    // Local pair testing only. Keep the native damage guard set across area changes.
    static const bool invincibleTest=std::getenv("BLACK_TEST_PAD") &&
        std::getenv("BLACK_TEST_INVINCIBLE") && std::getenv("BLACK_TEST_STREET");
    if(invincibleTest && coop::enabled() && R32(kWorld) && !localFallen && !failedMission)
        G<uint8_t>(Player()+0x8f2)=1;
    // A new process in a reused seat starts its cumulative counters at zero.
    // Short network gaps from the same client must retain the old totals.
    static uint32_t sessions[5]{};
    for(int seat=1;seat<=4;seat++) if(seat!=coop::seat()) {
        auto id=coop::peerSession(seat);
        if(!id || id==sessions[seat]) continue;
        sessions[seat]=id;
        droppedBody[seat]=false;
        for(auto& e:mission) e.appliedDamage[seat-1]=0;
        animations[seat]={};
        std::memset(seenBlast[seat],0,sizeof(seenBlast[seat]));
        combatLog("peer session P%d %x\n",seat,id);
    }
    // Explicit isolated stress harness. These fixtures bypass campaign authority.
    if(peerAI::stress && soldiers.manager && (stageAllyTemplate || soldierTemplate) && PrimaryLive() && !failedMission) {
        static unsigned frames=0,count=0;
        if(++frames%6==0 && frames>120 && count<64 && frames<720) {
            auto m=soldiers.manager;
            auto b=CreateSoldier(ctx,soldierTemplate,4);
            if(b.live()) {
                coop::Pose pose{};
                std::memcpy(pose.eye,HostPtr(Player()+0xa0),12);
                pose.eye[1]+=1.45f;pose.eye[0]-=float(count%10)*1.8f+3;pose.eye[2]+=float(count/10)*1.1f-2;
                pose.aim[2]=1;
                PlaceSoldier(b.actor,pose);

                ++count;
            }
            combatLog("pool check %u %x %u %u %u %u\n",count,b.actor,R32(m+0x79a8),R32(m+0x79b8),R32(m+0x79c8),R32(m+0x79d8));
        }
    }
    DropRemoteSoldiers(ctx,false);
    TryLocalBody(ctx);
    SyncGoals(ctx);
    SyncCampaignAllies(ctx);
    SyncPickups(ctx);
    for(int i=1;i<=4;i++) if(i!=coop::seat()) ApplyBlasts(ctx,i);
    ApplyRockets(ctx);
    ApplyFight(ctx);
    AuditLivingEnemies(ctx);
    ApplyProps(ctx);
    ticking=false;
}
static void DriveExtras(X86Context ctx) {
    static unsigned tick=0;
    ++tick;
    for(int i=1;i<4;i++) {
        auto& extra=extras[i];
        if(!extra.live()) continue;
        coop::Pose pose{};
        if(!coop::seatPose(i+1,pose) || (pose.trigger&coop::Down)) {
            pose={};
            pose.eye[1]=-100;
            pose.aim[2]=1;
        }
        else ReplayRounds(ctx,extra.actor,pose,i+1);
        PlaceSoldier(extra.actor,pose);
        if(combatTrace && tick%30==0 && R32(extra.actor+0x328))
            combatLog("model P%d %x %.2f %.2f %.2f %s\n",i+1,extra.actor,pose.eye[0],pose.eye[1],pose.eye[2],
                      ReadCString(R32(extra.actor+0x328)+0x5c,13).c_str());
    }
}
static void DriveTeammate(X86Context& ctx,uint32_t actor) {
    static uint32_t world=0;
    static constexpr uint32_t offsets[]={0x20,0x70,0x90,0xA0,0xD0,0xE0,0xF0,0x100,0x190,0x210,0x220,0x230};
    static float original[std::size(offsets)][3];
    static bool moved=false;
    if (!coop::useAlly() && !moved) return;
    if (!actor || actor==Player() || R32(actor+0xC4)!=1) return;
    if (world!=R32(kWorld)) { world=R32(kWorld); moved=false; }
    if (actor!=netActor || R32(actor+0x374)!=netSerial || R32(actor+0x324)!=netBrain) return;

    coop::Pose other{};
    bool active=coop::useAlly() && coop::remotePose(other,0);
    if(npcRoute && coop::seat()==1) {
        static unsigned tick=0,id=0;
        static float target[3]{};
        if(++tick%6==0) if(auto file=std::fopen("npc.txt","r")) {
            unsigned next; float v[3];
            if(std::fscanf(file,"%u %f %f %f",&next,v,v+1,v+2)==4) {
                id=next;
                std::memcpy(target,v,sizeof(v));
            }
            std::fclose(file);
        }
        if(id) for(auto& e:mission) if(e.spawn==routeSpawn && TrackedEnemy(e.actor) && !R32(e.actor+0x384)) {
            if(tick%30==0) combatLog("route %u %x %.2f %.2f %.2f\n",id,e.actor,G<float>(e.actor+0xa0),G<float>(e.actor+0xa4),G<float>(e.actor+0xa8));
            for(unsigned i=0;i<3;i++) {
                float delta=target[i]-G<float>(e.actor+0xa0+4*i);
                for(unsigned field:{0x20u,0xa0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                    G<float>(e.actor+field+4*i)+=delta;
            }
        }
    }
    if(active && combatTrace && std::getenv("BLACK_TEST_PAD")) {
        static unsigned ticks=0;
        if(++ticks%15==0) {
            auto p=Player();

            auto ctrl=R32(actor+0x328);
            if(ctrl && R32(ctrl+0x54)) {
                auto st=R32(ctrl+0x54),bones=R32(st+0x50);
                unsigned count=G<uint16_t>(st+0x5e);
                float top=0;
                if(bones && count<=32) for(unsigned j=0;j<count;j++)
                    top=std::max(top,G<float>(bones+j*64+52));
                combatLog("rig %u %.3f %s\n",G<uint8_t>(actor+0x3a2),top,ReadCString(ctrl+0x5c,13).c_str());
            }
            if(ctrl) combatLog("peer pose crouch %u feet %.3f lower %s upper %s\n",G<uint8_t>(actor+0x3a2),G<float>(actor+0xa4),ReadCString(ctrl+0x5c,13).c_str(),ReadCString(ctrl+0x69,13).c_str());
            combatLog("eyes %u %.2f %.2f %.2f health %.2f\n",ticks,G<float>(p+0x100),G<float>(p+0x104),G<float>(p+0x108),G<float>(p+0x2f0));
            for(auto& e:mission) if(TrackedEnemy(e.actor) && !R32(e.actor+0x384)) {
                auto a=e.actor,b=R32(a+0x324),ac=R32(a+0x328);
                if(ac && R32(ac+0x54)){
                    auto st=R32(ac+0x54),bones=R32(st+0x50);
                    combatLog("pose %x frame %.3f bone %.4f %.4f flags %d %x\n",e.key,G<float>(st+20),bones?G<float>(bones+64*6):0,bones?G<float>(bones+64*9):0,G<uint8_t>(ac+0xba),R32(ac+0x234));
                }
                if(b && coop::seat()==1 && netActor && (e.seesGuest || SelectedTarget(b)==Player())) {
                    float scores[2]={-1,-1};
                    int sight[2]={};
                    auto pool=R32(0x2d1988);
                    for(unsigned j=0;j<3 && pool;j++) {
                        auto entry=b+0x160+j*0x60,slot=R32(entry);
                        if(slot>=32 || R32(pool+0xfb0+slot*12)) continue;
                        auto candidate=R32(pool+0xfb4+slot*12);
                        if(candidate!=p && candidate!=netActor) continue;
                        scores[candidate==netActor]=G<float>(entry+12);
                        sight[candidate==netActor]=G<uint8_t>(entry+6);
                    }
                    combatLog("choices %x filter %u p1 %.3f %d p2 %.3f %d selected %d\n",e.key,R32(b+0x28c),scores[0],sight[0],scores[1],sight[1],SelectedTarget(b)==p?1:SelectedTarget(b)==netActor?2:0);
                }
                combatLog("mob %x %x %.2f %.2f %.2f hp %.1f vis %d tgt %x dir %.2f %.2f clip %s\n",e.key,a,G<float>(a+0xa0),G<float>(a+0xa4),G<float>(a+0xa8),G<float>(a+0x2f0),int(e.seesGuest),b?SelectedTarget(b):0,G<float>(a+0x90),G<float>(a+0x98),ac?ReadCString(ac+kAnimName,13).c_str():"");
            }
        }
    }
    if(combatTrace && coop::seat()==1 && std::getenv("BLACK_TEST_TARGET") && std::getenv("BLACK_TEST_PAD")) {
        auto worldActors=R32(0x2d1988);
        for(unsigned j=0;j<32 && worldActors;j++) {
            auto slot=worldActors+0xfb0+j*12;
            if(R32(slot)) continue;
            auto ally=R32(slot+4);
            if(!ally || ally==actor || ally==Player() || R32(ally+0xc4)!=1 || R32(ally+0x384) ||
               R32(ally+0x39c)!=R32(actor+0x39c)) continue;
            std::memcpy(other.eye,HostPtr(ally+0xa0),12);
            other.eye[1]+=1.45f;
            other.eye[2]+=.8f;
            break;
        }
    }
    float dx=other.eye[0]-G<float>(Player()+0x100);
    float dz=other.eye[2]-G<float>(Player()+0x108);
    float dist=dx*dx+dz*dz;
    // Reject implausible coordinates without disabling simulation across
    // Treneska's valleys. Visibility is handled by the native renderer.
    if(!active && coop::useAlly()) {
        // Do not restore a disconnected player's soldier at its template spawn.
        coop::Pose hidden{};
        hidden.eye[1]=-100;
        hidden.aim[2]=1;
        PlaceSoldier(actor,hidden);
        return;
    }
    if (!active || dist>4000000 || std::abs(other.eye[1]-G<float>(Player()+0x104))>512) {
        animations[ActorSeat(actor)].health=0; animations[ActorSeat(actor)].flinch=false;
        if (moved) {
            for (size_t i=0;i<std::size(offsets);++i)
                std::memcpy(HostPtr(actor+offsets[i]),original[i],12);
            moved=false;
        }
        return;
    }
    if (!moved) {
        for (size_t i=0;i<std::size(offsets);++i)
            std::memcpy(original[i],HostPtr(actor+offsets[i]),12);
        moved=true;
    }
    coop::soldierActive();
    if(other.trigger&coop::Down) {
        animations[ActorSeat(actor)].health=0; animations[ActorSeat(actor)].flinch=false;
        other.eye[1]-=50;
        for(auto& e:mission) e.seesGuest=false;
    }
    else {
        ReplayRounds(ctx,actor,other,ActorSeat(actor));
        if(!std::getenv("BLACK_TEST_TARGET")) coop::soldierPose(other);
    }
    PlaceSoldier(actor,other);
}
// 1801b0's second argument defers pose evaluation to the next frame.
X86_EXTERN_FUNC(__imp__sub_001801B0);
X86_FUNC(sub_001801B0) {
    auto soldier=coop::useAlly() && ctx.eax ? R32(ctx.eax) : 0;
    if(soldier && soldier!=Player() && (TrackedEnemy(soldier) || Ally(soldier) ||
       ActorSeat(soldier)>0 || R32(soldier+0x384)==1 || R32(soldier+0x384)==2)) {
        if(combatTrace && G<uint8_t>(ctx.esp+8)) {
            static unsigned skips=0;
            if(++skips%300==1) combatLog("full pose %x\n",R32(ctx.eax));
        }
        W32(ctx.esp+8,0);
        // 17DA70 selects a reduced bone mask for distant actors and a
        // second mask outside the camera. B6 bypasses both for this tick.
        auto ac=ctx.eax, actor=R32(ac);
        auto old=G<uint8_t>(ac+0xb6);
        float visible=G<float>(actor+0x300);
        G<uint8_t>(ac+0xb6)=1;
        G<float>(actor+0x300)=1.f;
        __imp__sub_001801B0(ctx,base);
        G<float>(actor+0x300)=visible;
        G<uint8_t>(ac+0xb6)=old;
        return;
    }
    __imp__sub_001801B0(ctx,base);
}
bool IsFireClip(const std::string& name);
void CoopAnimationTick(X86Context& ctx,uint32_t ac,uint32_t clip) {
    if(arena::active && arena::entered && R32(kWorld) && Player() && R32(ac+kAnimOwner)==Player()) {
        auto p=Player();
        if(++arena::ticks==1 && arena::customSpawn) {
            for(int i=0;i<3;i++) {
                float delta=arena::spawn[i]-G<float>(p+0xa0+i*4);
                for(auto field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                    G<float>(p+field+i*4)+=delta;
            }
        }
        if(combatTrace && arena::ticks%60==1)
            combatLog("arena %u player %.3f %.3f %.3f\n",arena::ticks,G<float>(p+0xa0),G<float>(p+0xa4),G<float>(p+0xa8));
    }
    if(coop::useAlly()) {
        MatchPerformance(ctx,ac);
        SyncEnemy(ctx,R32(ac+kAnimOwner));
    }
    // An encounter soldier can stop evaluating its clip outside the camera.
    // Anchor it from the local player update even while it is out of view.
    if(coop::useAlly() && !failedMission && Player() && R32(ac+kAnimOwner)==Player()) {
        if(coop::pausePage()) HoldPausePosition();
        auto listener=Player();
        sound::UpdatePeerListener(coop::spectating()?orbitListener:&G<float>(listener+0xa0),
                                  &G<float>(listener+0xf0));
        TickCoopWorld(ctx);
        if(clip) DriveExtras(ctx);
    }
    if(coop::useAlly() && clip && standalonePeer && R32(ac+kAnimOwner)==Player() && PrimaryLive()) {
        if(combatTrace) {
            static unsigned samples=0;
            if(++samples%60==1) combatLog("standalone %x serial %u brain %x state %u frozen %u hp %.1f team %u\n",
                netActor,R32(netActor+0x374),R32(netActor+0x324),R32(netActor+0x384),G<uint8_t>(netActor+0x3a8),G<float>(netActor+0x2f0),R32(netActor+0x39c));
        }
        DriveTeammate(ctx,netActor);
    } else if(coop::useAlly() && clip && !standalonePeer) DriveTeammate(ctx,R32(ac+kAnimOwner));
    if (R32(ac + kAnimOwner) != Player() || !clip) return;
    if (coop::enabled()) {
        auto name = ReadCString(ac + kAnimName, 13);
        uint32_t id = 2166136261u;
        for (unsigned char ch : name) id = (id ^ ch) * 16777619u;
        uint32_t family = 0;
        if (name.starts_with("FP_")) {
            for (size_t i=3; i<name.size() && i<6 && name[i]!='_'; ++i)
                family = (family << 8) | uint8_t(name[i]);
        }
        if(combatTrace && R32(Player()+0x29c)) {
            static uint32_t previous=0;
            auto gun=R32(Player()+0x29c);
            if(previous!=id){
                combatLog("local clip %s %x state %u request %u\n",name.c_str(),id,R32(gun+0xd8),R32(Player()+0x32c));
                previous=id;
            }
        }
        auto equipped=R32(Player()+0x29c);
        coop::animation(id, IsFireClip(name), family, equipped &&
            coop::reloadState(R32(equipped+kWeaponState),R32(Player()+0x32c)));
        if (equipped && coop::useAlly()) coop::equipment(G<uint8_t>(equipped),G<float>(Player()+0x2f0),localHeavyHitSerial,G<uint8_t>(equipped+0x108)!=0);
    }
}

// LOD and draw distances reach this many times farther: each compare sees a distance that much shorter or a
// limit that much longer. Characters, props, pickups, ground cover, particles and bullet holes
static float Reach() { return float(std::clamp(game::Opt().draw_distance, 1u, 16u)); }
void DistanceShorter(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] /= Reach(); }
void DistanceShorterSquared(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] /= Reach() * Reach(); }
void LimitLonger(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] *= Reach(); }
void CharacterDetail(X86Context& ctx, uint8_t*) {
    if(coop::useAlly() && (TrackedEnemy(ctx.edx) || Ally(ctx.edx))) ctx.xmm[1].f[0]=0;
    else ctx.xmm[1].f[0] /= Reach();
}
void PropLimit(X86Context& ctx, uint8_t*) { ctx.xmm[2].f[0] *= Reach() * Reach(); }
constexpr uint32_t kParticleFarCut = 0xC4;
constexpr uint32_t kCameraFarCut = 0x88;

// edi a particle type, xmm1 the view's scale, xmm2 its far cut under the camera's (edx): the fade before
// it starts as much farther as the cut got
void ParticleFade(X86Context& ctx, uint8_t*) {
    float cut = std::min(G<float>(ctx.edi + kParticleFarCut) * ctx.xmm[1].f[0], G<float>(ctx.edx + kCameraFarCut));
    if (Reach() > 1 && cut > 0) ctx.xmm[3].f[0] *= ctx.xmm[2].f[0] / cut;
}

constexpr uint32_t kViewportFov = 0x6C;  // a copy of the camera's

// eax the viewport, xmm1 one over its view window width: particle fades scale with it. A wide view ends the
// fade in before the 0.08 near plane and smoke, fire and trails go
void ParticleView(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] /= GameViewShare(G<float>(ctx.eax + kViewportFov)); }

// ground cover and its patches
constexpr uint32_t kCoverPatches = 0x28;
constexpr uint32_t kPatchCount = 63;
constexpr uint32_t kPatchSize = 16;
constexpr uint32_t kPatchDistance = 4;

// ebx the ground cover, 63 patches a frame: full, a nearer patch replaces the farthest
void GroundCoverFull(X86Context& ctx, uint8_t*) {
    if (ctx.eax < kPatchCount || game::Opt().draw_distance <= 1) return;
    uint32_t list = ctx.ebx + kCoverPatches;
    uint32_t last = list;
    for (uint32_t at = list + kPatchSize; at < list + kPatchCount * kPatchSize; at += kPatchSize)
        if (G<float>(at + kPatchDistance) > G<float>(last + kPatchDistance)) last = at;
    if (!(ctx.xmm[2].f[0] < G<float>(last + kPatchDistance))) return;
    W32(last, R32(ctx.ebp + 8));
    G<float>(last + kPatchDistance) = ctx.xmm[2].f[0];
    G<float>(last + 8) = ctx.xmm[1].f[0];
    G<uint8_t>(last + 0xC) = uint8_t(ctx.ecx);
    G<uint8_t>(last + 0xD) = ctx.edx == 2;
}

// List 1 holds skinned soldiers, including corpses. 15A820 silently
// drops submissions at capacity while their weapons still draw on list 0.
// The native initializer resets the lists before this mission hook.
void DrawListRoom(X86Context&, uint8_t*) {
    const uint32_t caps[] = {4096, coop::enabled() ? 256u : 0u, 2048, 512};
    static uint32_t room[4];
    uint32_t list = R32(kDisplay) + kDisplayDrawLists;
    for (int i = 0; i < 4; i++, list += kDrawListSize) {
        if (!caps[i]) continue;
        if (!room[i]) room[i] = mem::AllocSystem(caps[i] * 28);
        if (!room[i]) continue;
        W32(list + kDrawListRoom, room[i]);
        if (R32(list + 4)) W32(list + 4, room[i] + caps[i] * 20);
        W32(list + kDrawListCap, caps[i]);
    }
}

// reload animations start the screen blur
bool ReloadBlur(X86Context&, uint8_t*) { return game::Opt().reload_blur; }

// a mission loading: true loads it as a profile without the silver guns and the M16A2 would
bool NormalWeapons(X86Context&, uint8_t*) { return !(coop::enabled() ? coop::silverWeapons() : game::Opt().silver_weapons); }

// A or Start on any pad, or the left mouse button, on the press
static bool SkipPressed() {
    static bool held = true;
    bool down = input::LeftButton();
    for (int port = 0; port < 4; port++) {
        input::Pad pad = input::Poll(port);
        down |= pad.analog[0] || (pad.buttons & 0x10);
    }
    bool pressed = down && !held;
    held = down;
    return pressed;
}

// film player: +0 the movie
constexpr uint32_t kFilmStop = 0x1B9;
// The film player, one for every film: a film ends on a press unless the film table marks it as menu background
void SkipVideo(X86Context&, uint8_t*) {
    bool pressed = SkipPressed();
    uint32_t game_object = R32(kGame);
    uint32_t player = game_object + kFrontEnd + kFilmPlayer;
    uint32_t film = R32(game_object + kCurrentFilm);
    uint32_t state = R32(player + kFilmState);
    bool background = film < kFilms && G<uint8_t>(kFilmTable + film * kFilmEntry + kFilmBehindMenu);
    if (background || state < 2 || state > kFilmPlaying) return;
    constexpr uint32_t kFilmName = 0x84;
    std::string name = ReadCString(player + kFilmName, 8);
    bool intro = name.rfind("LO_", 0) == 0 || name.rfind("02_", 0) == 0;
    uint32_t key=2166136261u;
    for(unsigned char c:name) key=(key^c)*16777619u;
    bool testFilm=combatTrace && std::getenv("BLACK_TEST_PAD") &&
                  std::getenv("BLACK_TEST_FILM") && name.rfind("02_",0)==0;
    if(testFilm) {
        static int frames=0;
        if(++frames==8 && coop::seat()==2) pressed=true;
    }
    bool joining=coop::pendingJoin().mission!=0;
    bool shared=coop::enabled() && !joining && !name.empty() && coop::skipFilm(key,pressed);
    if(joining) pressed=true;
    if((pressed || shared) && !G<uint8_t>(player+kFilmStop)) combatLog("film %s local %d shared %d\n",name.c_str(),int(pressed),int(shared));
    if (shared || pressed || (game::Opt().skip_intros && intro && !testFilm)) G<uint8_t>(player + kFilmStop) = 1;
}
