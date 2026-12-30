#include "updates.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <array>
#include <atomic>
#include <mutex>
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>
#include <cstring>

namespace updates {
namespace {
constexpr unsigned version = 12;
using Bytes = std::vector<unsigned char>;
using Handle = std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
namespace fs = std::filesystem;
enum State { Idle, Checking, Current, Available, Installing, Installed, Failed, Busy, NeedCompiler };
struct Result {
    State state = Failed;
    std::array<unsigned char,32> digest{};
    unsigned exeSize=0;
};

// Signed release ZIPs start with two stored entries without extra fields.
// Read only their prefix, even if a redirect or proxy ignores Range.
constexpr size_t manifestOffset=30+10, exeHeader=manifestOffset+100, exeOffset=exeHeader+30+9;
constexpr auto latest=L"/Nobbie248/BLACK-XBERecomp-Online/releases/latest/download/BLACK.zip";
Bytes fetch(size_t limit,const wchar_t* path=latest,bool metadata=false) {
    Handle session(WinHttpOpen(L"BLACK-Updater/1",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0),WinHttpCloseHandle);
    if(!session || !WinHttpSetTimeouts(session.get(),5000,8000,8000,15000)) return {};
    Handle host(WinHttpConnect(session.get(),metadata?L"api.github.com":L"github.com",443,0),WinHttpCloseHandle);
    if(!host) return {};
    std::wstring headers=metadata?L"Accept: application/vnd.github.text+json\r\n":
        L"Range: bytes=0-"+std::to_wstring(limit-1)+L"\r\n";
    Handle request(WinHttpOpenRequest(host.get(),L"GET",path,nullptr,nullptr,nullptr,
        WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH),WinHttpCloseHandle);
    if(!request || !WinHttpSendRequest(request.get(),headers.c_str(),DWORD(headers.size()),nullptr,0,0,0) ||
       !WinHttpReceiveResponse(request.get(),nullptr)) return {};
    DWORD status=0,size=sizeof(status);
    if(!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        nullptr,&status,&size,nullptr) || (status!=200 && status!=206)) return {};
    Bytes data;
    unsigned char block[32768];
    DWORD count;
    while(data.size()<limit) {
        auto left=limit-data.size();
        if(!WinHttpReadData(request.get(),block,DWORD(left<sizeof(block)?left:sizeof(block)),&count))return {};
        if(!count) return metadata?data:Bytes{};
        data.insert(data.end(),block,block+count);
    }
    return metadata?Bytes{}:data;
}

// Signed little-endian release number and EXE SHA-256, then raw P-256 signature.
Result verify(Bytes data) {
    if(data.size()!=100) return {};
    static unsigned char publicKey[]={
        69,67,83,49,32,0,0,0,186,9,130,47,243,80,47,103,133,161,185,85,106,118,45,157,
        251,133,82,45,151,124,174,160,224,115,203,126,65,219,155,230,52,153,29,107,33,166,
        195,115,123,61,196,73,67,174,217,108,0,206,0,227,85,112,132,105,67,78,169,45,29,85,251,149};
    unsigned char hash[32];
    BCRYPT_KEY_HANDLE key{};
    if(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),36,hash,32) ||
       BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE,nullptr,BCRYPT_ECCPUBLIC_BLOB,
            &key,publicKey,sizeof(publicKey),0)) return {};
    auto status=BCryptVerifySignature(key,nullptr,hash,32,data.data()+36,64,0);
    BCryptDestroyKey(key);
    if(status) return {};
    unsigned next;
    std::memcpy(&next,data.data(),4);
    Result result{next>version?Available:Current};
    std::memcpy(result.digest.data(),data.data()+4,32);
    return result;
}

Result inspect(const Bytes& zip) {
    if(zip.size()<exeOffset)return {};
    auto word=[&](size_t pos){unsigned n;std::memcpy(&n,zip.data()+pos,4);return n;};
    auto stored=[&](size_t pos,const char* name,unsigned length){
        return word(pos)==0x04034b50 && word(pos+6)==0 && word(pos+18)==length &&
               word(pos+22)==length && word(pos+26)==std::strlen(name) &&
               !std::memcmp(zip.data()+pos+30,name,std::strlen(name));
    };
    unsigned size=word(exeHeader+18);
    if(!size || size>64*1024*1024 || !stored(0,"update.bin",100) ||
       !stored(exeHeader,"BLACK.exe",size))return {};
    auto release=verify(Bytes(zip.begin()+manifestOffset,zip.begin()+exeHeader));
    release.exeSize=size;
    return release;
}

Review readNotes(const Result& release) {
    // Only show notes for the signed build we offered, even if latest changed.
    // The API never supplies the installation URL or the expected hash.
    Review fallback{"","Release notes are unavailable. You can try again later.",true};
    auto data=fetch(256*1024,L"/repos/Nobbie248/BLACK-XBERecomp-Online/releases/latest",true);
    auto json=nlohmann::json::parse(data,nullptr,false);
    if(!json.is_object() || !json.contains("tag_name") || !json["tag_name"].is_string()) return fallback;
    auto tag=json["tag_name"].get<std::string>();
    if(tag.empty() || tag.size()>40 || tag.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ._-")!=std::string::npos)
        return fallback;
    auto path=L"/Nobbie248/BLACK-XBERecomp-Online/releases/download/"+std::wstring(tag.begin(),tag.end())+L"/BLACK.zip";
    auto tagged=inspect(fetch(exeOffset,path.c_str()));
    if(tagged.state!=Available || tagged.digest!=release.digest || tagged.exeSize!=release.exeSize) return fallback;
    for(auto field:{"body_text","body"}) {
        if(!json.contains(field) || !json[field].is_string()) continue;
        auto notes=json[field].get<std::string>();
        if(notes.find_first_not_of(" \r\n\t")!=std::string::npos) return {tag,notes,true};
    }
    return {tag,"No release notes were published for this update.",true};
}

bool unpack(const Bytes& zip,const Result& release,Bytes& data) {
    auto current=inspect(zip);
    if(current.state!=Available || current.digest!=release.digest ||
       current.exeSize!=release.exeSize || zip.size()!=exeOffset+current.exeSize)return false;
    data.assign(zip.begin()+exeOffset,zip.end());
    std::array<unsigned char,32> hash{};
    return !BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),
        ULONG(data.size()),hash.data(),32) && hash==release.digest;
}

Result install(Result release) {
    Bytes data;
    if(!unpack(fetch(exeOffset+release.exeSize),release,data))return {};
    wchar_t path[32768];
    auto length=GetModuleFileNameW(nullptr,path,32768);
    if(!length || length>=32768) return {};
    fs::path exe(path), temp=exe, previous=exe;
    // The trusted DLL receipt is tied to the executable hash. A new EXE
    // must be able to rebuild the local game code on its first launch.
    for(auto tool: {L"clang.exe",L"lld-link.exe",L"xbe_recomp.exe"})
        if(!fs::is_regular_file(exe.parent_path()/L"compiler"/tool)) return {NeedCompiler};
    temp+=L".update";
    previous+=L".previous";
    auto file=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE) return {Busy};
    DWORD written=0;
    bool ok=WriteFile(file,data.data(),DWORD(data.size()),&written,nullptr) &&
        written==data.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if(ok && MoveFileExW(exe.c_str(),previous.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        if(MoveFileW(temp.c_str(),exe.c_str())) return {Installed};
        MoveFileW(previous.c_str(),exe.c_str());
    }
    DeleteFileW(temp.c_str());
    return {Busy};
}

// The Flash menu owns the jobs. The renderer and window procedure only
// read the review or return the player's choice.
std::atomic<bool> reviewOpen=false;
std::mutex reviewLock;
Review review;
bool installRequested=false;
}

bool reviewing() { return reviewOpen.load(); }

Review details() {
    std::lock_guard lock(reviewLock);
    return review;
}

void closeReview(bool download) {
    std::lock_guard lock(reviewLock);
    if(reviewOpen.exchange(false)) installRequested=download && review.ready;
}

const char* label(bool confirm) {
    static Result result{Idle};
    static std::future<Result> job;
    static std::future<Review> notes;
    static ULONGLONG until=0;
    static bool first=true, silent=false;
    using namespace std::chrono_literals;
    if(job.valid() && job.wait_for(0s)==std::future_status::ready) {
        try {result=job.get();} catch(...) {result={};}
        if(silent && result.state!=Available) result={Idle};
        silent=false;
        until=GetTickCount64()+6000;
        confirm=false;
    }
    if(notes.valid() && notes.wait_for(0s)==std::future_status::ready) {
        std::lock_guard lock(reviewLock);
        try {review=notes.get();} catch(...) {review={"","Release notes are unavailable.",true};}
    }
    if(job.valid() && confirm) silent=false;
    if(!job.valid() && result.state!=Installed && !reviewing()) {
        if(result.state!=Available && GetTickCount64()>until) result={Idle};
        bool update=false;
        if(result.state==Available) {
            std::lock_guard lock(reviewLock);
            update=installRequested;
            installRequested=false;
            if(update) review={};
            if(!update && confirm) {
                if(!notes.valid() && review.tag.empty()) {
                    review={};
                    try {notes=std::async(std::launch::async,readNotes,result);}
                    catch(...) {review={"","Release notes are unavailable.",true};}
                }
                reviewOpen=true;
            }
        }
        if(first || update || (confirm && result.state!=Available)) {
            silent=first && !confirm;
            first=false;
            try {
                job=std::async(std::launch::async,[update,release=result]{
                    return update?install(release):inspect(fetch(exeOffset));
                });
                result.state=update?Installing:Checking;
            } catch(...) {result={};silent=false;until=GetTickCount64()+6000;}
        }
    }
    constexpr const char* labels[]={"CHECK FOR UPDATES","CHECKING...","UP TO DATE","NEW UPDATE AVAILABLE",
        "INSTALLING...","RESTART GAME","UPDATE FAILED","INSTALL FAILED","RESTORE COMPILER"};
    return labels[silent?Idle:result.state];
}
}
