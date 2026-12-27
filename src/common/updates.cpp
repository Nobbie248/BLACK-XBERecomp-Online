#include "updates.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>
#include <cstring>

namespace updates {
namespace {
constexpr unsigned version = 5;
using Bytes = std::vector<unsigned char>;
using Handle = std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
namespace fs = std::filesystem;
enum State { Idle, Checking, Current, Available, Installing, Installed, Failed, Busy, NeedCompiler };
struct Result {
    State state = Failed;
    std::array<unsigned char,32> digest{};
};

Bytes fetch(const wchar_t* asset, size_t limit) {
    Handle session(WinHttpOpen(L"BLACK-Updater/1",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0),WinHttpCloseHandle);
    if(!session || !WinHttpSetTimeouts(session.get(),5000,8000,8000,15000)) return {};
    Handle host(WinHttpConnect(session.get(),L"github.com",443,0),WinHttpCloseHandle);
    if(!host) return {};
    std::wstring path=L"/Nobbie248/BLACK-XBERecomp-Online/releases/latest/download/";
    path+=asset;
    Handle request(WinHttpOpenRequest(host.get(),L"GET",path.c_str(),nullptr,nullptr,nullptr,
        WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH),WinHttpCloseHandle);
    if(!request || !WinHttpSendRequest(request.get(),nullptr,0,nullptr,0,0,0) ||
       !WinHttpReceiveResponse(request.get(),nullptr)) return {};
    DWORD status=0,size=sizeof(status);
    if(!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        nullptr,&status,&size,nullptr) || status!=200) return {};
    Bytes data;
    unsigned char block[32768];
    DWORD count;
    while(WinHttpReadData(request.get(),block,sizeof(block),&count)) {
        if(!count) return data;
        if(data.size()+count>limit) break;
        data.insert(data.end(),block,block+count);
    }
    return {};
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

Result install(Result release) {
    auto data=fetch(L"BLACK.exe",64*1024*1024);
    std::array<unsigned char,32> hash{};
    if(data.empty() || BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),
        ULONG(data.size()),hash.data(),32) || hash!=release.digest) return {};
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
}

const char* label(bool confirm) {
    static Result result{Idle};
    static std::future<Result> job;
    static ULONGLONG until=0;
    if(job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {result=job.get();} catch(...) {result={};}
        until=GetTickCount64()+6000;
        confirm=false;
    }
    if(!job.valid() && result.state!=Installed) {
        if(result.state!=Available && GetTickCount64()>until) result={Idle};
        if(confirm) {
            bool update=result.state==Available;
            try {
                job=std::async(std::launch::async,[update,release=result]{
                    return update?install(release):verify(fetch(L"update.bin",100));
                });
                result.state=update?Installing:Checking;
            } catch(...) {result={};until=GetTickCount64()+6000;}
        }
    }
    constexpr const char* labels[]={"CHECK FOR UPDATES","CHECKING...","UP TO DATE","INSTALL UPDATE",
        "INSTALLING...","RESTART GAME","UPDATE FAILED","INSTALL FAILED","RESTORE COMPILER"};
    return labels[result.state];
}
}
