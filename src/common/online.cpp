// One SDK thread owns platform ticks, handles, callbacks and lobby membership.
// The game only exchanges bounded datagram queues and directory snapshots.
#include "online.h"
#include "coop_build.h"
#include "../game/coop.h"
#ifdef BLACK_EOS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "hosting.h"
#include <unordered_map>
#include <eos_sdk.h>
#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>
#include <BLCKONLINE.credentials.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <thread>
#include <string_view>
namespace online {
namespace {
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
using ID=EOS_ProductUserId;
using R=EOS_EResult;
using C=SampleConstants;
constexpr auto ok=R::EOS_Success;
static_assert(EOS_P2P_MAX_PACKET_SIZE>=1170);
constexpr const char* maps[]={"VEBLENSK","TRENESKA","NASZRAN","FOUNDRY","ASYLUM","DOCKYARD","BRIDGE","GULAG"};
std::string clean(std::string s){
    std::string t;
    for(char c:s){
        if(c>='a'&&c<='z') c-=32;
        if((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c==' '||c=='_'||c=='-') t+=c;
        if(t.size()==12) break;
    }
    return t.empty()?"BLACK":t;
}
std::string user(ID id){
    char buf[EOS_PRODUCTUSERID_MAX_LENGTH+1]{};
    int32_t len=sizeof(buf);
    return id && EOS_ProductUserId_ToString(id,buf,&len)==ok?buf:"";
}
struct Task {
    enum Kind {Idle,Browse,Host,Join} kind=Idle;
    std::string arg;
    bool hidden=false;
    unsigned skill=1,seats=4,room=0;
};
// Keep recent snapshots when loading stalls the consumer. The old queue
// discarded the newest packets while replaying up to 512 outdated ones.
static void enqueue(std::deque<std::string>& q,const char* bytes,unsigned size){
    if(q.size()>=96)q.pop_front();
    q.emplace_back(bytes,size);
}
struct Channel {
    std::deque<std::string> tx,rx;
    ID peer{};
    bool local=false;
    Clock::time_point seen{},retryAt{},nextDial{};
};
// Two processes in the same Windows account can share one EOS Product User ID.
// Give a local guest a real game seat without joining or leaving the host's EOS identity.
struct LocalPeer {
    HANDLE pipe=INVALID_HANDLE_VALUE;
    bool linked=false;
    ~LocalPeer(){close();}
    void close(){
        if(pipe!=INVALID_HANDLE_VALUE)CloseHandle(pipe);
        pipe=INVALID_HANDLE_VALUE;linked=false;
    }
    static std::string path(const std::string& id,unsigned index){
        return "\\\\.\\pipe\\BLCKONLINE-" BLACK_COOP_BUILD "-"+id+"-"+std::to_string(index+2);
    }
    bool listen(const std::string& id,unsigned index,unsigned room){
        if(pipe==INVALID_HANDLE_VALUE){
            pipe=CreateNamedPipeA(path(id,index).c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
                PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE|PIPE_NOWAIT|PIPE_REJECT_REMOTE_CLIENTS,
                1,256*1024,256*1024,0,nullptr);
            if(pipe==INVALID_HANDLE_VALUE)return false;
        }
        if(!ConnectNamedPipe(pipe,nullptr)){
            auto err=GetLastError();
            if(err==ERROR_PIPE_LISTENING)return false;
            if(err!=ERROR_PIPE_CONNECTED){close();return false;}
        }
        DWORD n=0;
        linked=WriteFile(pipe,&room,sizeof(room),&n,nullptr) && n==sizeof(room);
        if(!linked)close();
        return linked;
    }
    bool connect(const std::string& id,unsigned index,unsigned& room){
        pipe=CreateFileA(path(id,index).c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
            SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr);
        if(pipe==INVALID_HANDLE_VALUE)return false;
        DWORD mode=PIPE_READMODE_MESSAGE|PIPE_NOWAIT;
        if(SetNamedPipeHandleState(pipe,&mode,nullptr,nullptr)){
            auto until=Clock::now()+2s;
            while(Clock::now()<until){
                DWORD n=0;
                if(ReadFile(pipe,&room,sizeof(room),&n,nullptr)){
                    if(n==sizeof(room) && room>=100000000 && room<=999999999)return linked=true;
                    break;
                }
                if(GetLastError()!=ERROR_NO_DATA)break;
                std::this_thread::sleep_for(5ms);
            }
        }
        close();return false;
    }
    bool exchange(Channel& c){
        for(auto& data:c.tx){
            DWORD n=0;
            if(!WriteFile(pipe,data.data(),DWORD(data.size()),&n,nullptr) && GetLastError()!=ERROR_NO_DATA)
                return false;
        }
        c.tx.clear();
        for(unsigned j=0;j<512;j++){
            char bytes[1170];DWORD n=0;
            if(!ReadFile(pipe,bytes,sizeof(bytes),&n,nullptr))return GetLastError()==ERROR_NO_DATA;
            if(!n)return false;
            enqueue(c.rx,bytes,n);
            c.seen=Clock::now();
        }
        return true;
    }
};

// Public rooms on this Windows desktop don't need to wait for EOS indexing.
// The host owns the mapping. Readers copy a snapshot and drop their handle.
struct DesktopRoom {
    struct Record {
        ULONGLONG time;
        char id[12],name[13];
        unsigned count,limit,map,lives,rules,ping,skill,build; // friendly fire, silver weapons and three movement bits
    };
    static constexpr unsigned slots=8;
    static std::string key(unsigned i){return "Local\\BLCKONLINE-Listing-v2-"+std::to_string(i);}
    struct Guard {
        HANDLE h=CreateMutexA(nullptr,FALSE,"Local\\BLCKONLINE-Listing-v1");
        DWORD state=h?WaitForSingleObject(h,0):WAIT_FAILED;
        bool acquired() const {return state==WAIT_OBJECT_0 || state==WAIT_ABANDONED;}
        ~Guard(){if(acquired())ReleaseMutex(h);if(h)CloseHandle(h);}
    };
    HANDLE handle{};
    void close(){if(handle)CloseHandle(handle);handle=nullptr;}
    ~DesktopRoom(){close();}
    void publish(const Record& record){
        Guard guard;
        if(!guard.acquired())return;
        for(unsigned i=0;!handle && i<slots;i++){
            auto h=CreateFileMappingA(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Record),key(i).c_str());
            if(!h)continue;
            if(GetLastError()==ERROR_ALREADY_EXISTS)CloseHandle(h);
            else handle=h;
        }
        if(!handle)return;
        if(auto p=MapViewOfFile(handle,FILE_MAP_WRITE,0,0,sizeof(Record))){
            std::memcpy(p,&record,sizeof(record));
            UnmapViewOfFile(p);
        }
    }
    static void read(std::vector<Listing>& rows){
        Guard guard;
        if(!guard.acquired())return;
        rows.clear();
        for(unsigned i=0;i<slots;i++){
            auto h=OpenFileMappingA(FILE_MAP_READ,FALSE,key(i).c_str());
            if(!h)continue;
            Record r{};
            if(auto p=MapViewOfFile(h,FILE_MAP_READ,0,0,sizeof(r))){
                std::memcpy(&r,p,sizeof(r));UnmapViewOfFile(p);
            }
            CloseHandle(h);
            if(!r.time || GetTickCount64()-r.time>8000 || r.id[11] || r.name[12] ||
               r.limit<2 || r.limit>4 || !r.count || r.count>r.limit || r.map>=8 ||
               r.lives>99 || (r.rules>>2)>coop::MovementMask || r.skill>coop::AgainstAllOdds || r.ping>9999)continue;
            std::string id=r.id;
            if(id.size()!=11 || !id.starts_with("BLCK1") ||
               id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")!=std::string::npos)continue;
            rows.push_back({id,clean(r.name),maps[r.map],r.count,r.lives,r.rules&1u,r.ping,r.skill,r.limit,r.build==coopbuild::id,bool(r.rules&2u),r.rules>>2});
        }
    }
};

struct Result {
    bool done=false;
    R code=R::EOS_UnexpectedError;
    ID id{};
    EOS_ContinuanceToken token{};
    std::string lobby;
    template<class T> static void EOS_CALL complete(const T* info){
        auto& r=*static_cast<Result*>(info->ClientData);
        r.code=info->ResultCode;
        if constexpr(requires{info->LocalUserId;}) if(r.code==ok) r.id=info->LocalUserId;
        if constexpr(requires{info->ContinuanceToken;}) r.token=info->ContinuanceToken;
        if constexpr(requires{info->LobbyId;}) if(r.code==ok && info->LobbyId) r.lobby=info->LobbyId;
        r.done=true;
    }
};
struct Service {
    std::mutex mutex;
    Task task;
    unsigned generation=0,epoch=0,seat=0,level=0,lives=0,latency=0,advertisedSkill=1;
    bool fire=false,silver=false;
    unsigned movement=0;
    Directory view;
    Channel channels[3];
    LocalPeer local[3];
    DesktopRoom desktop;
    hosting::Slot hostSlot;
    Clock::time_point nextCreate{};
    Clock::time_point advertise{};
    std::vector<Listing> nearby;
    Clock::time_point scan{};
    bool localGuest=false;
    bool assigning=false;
    EOS_HPlatform platform{};
    EOS_HLobby lobby{};
    EOS_HP2P p2p{};
    EOS_HConnect connect{};
    EOS_P2P_SocketId socket{EOS_P2P_SOCKETID_API_LATEST,"BLCK" BLACK_COOP_BUILD};
    ID me{};
    std::string current;
    Task session;
    std::array<ID,3> peers{};
    EOS_NotificationId incoming=EOS_INVALID_NOTIFICATIONID,expiration=EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId membersChanged=EOS_INVALID_NOTIFICATIONID,attributesChanged=EOS_INVALID_NOTIFICATIONID;
    bool renew=false,dirty=false;
    ID pendingOwner{};
    // The worker publishes routes and the role change under the same lock.
    // Do not carry the previous owner's packets across that boundary.
    unsigned changedSeat=0;
    ID promote{},exitOwner{};
    // Worker only. EOS may deliver the status before its cached details change.
    ID announcedOwner{};
    bool membershipLost=false,leaving=false;
    bool promotionError=false;
    bool removed=false;
    std::vector<ID> banned;
    Clock::time_point nextKick{};
    std::array<std::string,3> seatUsers{};
    unsigned assignedSeat=0;
    Clock::time_point nextRequest{};
    static void EOS_CALL membership(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo* event){
        auto& s=*static_cast<Service*>(event->ClientData);
        if(!event->LobbyId || s.current!=event->LobbyId)return;
        s.dirty=true;
        using Status=EOS_ELobbyMemberStatus;
        const auto status=event->CurrentStatus;
        if(status==Status::EOS_LMS_PROMOTED)s.announcedOwner=event->TargetUserId;
        else if(status!=Status::EOS_LMS_JOINED && s.announcedOwner==event->TargetUserId)s.announcedOwner={};
        if(event->TargetUserId!=s.me)return;
        if(status==Status::EOS_LMS_LEFT || status==Status::EOS_LMS_DISCONNECTED ||
           status==Status::EOS_LMS_KICKED || status==Status::EOS_LMS_CLOSED)s.membershipLost=true;
        if(status==Status::EOS_LMS_JOINED)s.membershipLost=false;
        if(status==Status::EOS_LMS_KICKED){
            std::lock_guard lock(s.mutex);
            if(s.epoch==s.generation)s.removed=true;
        }
    }
    static void EOS_CALL attributes(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo* event){
        auto& s=*static_cast<Service*>(event->ClientData);
        if(event->LobbyId && s.current==event->LobbyId)s.dirty=true;
    }
    // Channel 1 is reserved for the host's slot handshake. Never accept a
    // guest's choice of slot or a reply from a previous lobby.
    void slotPacket(ID to,unsigned number){
        if(current.size()!=11 || !to)return;
        unsigned char data[12]{};
        std::memcpy(data,current.data(),11);data[11]=static_cast<unsigned char>(number);
        EOS_P2P_SendPacketOptions opt{EOS_P2P_SENDPACKET_API_LATEST,me,to,&socket,1,
            sizeof(data),data,EOS_TRUE,EOS_EPacketReliability::EOS_PR_UnreliableUnordered};
        EOS_P2P_SendPacket(p2p,&opt);
    }
    void receiveSlot(ID from,const char* data,unsigned size){
        if(!from || size!=12 || current.size()!=11 || std::memcmp(data,current.data(),11))return;
        unsigned number=static_cast<unsigned char>(data[11]);
        if(session.kind==Task::Host && !number){
            for(unsigned i=0;i<3;i++)if(peers[i]==from)slotPacket(from,i+2);
        }else if(session.kind==Task::Join && from==pendingOwner && number>=2 && number<=4 && !assignedSeat){
            assignedSeat=number;dirty=true;
        }
    }
    static void EOS_CALL expiring(const EOS_Connect_AuthExpirationCallbackInfo* info){
        static_cast<Service*>(info->ClientData)->renew=true;
    }
    bool runtimeMissing=false;
    std::jthread worker;
    // Called with mutex held, before submit clears the current routes.
    ID soleGuest() const {
        if(seat!=1 || task.kind!=Task::Host)return {};
        ID target{};
        for(const auto& c:channels){
            if(c.local || (target && c.peer))return {};
            if(c.peer)target=c.peer;
        }
        if(std::find(banned.begin(),banned.end(),target)!=banned.end())return {};
        return target;
    }
    void submit(Task next,unsigned map=0,unsigned count=0){
        nearby.clear();scan={};
        banned.clear();removed=false;nextKick={};
        promote={};promotionError=false;changedSeat=0;++generation;task=next;advertisedSkill=next.skill;level=map;lives=count;fire=silver=false;movement=0;latency=0;seat=0;
        for(auto& c:channels)c={};
        view={};view.busy=task.kind!=Task::Idle;
        view.message=task.kind==Task::Browse?"SEARCHING":task.kind==Task::Host?"CREATING GAME":"JOINING";
        if(view.busy && runtimeMissing){
            view.busy=false;
            view.message="EOS REPAIR FAILED";
            return;
        }
        if(view.busy && !worker.joinable()) worker=std::jthread([this](std::stop_token st){run(st);});
    }
    void pump();
    void run(std::stop_token);
    void leave();
    void enter(Task);
    void refresh();
    void check(R r){if(r!=ok)throw r;}
    R wait(Result& result){
        while(!result.done){pump();std::this_thread::sleep_for(4ms);}
        return result.code;
    }
    static void EOS_CALL request(const EOS_P2P_OnIncomingConnectionRequestInfo* info){
        auto& s=*static_cast<Service*>(info->ClientData);
        auto id=info->RemoteUserId;
        if(id && (id==s.pendingOwner || std::find(s.peers.begin(),s.peers.end(),id)!=s.peers.end())){
            EOS_P2P_AcceptConnectionOptions opt{EOS_P2P_ACCEPTCONNECTION_API_LATEST,s.me,id,&s.socket};
            EOS_P2P_AcceptConnection(s.p2p,&opt);
        }
    }
    void login(){
        if(!platform){
            EOS_Platform_Options o{};
            o.ApiVersion=EOS_PLATFORM_OPTIONS_API_LATEST;
            o.ProductId=C::ProductId;o.SandboxId=C::SandboxId;o.DeploymentId=C::DeploymentId;
            o.ClientCredentials.ClientId=C::ClientCredentialsId;
            o.ClientCredentials.ClientSecret=C::ClientCredentialsSecret;
            o.Flags=EOS_PF_DISABLE_OVERLAY;
            platform=EOS_Platform_Create(&o);
            if(!platform)throw R::EOS_InvalidParameters;
            lobby=EOS_Platform_GetLobbyInterface(platform);
            EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions m{EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST};
            membersChanged=EOS_Lobby_AddNotifyLobbyMemberStatusReceived(lobby,&m,this,membership);
            EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions a{EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST};
            attributesChanged=EOS_Lobby_AddNotifyLobbyUpdateReceived(lobby,&a,this,attributes);
            connect=EOS_Platform_GetConnectInterface(platform);
            p2p=EOS_Platform_GetP2PInterface(platform);
            EOS_Connect_AddNotifyAuthExpirationOptions expiry{EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST};
            expiration=EOS_Connect_AddNotifyAuthExpiration(connect,&expiry,this,expiring);
            EOS_P2P_SetRelayControlOptions relay{EOS_P2P_SETRELAYCONTROL_API_LATEST,EOS_ERelayControl::EOS_RC_AllowRelays};
            check(EOS_P2P_SetRelayControl(p2p,&relay));
        }
        if(me && !renew && EOS_Connect_GetLoginStatus(connect,me)==EOS_ELoginStatus::EOS_LS_LoggedIn)return;
        if(!me){
            EOS_Connect_CreateDeviceIdOptions d{EOS_CONNECT_CREATEDEVICEID_API_LATEST,"Windows PC"};
            Result device;
            EOS_Connect_CreateDeviceId(connect,&d,&device,Result::complete);
            if(wait(device)!=R::EOS_DuplicateNotAllowed)check(device.code);
        }
        EOS_Connect_Credentials cr{EOS_CONNECT_CREDENTIALS_API_LATEST,nullptr,EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN};
        EOS_Connect_UserLoginInfo ui{EOS_CONNECT_USERLOGININFO_API_LATEST,"Player"};
        EOS_Connect_LoginOptions opts{EOS_CONNECT_LOGIN_API_LATEST,&cr,&ui};
        Result auth;
        EOS_Connect_Login(connect,&opts,&auth,Result::complete);
        if(wait(auth)==R::EOS_InvalidUser && auth.token){
            EOS_Connect_CreateUserOptions cu{EOS_CONNECT_CREATEUSER_API_LATEST,auth.token};
            Result fresh;
            EOS_Connect_CreateUser(connect,&cu,&fresh,Result::complete);
            check(wait(fresh));me=fresh.id;
        }else{check(auth.code);me=auth.id;}
        renew=false;
        if(incoming!=EOS_INVALID_NOTIFICATIONID) EOS_P2P_RemoveNotifyPeerConnectionRequest(p2p,incoming);
        EOS_P2P_AddNotifyPeerConnectionRequestOptions req{EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST,me,&socket};
        incoming=EOS_P2P_AddNotifyPeerConnectionRequest(p2p,&req,this,request);
    }
} service;
constexpr char bucket[]="BLCKONLINE1";
std::string code(){
    std::string s;
    std::random_device rng;
    for(int i=0;i<6;i++)s+="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[rng()%32];
    return s;
}
unsigned roomKey(){return 100000000u+std::random_device{}()%900000000u;}
struct Details {
    EOS_HLobbyDetails h{};
    EOS_LobbyDetails_Info* info{};
    ~Details(){if(info)EOS_LobbyDetails_Info_Release(info);if(h)EOS_LobbyDetails_Release(h);}
    bool load(){
        EOS_LobbyDetails_CopyInfoOptions opt{EOS_LOBBYDETAILS_COPYINFO_API_LATEST};
        return EOS_LobbyDetails_CopyInfo(h,&opt,&info)==ok && info->BucketId &&
            std::string_view(info->BucketId)==bucket && info->MaxMembers>=2 && info->MaxMembers<=4;
    }
    std::string get(const char* k){
        EOS_LobbyDetails_CopyAttributeByKeyOptions opt{EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST,k};
        EOS_Lobby_Attribute* a{};
        if(EOS_LobbyDetails_CopyAttributeByKey(h,&opt,&a)!=ok)return {};
        std::string v;
        if(a->Data && a->Data->ValueType==EOS_EAttributeType::EOS_AT_STRING && a->Data->Value.AsUtf8)
            v=a->Data->Value.AsUtf8;
        EOS_Lobby_Attribute_Release(a);
        return v;
    }
    unsigned number(const char* k,unsigned max){
        auto v=get(k);
        if(v.empty() || v.size()>9 || v.find_first_not_of("0123456789")!=std::string::npos)return 0;
        unsigned n=unsigned(std::stoul(v));return n<=max?n:0;
    }
    Listing row(){
        return {info->LobbyId,clean(get("title")),maps[number("mission",7)],info->MaxMembers-info->AvailableSlots+number("localPlayers",3),
                number("lives",99),number("fire",1),number("ping",9999),number("skill",coop::AgainstAllOdds),info->MaxMembers,get("build")==BLACK_COOP_BUILD,number("silver",1)!=0,number("movement",coop::MovementMask)};
    }
};
void Service::enter(Task job){
    session=job;
    if(job.kind==Task::Host){
        auto id=std::string("BLCK1")+code();
        EOS_Lobby_CreateLobbyOptions opt{};
        opt.ApiVersion=EOS_LOBBY_CREATELOBBY_API_LATEST;
        opt.LocalUserId=me;opt.MaxLobbyMembers=job.seats;opt.BucketId=bucket;
        opt.PermissionLevel=job.hidden?EOS_ELobbyPermissionLevel::EOS_LPL_JOINVIAPRESENCE:EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
        opt.bDisableHostMigration=EOS_FALSE;opt.LobbyId=id.c_str();
        Result created;
        EOS_Lobby_CreateLobby(lobby,&opt,&created,Result::complete);
        check(wait(created));current=created.lobby;
        return;
    }
    if(job.kind==Task::Join && job.arg.size()==11 && job.arg.starts_with("BLCK1") &&
       job.arg.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")==std::string::npos){
        unsigned room=0;
        for(unsigned i=0;i<3;i++)if(local[i].connect(job.arg,i,room)){
            localGuest=true;
            std::lock_guard lock(mutex);
            if(generation==epoch){
                channels[i].local=true;
                view={};view.code=job.arg.substr(5);view.room=room;view.seat=i+2;
            }
            return;
        }
    }
    struct Search{EOS_HLobbySearch h{};~Search(){if(h)EOS_LobbySearch_Release(h);}} search;
    EOS_Lobby_CreateLobbySearchOptions opt{EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST,99};
    check(EOS_Lobby_CreateLobbySearch(lobby,&opt,&search.h));
    if(job.kind==Task::Join){
        EOS_LobbySearch_SetLobbyIdOptions byId{EOS_LOBBYSEARCH_SETLOBBYID_API_LATEST,job.arg.c_str()};
        check(EOS_LobbySearch_SetLobbyId(search.h,&byId));
    }else{
        EOS_Lobby_AttributeData a{EOS_LOBBY_ATTRIBUTEDATA_API_LATEST,EOS_LOBBY_SEARCH_BUCKET_ID};
        a.ValueType=EOS_EAttributeType::EOS_AT_STRING;a.Value.AsUtf8=bucket;
        EOS_LobbySearch_SetParameterOptions filter{EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST,&a,EOS_EComparisonOp::EOS_CO_EQUAL};
        check(EOS_LobbySearch_SetParameter(search.h,&filter));
    }
    EOS_LobbySearch_FindOptions find{EOS_LOBBYSEARCH_FIND_API_LATEST,me};
    Result found;
    EOS_LobbySearch_Find(search.h,&find,&found,Result::complete);
    check(wait(found));
    EOS_LobbySearch_GetSearchResultCountOptions count{EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST};
    auto n=EOS_LobbySearch_GetSearchResultCount(search.h,&count);
    Directory result;
    std::unordered_map<std::string,unsigned> listed;
    for(unsigned i=0;i<n;i++){
        Details d;
        EOS_LobbySearch_CopySearchResultByIndexOptions copy{EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST,i};
        if(EOS_LobbySearch_CopySearchResultByIndex(search.h,&copy,&d.h)!=ok || !d.load() ||
           !d.info->AvailableSlots || d.info->AvailableSlots>=d.info->MaxMembers || !d.number("room",999999999) || !d.info->LobbyId ||
           !std::string_view(d.info->LobbyId).starts_with("BLCK1") || std::strlen(d.info->LobbyId)!=11) continue;
        if(job.kind==Task::Join){
            if(job.arg!=d.info->LobbyId)continue;
            if(!d.row().compatible)throw R::EOS_IncompatibleVersion;
            if(d.row().count>=d.info->MaxMembers)throw R::EOS_LimitExceeded;
            if(d.info->LobbyOwnerUserId==me)throw R::EOS_AlreadyConfigured;
            EOS_Lobby_JoinLobbyOptions join{EOS_LOBBY_JOINLOBBY_API_LATEST,d.h,me};
            Result joined;
            EOS_Lobby_JoinLobby(lobby,&join,&joined,Result::complete);
            check(wait(joined));current=joined.lobby;
            return;
        }
        if(d.info->PermissionLevel==EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED)
            if(auto listing=d.row();listing.count<listing.capacity){
                auto owner=user(d.info->LobbyOwnerUserId);
                if(!owner.empty() && listed[owner]++<hosting::limit) result.rows.push_back(listing);
            }
    }
    if(job.kind==Task::Join)throw R::EOS_NotFound;
    std::sort(result.rows.begin(),result.rows.end(),[](auto& a,auto& b){return a.name==b.name?a.id<b.id:a.name<b.name;});
    result.message=result.rows.empty()?"NO OPEN GAMES":"SELECT A GAME";
    std::lock_guard lock(mutex);
    if(generation==epoch)view=result;
}
void Service::refresh(){
    Details d;
    EOS_Lobby_CopyLobbyDetailsHandleOptions copy{EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST,current.c_str(),me};
    check(EOS_Lobby_CopyLobbyDetailsHandle(lobby,&copy,&d.h));
    if(!d.load() || !current.starts_with("BLCK1") || current.size()!=11)throw R::EOS_NotFound;
    if(session.kind==Task::Join && d.get("build")!=BLACK_COOP_BUILD)throw R::EOS_IncompatibleVersion;
    auto owner=d.info->LobbyOwnerUserId;
    if(membershipLost || EOS_Connect_GetLoginStatus(connect,me)!=EOS_ELoginStatus::EOS_LS_LoggedIn)return;
    if(announcedOwner && owner!=announcedOwner)return;
    announcedOwner={};
    const bool takingOver=session.kind==Task::Join && owner==me;
    Directory next;
    next.code=current.substr(5);
    std::array<ID,3> routes{};
    if(!owner || d.info->MaxMembers<2 || d.info->MaxMembers>4)throw R::EOS_NotFound;
    // Only an EOS-confirmed owner change can turn the host into a guest.
    if(session.kind==Task::Host && owner!=me){
        std::lock_guard lock(mutex);
        if(epoch!=generation)return;
        session.kind=Task::Join;
        task=session;
        hostSlot.release();
        desktop.close();
        promote={};banned.clear();pendingOwner={};assignedSeat=0;
        peers={};
        for(auto& c:channels)c={};
    }
    if(takingOver){
        // EOS is the sole arbiter. A packet timeout is not permission
        // to split the squad into a second public lobby.
        std::lock_guard lock(mutex);
        if(epoch!=generation)return;
        if(removed || !pendingOwner || seat<2 || seat>4 || seat!=assignedSeat)throw R::EOS_NotFound;
        const unsigned room=d.number("room",999999999);
        if(!room || room!=view.room)throw R::EOS_NotFound;
        // Reserve our former seat for the outgoing owner if still present.
        seatUsers[assignedSeat-2]=user(pendingOwner);
    }
    if(session.kind==Task::Host || takingOver){
        if(owner!=me)throw R::EOS_NotFound;
        next.seat=1;next.room=takingOver?d.number("room",999999999):session.room;
        EOS_LobbyDetails_GetMemberCountOptions count{EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        auto n=EOS_LobbyDetails_GetMemberCount(d.h,&count);
        std::vector<ID> added,blocked;
        bool kickNow=false;
        {
            std::lock_guard lock(mutex);
            if(epoch!=generation)return;
            blocked=banned;
            kickNow=!blocked.empty() && Clock::now()>=nextKick;
            if(kickNow)nextKick=Clock::now()+3s;
        }
        for(unsigned i=0;i<n;i++){
            EOS_LobbyDetails_GetMemberByIndexOptions index{EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST,i};
            auto id=EOS_LobbyDetails_GetMemberByIndex(d.h,&index);
            if(!id || id==me)continue;
            if(std::find(blocked.begin(),blocked.end(),id)!=blocked.end()){
                // Only the EOS worker calls the SDK. Retry if membership
                // is stale or the same device joins the room again.
                if(kickNow){
                    EOS_Lobby_KickMemberOptions opt{EOS_LOBBY_KICKMEMBER_API_LATEST,current.c_str(),me,id};
                    Result done;
                    EOS_Lobby_KickMember(lobby,&opt,&done,Result::complete);
                    wait(done);
                }
                continue;
            }
            if(takingOver){
                auto name=user(id);
                auto it=std::find(seatUsers.begin(),seatUsers.end(),name);
                if(!name.empty() && it!=seatUsers.end() && unsigned(it-seatUsers.begin())<d.info->MaxMembers-1){
                    routes[it-seatUsers.begin()]=id;
                    continue;
                }
            }
            auto p=takingOver?peers.end():std::find(peers.begin(),peers.end(),id);
            if(p!=peers.end())routes[p-peers.begin()]=id;
            else added.push_back(id);
        }
        unsigned localCount=0;
        for(auto& peer:local)if(peer.linked)++localCount;
        for(auto id:added)for(unsigned i=0;i<d.info->MaxMembers-1;i++)
            if(!routes[i] && !local[i].linked){routes[i]=id;break;}
        if(takingOver){
            // Publish the confirmed role and routes together. A slow or failed
            // directory write must never keep the new host reconnecting to P1.
            std::lock_guard lock(mutex);
            if(epoch!=generation || removed)return;
            hostSlot.acquire();
            session={Task::Host,clean(d.get("title")),task.hidden,d.number("skill",coop::AgainstAllOdds),
                     d.info->MaxMembers,next.room};
            task=session;advertisedSkill=session.skill;
            level=d.number("mission",7);lives=d.number("lives",99);fire=d.number("fire",1)!=0;silver=d.number("silver",1)!=0;
            movement=d.number("movement",coop::MovementMask);
            peers=routes;pendingOwner={};assignedSeat=0;
            for(unsigned i=0;i<3;i++){channels[i]={};channels[i].peer=routes[i];}
            view=next;
            seat=changedSeat=1;
            dirty=true;
            return;
        }
        for(unsigned i=0;i<3;i++)if(routes[i])local[i].close();
        struct Mod{EOS_HLobbyModification h{};~Mod(){if(h)EOS_LobbyModification_Release(h);}} mod;
        auto put=[&](const char* k,std::string v,bool priv=false){
            if(d.get(k)==v)return;
            if(!mod.h){
                EOS_Lobby_UpdateLobbyModificationOptions opt{EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST,me,current.c_str()};
                check(EOS_Lobby_UpdateLobbyModification(lobby,&opt,&mod.h));
            }
            EOS_Lobby_AttributeData a{EOS_LOBBY_ATTRIBUTEDATA_API_LATEST,k};
            a.ValueType=EOS_EAttributeType::EOS_AT_STRING;a.Value.AsUtf8=v.c_str();
            EOS_LobbyModification_AddAttributeOptions add{EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST,&a,
                priv?EOS_ELobbyAttributeVisibility::EOS_LAT_PRIVATE:EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC};
            check(EOS_LobbyModification_AddAttribute(mod.h,&add));
        };
        unsigned m,r,p,rules,skill;bool ff,sw;
        {std::lock_guard lock(mutex);m=level;r=lives;p=latency;ff=fire;sw=silver;rules=movement;skill=advertisedSkill;}
        put("build",BLACK_COOP_BUILD);
        put("localPlayers",std::to_string(localCount));
        put("title",session.arg);put("room",std::to_string(next.room));put("skill",std::to_string(skill));
        put("mission",std::to_string(m));put("lives",std::to_string(r));put("ping",std::to_string(p));put("fire",ff?"1":"0");
        put("silver",sw?"1":"0");
        put("movement",std::to_string(rules));
        for(unsigned i=0;i<3;i++)put(("seat"+std::to_string(i+2)).c_str(),routes[i]?user(routes[i]):"-",true);
        if(mod.h){
            EOS_Lobby_UpdateLobbyOptions opts{EOS_LOBBY_UPDATELOBBY_API_LATEST,mod.h};
            Result done;
            assigning=true;
            EOS_Lobby_UpdateLobby(lobby,&opts,&done,Result::complete);
            auto result=wait(done);
            assigning=false;
            check(result);
        }
        ID target{};
        {
            std::lock_guard lock(mutex);
            if(epoch!=generation)return;
            target=promote;
        }
        if(target){
            bool ok=false;
            if(std::find(routes.begin(),routes.end(),target)!=routes.end()){
                EOS_Lobby_PromoteMemberOptions opt{EOS_LOBBY_PROMOTEMEMBER_API_LATEST,current.c_str(),me,target};
                Result done;
                EOS_Lobby_PromoteMember(lobby,&opt,&done,Result::complete);
                ok=wait(done)==R::EOS_Success;
            }
            std::lock_guard lock(mutex);
            if(epoch!=generation)return;
            promote={};promotionError=!ok;
            if(ok){dirty=true;return;}
        }
    }else{
        next.room=d.number("room",999999999);
        if(!owner || next.room<100000000 || owner==me)throw R::EOS_NotFound;
        auto local=user(me);
        for(unsigned i=0;i<3;i++)seatUsers[i]=d.get(("seat"+std::to_string(i+2)).c_str());
        for(unsigned i=0;i<d.info->MaxMembers-1;i++)
            if(!local.empty() && d.get(("seat"+std::to_string(i+2)).c_str())==local){
                next.seat=i+2;routes[i]=owner;break;
            }
        if(pendingOwner!=owner){pendingOwner=owner;assignedSeat=0;nextRequest={};}
        if(!next.seat && assignedSeat>=2 && assignedSeat<=d.info->MaxMembers){
            next.seat=assignedSeat;routes[assignedSeat-2]=owner;
        }
        if(next.seat)assignedSeat=next.seat;
        else if(Clock::now()>=nextRequest){
            slotPacket(owner,0);
            nextRequest=Clock::now()+1s;
        }
        next.busy=!next.seat;
        if(next.busy)next.message="WAITING FOR SLOT";
    }
    std::lock_guard lock(mutex);
    if(generation!=epoch)return;
    if(session.kind==Task::Join && seat>=1 && next.seat &&
             (seat==1 || seat!=next.seat || peers[seat-2]!=owner)){
        // Keep the existing lobby, but reset the game's link sequences.
        seat=changedSeat=next.seat;
    }
    if(session.kind==Task::Join){
        fire=d.number("fire",1)!=0;silver=d.number("silver",1)!=0;
        movement=d.number("movement",coop::MovementMask);task.arg=clean(d.get("title")); task.hidden=d.info->PermissionLevel!=EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
    }
    for(unsigned i=0;i<3;i++)if(routes[i]!=peers[i]){
        channels[i]={};channels[i].peer=routes[i];
    }
    peers=routes;view=next;
}
void Service::pump(){
    EOS_Platform_Tick(platform);
    if(leaving)return;
    {
        std::lock_guard lock(mutex);
        if(epoch!=generation)return;
        for(unsigned i=0;i<3;i++){
            auto& link=local[i];
            auto& c=channels[i];
            if(!link.linked && !assigning && session.kind==Task::Host && view.seat==1 && !current.empty() &&
               i+1<session.seats && !peers[i] && link.listen(current,i,session.room)){
                c={};c.local=true;
            }
            if(link.linked && !link.exchange(c)){
                link.close();c={};
                if(localGuest){c.local=true;view.message="HOST DISCONNECTED";}
            }
        }
        if(session.kind==Task::Host && !session.hidden && view.seat==1 && current.size()==11 &&
           Clock::now()>=advertise && !assigning){
            DesktopRoom::Record record{};
            record.time=GetTickCount64();
            std::memcpy(record.id,current.data(),11);
            std::memcpy(record.name,session.arg.data(),std::min<size_t>(12,session.arg.size()));
            record.limit=session.seats;record.count=1;
            for(auto& channel:channels)if(channel.peer || channel.local)++record.count;
            record.map=level;record.skill=advertisedSkill;record.lives=lives;
            record.build=coopbuild::id;record.rules=unsigned(fire)|(unsigned(silver)<<1)|(movement<<2);record.ping=std::min(latency,9999u);
            desktop.publish(record);
            advertise=Clock::now()+250ms;
        }
    }
    for(unsigned i=0;i<3;i++)if(peers[i]){
        std::deque<std::string> packets;
        bool retry=false,dial=false;
        {
            std::lock_guard lock(mutex);
            if(epoch!=generation)return;
            auto& c=channels[i];
            packets.swap(c.tx);
            // Only the guest redials. A long loading stall can leave a live
            // lobby with a silent P2P route. Keep the same lobby and seat.
            if(session.kind==Task::Join && !packets.empty()){
                auto now=Clock::now();
                if(c.retryAt==Clock::time_point{})c.retryAt=now+10s;
                if(now>=c.retryAt && now-c.seen>=10s){
                    retry=true;c.retryAt=now+15s;
                }
            }
            // Let one packet initiate a route. Never queue a stream of
            // obsolete world snapshots inside EOS while it is connecting.
            auto now=Clock::now();
            if(!packets.empty() && (retry || (now-c.seen>=2s && now>=c.nextDial))){
                dial=true;c.nextDial=now+1s;
            }
        }
        if(retry){
            EOS_P2P_CloseConnectionOptions close{EOS_P2P_CLOSECONNECTION_API_LATEST,me,peers[i],&socket};
            EOS_P2P_CloseConnection(p2p,&close);
        }
        for(auto& data:packets){
            EOS_P2P_SendPacketOptions o{EOS_P2P_SENDPACKET_API_LATEST,me,peers[i],&socket,0,
                uint32_t(data.size()),data.data(),dial?EOS_TRUE:EOS_FALSE,EOS_EPacketReliability::EOS_PR_UnreliableUnordered};
            EOS_P2P_SendPacket(p2p,&o);
            dial=false;
        }
    }
    if(!me || !p2p)return;
    for(unsigned j=0;j<512;j++){
        char data[EOS_P2P_MAX_PACKET_SIZE];uint32_t size=0;uint8_t channel=0;
        EOS_P2P_SocketId src{};ID from{};
        EOS_P2P_ReceivePacketOptions o{EOS_P2P_RECEIVEPACKET_API_LATEST,me,sizeof(data),nullptr};
        if(EOS_P2P_ReceivePacket(p2p,&o,&from,&src,&channel,data,&size)!=ok)break;
        if(!size || std::strncmp(src.SocketName,socket.SocketName,sizeof(src.SocketName)))continue;
        std::lock_guard lock(mutex);
        if(epoch!=generation)return;
        if(channel==1){receiveSlot(from,data,size);continue;}
        if(channel)continue;
        for(auto& c:channels)if(c.peer && c.peer==from){
            c.seen=Clock::now();
            enqueue(c.rx,data,size);
        }
    }
}
void Service::leave(){
    ID successor{};
    {
        std::lock_guard lock(mutex);
        successor=exitOwner;exitOwner={};
    }
    leaving=true;
    if(successor && !current.empty() && session.kind==Task::Host && !membershipLost &&
       std::find(peers.begin(),peers.end(),successor)!=peers.end()){
        // A normal two-player Quit is a handoff, just like /host. Wait on
        // the SDK worker only. LeaveLobby still runs if promotion fails.
        EOS_Lobby_PromoteMemberOptions opt{EOS_LOBBY_PROMOTEMEMBER_API_LATEST,current.c_str(),me,successor};
        Result done;
        EOS_Lobby_PromoteMember(lobby,&opt,&done,Result::complete);
        wait(done);
    }
    pendingOwner={};assignedSeat=0;dirty=false;seatUsers={};
    desktop.close();advertise={};
    for(auto& link:local)link.close();
    localGuest=false;
    peers={};
    if(!current.empty()){
        EOS_P2P_CloseConnectionsOptions close{EOS_P2P_CLOSECONNECTIONS_API_LATEST,me,&socket};
        EOS_P2P_CloseConnections(p2p,&close);
        Result r;
        // Leave automatic EOS migration enabled as the fallback.
        EOS_Lobby_LeaveLobbyOptions opt{EOS_LOBBY_LEAVELOBBY_API_LATEST,me,current.c_str()};
        EOS_Lobby_LeaveLobby(lobby,&opt,&r,Result::complete);
        wait(r);
        current.clear();
    }
    leaving=false;membershipLost=false;announcedOwner={};
    hostSlot.release();
}
void Service::run(std::stop_token stop){
    EOS_InitializeOptions init{};init.ApiVersion=EOS_INITIALIZE_API_LATEST;
    init.ProductName="BLCKONLINE";init.ProductVersion="1.0";
    auto initialized=EOS_Initialize(&init);
    auto next=Clock::now(),deadline=next;
    Task job;
    unsigned failures=0;
    while(!stop.stop_requested()){
        bool changed=false;
        {
            std::lock_guard lock(mutex);
            if(epoch!=generation){changed=true;job=task;epoch=generation;}
        }
        try{
            if(changed){
                leave();
                failures=0;
                next=Clock::now();
            }
            // Public lobbies can be indexed after the first search, or before
            // the host has published its room attributes. Poll only while browsing.
            if(job.kind!=Task::Idle && (changed || (job.kind==Task::Browse && Clock::now()>=next))){
                check(initialized);
                if(job.kind==Task::Host){
                    auto now=Clock::now();
                    if(now<nextCreate || !hostSlot.acquire()){
                        std::lock_guard lock(mutex);
                        if(epoch==generation){
                            view.busy=false;
                            view.message=now<nextCreate?"WAIT "+std::to_string(
                                std::chrono::ceil<std::chrono::seconds>(nextCreate-now).count())+" SEC":hosting::full;
                        }
                        continue;
                    }
                    nextCreate=now+10s;
                }
                login();
                {
                    std::lock_guard lock(mutex);
                    if(epoch!=generation)continue;
                }
                enter(job);
                failures=0;
                next=Clock::now();
                if(job.kind==Task::Browse)next+=4s;
                deadline=next+30s;
            }
            if(platform)pump();
            if(!current.empty() && (dirty || Clock::now()>=next)){
                dirty=false;
                login();refresh();
                std::lock_guard lock(mutex);
                if(epoch==generation && view.busy && Clock::now()>deadline)throw R::EOS_TimedOut;
                next=Clock::now()+1s;
            }
        }catch(R e){
            bool playing;
            {
                std::lock_guard lock(mutex);
                playing=epoch==generation && seat;
                if(job.kind==Task::Host && e==R::EOS_TooManyRequests)nextCreate=Clock::now()+60s;
                if(epoch==generation){
                    view.busy=false;
                    view.message=e==R::EOS_TooManyRequests?"EOS RATE LIMITED":e==R::EOS_IncompatibleVersion?coopbuild::warning:e==R::EOS_AlreadyConfigured?"SAME EPIC PLAYER":e==R::EOS_NotFound?"ROOM NOT FOUND":e==R::EOS_TimedOut?"HOST TIMEOUT":
                        e==R::EOS_AccessDenied?"ACCESS DENIED":e==R::EOS_LimitExceeded?"GAME FULL":"EOS UNAVAILABLE";
                }
            }
            if(!playing)leave();
            if(job.kind==Task::Browse && failures<3)++failures;
            next=Clock::now()+4s*(1u<<failures);
        }
        std::this_thread::sleep_for(current.empty() && !localGuest?20ms:4ms);
    }
    leave();
    if(platform){
        if(incoming!=EOS_INVALID_NOTIFICATIONID)EOS_P2P_RemoveNotifyPeerConnectionRequest(p2p,incoming);
        if(membersChanged!=EOS_INVALID_NOTIFICATIONID)EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(lobby,membersChanged);
        if(attributesChanged!=EOS_INVALID_NOTIFICATIONID)EOS_Lobby_RemoveNotifyLobbyUpdateReceived(lobby,attributesChanged);
        if(expiration!=EOS_INVALID_NOTIFICATIONID)EOS_Connect_RemoveNotifyAuthExpiration(connect,expiration);
        EOS_Platform_Release(platform);
    }
    if(initialized==ok)EOS_Shutdown();
}
} // namespace
void runtimeFailed(){service.runtimeMissing=true;}
Directory directory(){
    std::lock_guard lock(service.mutex);
    auto result=service.view;
    if(service.task.kind!=Task::Browse)return result;
    auto now=Clock::now();
    if(now>=service.scan){
        DesktopRoom::read(service.nearby);
        service.scan=now+250ms;
    }
    if(service.nearby.empty())return result;
    auto& rows=result.rows;
    for(auto& item:service.nearby){
        std::erase_if(rows,[&](const Listing& row){return row.id==item.id;});
        if(item.count<item.capacity)rows.insert(rows.begin(),item);
    }
    if(rows.size()>99)rows.resize(99);
    std::sort(rows.begin(),rows.end(),[](auto& a,auto& b){return a.name==b.name?a.id<b.id:a.name<b.name;});
    if(!rows.empty())result.message="SELECT A GAME";
    return result;
}
bool configured(){return directory().seat!=0;}
void browse(){std::lock_guard lock(service.mutex);service.submit({Task::Browse});}
void publish(std::string name,bool hidden,unsigned map,unsigned skill,unsigned seats){
    std::lock_guard lock(service.mutex);
    if(service.task.kind==Task::Host && (service.view.busy || service.view.seat))return;
    service.submit({Task::Host,clean(name),hidden,skill,seats,roomKey()},map);
}
void joinRoom(std::string id,bool byCode){
    std::lock_guard lock(service.mutex);
    service.submit({Task::Join,byCode?"BLCK1"+id:id});
}
void cancelRoom(){std::lock_guard lock(service.mutex);service.submit({});}
void stop(){
    std::lock_guard lock(service.mutex);
    if(service.task.kind==Task::Idle)return;
    service.exitOwner=service.soleGuest();
    service.submit({});
}
void start(bool host,unsigned seat){std::lock_guard lock(service.mutex);service.seat=host?1:seat;}
bool active(){std::lock_guard lock(service.mutex);return service.seat!=0;}
unsigned memberMask(){
    std::lock_guard lock(service.mutex);
    unsigned mask=0;
    for(unsigned i=0;i<3;i++)if(service.channels[i].peer || service.channels[i].local)mask|=1u<<i;
    return mask;
}
bool promoteSeat(unsigned seat){
    std::lock_guard lock(service.mutex);
    if(service.seat!=1 || service.promote || seat<2 || seat>4)return false;
    for(auto& c:service.channels)if(c.local)return false;
    service.promote=service.channels[seat-2].peer;
    return service.promote!=nullptr;
}
bool promotionFailed(){
    std::lock_guard lock(service.mutex);
    bool failed=service.promotionError;
    service.promotionError=false;
    return failed;
}
void banSeat(unsigned seat){
    std::lock_guard lock(service.mutex);
    if(service.seat!=1 || seat<2 || seat>4)return;
    // Same-PC guests share our identity and use a pipe instead.
    auto id=service.channels[seat-2].peer;
    if(!id)return;
    auto& list=service.banned;
    if(std::find(list.begin(),list.end(),id)==list.end())list.push_back(id);
    service.nextKick={};
}
bool kicked(){
    std::lock_guard lock(service.mutex);
    return service.removed;
}
unsigned takeOwnerChange(){
    std::lock_guard lock(service.mutex);
    auto result=service.changedSeat;
    service.changedSeat=0;
    return result;
}
void updateLobby(unsigned m,unsigned lives,bool fire,bool silver,unsigned movement,unsigned skill){
    std::lock_guard lock(service.mutex);
    service.level=m;service.lives=lives;service.fire=fire;service.silver=silver;service.movement=movement;service.advertisedSkill=skill;
}
void updatePing(unsigned ping){std::lock_guard lock(service.mutex);service.latency=ping;}
std::string status(){
    std::lock_guard lock(service.mutex);
    if(!service.seat)return {};
    return service.view.code.empty()?"CONNECTING":"CODE "+service.view.code;
}
std::string connection(){
    std::lock_guard lock(service.mutex);
    if(!service.seat)return {};
    for(auto& c:service.channels)if((c.peer || c.local) && Clock::now()-c.seen<3s)return "CONNECTED";
    return "CONNECTING";
}
void send(unsigned seat,const void* data,unsigned size){
    if(seat<2 || seat>4 || !size || size>1170)return;
    std::lock_guard lock(service.mutex);
    if(service.changedSeat)return;
    auto& c=service.channels[seat-2];
    if(c.peer || c.local)enqueue(c.tx,static_cast<const char*>(data),size);
}
int receive(unsigned seat,void* data,unsigned size){
    if(seat<2 || seat>4)return -1;
    std::lock_guard lock(service.mutex);
    if(service.changedSeat)return -1;
    auto& q=service.channels[seat-2].rx;
    if(q.empty())return -1;
    int n=q.front().size()<=size?int(q.front().size()):-1;
    if(n>0)std::memcpy(data,q.front().data(),n);
    q.pop_front();
    return n;
}
}

#else
namespace online {
void runtimeFailed(){}
bool active(){return false;}
unsigned memberMask(){return 0;}
Directory directory(){Directory d;d.message="EOS NOT CONFIGURED";return d;}
void browse(){}
void publish(std::string,bool,unsigned,unsigned,unsigned){}
void joinRoom(std::string,bool){}
void cancelRoom(){}
void stop(){}
void updateLobby(unsigned,unsigned,bool,bool,unsigned,unsigned){}
std::string status(){return {};}
std::string connection(){return {};}
}
#endif
