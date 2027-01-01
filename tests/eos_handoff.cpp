// Build with the EOS SDK include directory and import library. No login or
// network is needed. Drive the real lobby worker and co-op pump independently.
#define BLACK_ONLINE
#define BLACK_EOS
#include "../src/game/coop.cpp"
#include <eos_sdk.h>
#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>
#include <cassert>

namespace mock {
using R=EOS_EResult;
using Status=EOS_ELobbyMemberStatus;
constexpr auto ok=R::EOS_Success;
auto p1=reinterpret_cast<EOS_ProductUserId>(1);
auto p2=reinterpret_cast<EOS_ProductUserId>(2);
constexpr char lobby[]="BLCK1ABC123";
EOS_LobbyDetails_Info info{};
bool online=true,failPromotion=false;
std::string calls;
R attribute(const char* name,EOS_Lobby_Attribute** out) {
    static EOS_Lobby_AttributeData data{};
    static EOS_Lobby_Attribute value{};
    data.Value.AsUtf8=!strcmp(name,"build")?BLACK_COOP_BUILD:
        !strcmp(name,"room")?"123456789":!strcmp(name,"title")?"TEST":
        !strcmp(name,"seat2")?"P2":!strcmp(name,"movement")?"7":"1";
    data.ValueType=EOS_EAttributeType::EOS_AT_STRING;
    value.Data=&data;*out=&value;return ok;
}
void promote(const EOS_Lobby_PromoteMemberOptions* opts,void* ctx,EOS_Lobby_OnPromoteMemberCallback cb) {
    assert(opts->LocalUserId==p1 && opts->TargetUserId==p2 && lobby==std::string(opts->LobbyId));
    calls+='P';
    EOS_Lobby_PromoteMemberCallbackInfo result{};
    result.ClientData=ctx;result.ResultCode=failPromotion?R::EOS_NotFound:ok;
    cb(&result);
}
void leave(void* ctx,EOS_Lobby_OnLeaveLobbyCallback cb) {
    calls+='L';
    EOS_Lobby_LeaveLobbyCallbackInfo result{};
    result.ClientData=ctx;result.ResultCode=ok;
    cb(&result);
}
}
#define EOS_Lobby_PromoteMember(h,o,c,f) mock::promote(o,c,f)
#define EOS_Lobby_LeaveLobby(h,o,c,f) mock::leave(c,f)
#define EOS_P2P_CloseConnections(h,o) mock::calls+='C'
#define EOS_Connect_GetLoginStatus(h,u) (mock::online?EOS_ELoginStatus::EOS_LS_LoggedIn:EOS_ELoginStatus::EOS_LS_NotLoggedIn)
#define EOS_Lobby_CopyLobbyDetailsHandle(h,o,d) mock::ok
#define EOS_LobbyDetails_CopyInfo(h,o,d) (*(d)=&mock::info,mock::ok)
#define EOS_LobbyDetails_Info_Release(i) ((void)0)
#define EOS_LobbyDetails_CopyAttributeByKey(h,o,d) mock::attribute((o)->AttrKey,d)
#define EOS_Lobby_Attribute_Release(i) ((void)0)
#define EOS_LobbyDetails_GetMemberCount(h,o) 1u
#define EOS_LobbyDetails_GetMemberByIndex(h,o) mock::p2
#define EOS_ProductUserId_ToString(id,b,n) (strcpy_s(b,*(n),(id)==mock::p1?"P1":"P2"),mock::ok)
#define EOS_Lobby_UpdateLobbyModification(h,o,d) mock::R::EOS_TooManyRequests
#include "../src/common/online.cpp"

int main() {
    using namespace mock;
    auto& s=online::service;
    for(bool refused:{false,true}) {
        failPromotion=refused;calls.clear();
        s.epoch=s.generation;s.current=lobby;s.seat=1;s.me=p1;
        s.session.kind=s.task.kind=online::Task::Host;
        s.channels[0].peer=s.peers[0]=p2;
        s.channels[1].local=true;
        assert(!s.soleGuest());
        s.channels[1].local=false;
        s.banned.push_back(p2);
        assert(!s.soleGuest());
        s.banned.clear();
        online::stop();online::stop();
        s.epoch=s.generation;s.leave();
        assert(calls=="PCL");
    }
    puts("PASS promote sole guest before disconnect and leave, including fallback on error");
    s.current=lobby;s.me=p2;s.pendingOwner=p1;s.assignedSeat=2;
    s.session.kind=s.task.kind=online::Task::Join;
    s.view.room=123456789;s.view.seat=2;
    s.channels[0].peer=s.peers[0]=p1;
    info.MaxMembers=4;info.BucketId="BLCKONLINE1";info.LobbyOwnerUserId=p1;
    assert(coop::begin(false,0,123456789,2,coop::Route::Server,1,4));
    const auto now=coop::Clock::now();
    coop::progress={7,3};coop::areaId=701;
    coop::links[0]->wasPlaying=true;
    coop::links[0]->seen=now-std::chrono::seconds(60);
    coop::board.seats[1].kills=9;
    s.refresh();
    coop::pump({},now);
    assert(coop::seat()==2 && !coop::controlsEnemies());
    auto notify=[&](Status status){
        EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo event{};
        event.ClientData=&s;event.LobbyId=lobby;event.TargetUserId=p2;event.CurrentStatus=status;
        online::Service::membership(&event);
    };
    notify(Status::EOS_LMS_PROMOTED);
    s.refresh(); // Details still say P1.
    assert(!online::takeOwnerChange());
    info.LobbyOwnerUserId=p2;
    mock::online=false;s.refresh();
    assert(!online::takeOwnerChange());
    notify(Status::EOS_LMS_DISCONNECTED);
    mock::online=true;s.refresh();
    assert(!online::takeOwnerChange());
    puts("PASS no promotion from packet loss, stale ownership, lost login or lost lobby membership");
    notify(Status::EOS_LMS_JOINED);
    notify(Status::EOS_LMS_PROMOTED);
    s.refresh();
    // Force the next directory write to fail before the game consumes the role.
    try {s.refresh();assert(false);}catch(R result){assert(result==R::EOS_TooManyRequests);}
    coop::pump({},now);
    assert(coop::seat()==1 && coop::controlsEnemies() && !online::takeOwnerChange());
    assert(coop::board.seats[0].kills==9 && coop::progress.level==7 && coop::progress.attempt==3);
    assert(online::directory().code=="ABC123" && online::directory().room==123456789);
    assert(!coop::poll().offlineSeconds && !online::memberMask());
    puts("PASS P2 takes over the same mission and room even if updating the listing fails");
}
