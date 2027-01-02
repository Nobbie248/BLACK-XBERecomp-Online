// The title menu's own buttons. LOAD MISSION opens the mission select, as continue mission did before it loaded the
// last save (checkpoints.cpp); options and the profile move down a row. QUIT, as the SCDA recomp has, opens the game's
// ConfirmWarning page with its unused "are you sure you want to quit?" text. Yes closes the window, No goes back.
// Back on the title menu, which did nothing on the console, opens the same page. The page is the pause menu's and
// plays PAudio's sound ids, which the front end's FEAudio bank holds other sounds under, so they are mapped.
#include <cstring>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include "game/coop.h"
#include "game/versus.h"
#include "common/online.h"
#include "common/updates.h"
#include <iterator>
#include <algorithm>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "common/menu.h"
#include "common/coop_name.h"
#include "common/mouse_keyboard.h"

#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/menu_effects.h"
#include "xdk/hle.h"

#include "../common/coop_build.h"
namespace game { void SetOddsHealth(bool); bool CoopRow(X86Context&,unsigned,uint32_t,const char*); bool CoopLabel(X86Context&, uint32_t); }
bool MenuPointerSeeking();
using namespace kernel;
using namespace layout;
using flash::Member;

namespace {

// ConfirmWarning's title and message, text bindings as SetupConfirmWarning (0x11A660) fills them
constexpr uint32_t kConfirmTitle = 0x2EC600;
constexpr uint32_t kConfirmMessage = 0x2EC8F8;
constexpr uint32_t kSetBindingText = 0x11A4A0;  // eax binding, ebx UTF-8 text
constexpr uint32_t kStrings = 0x2D45D8;
constexpr uint32_t kLookup = 0x1F3A80;   // thiscall strings (string id): UTF-8 text, 0 before they load
constexpr uint32_t kQuitId = 0x4A8272D7;         // FE_QUIT
constexpr uint32_t kQuitQuestionId = 0x50756353;  // "are you sure you want to quit?"

constexpr char kConfirmPage[] = "ConfirmWarning";
constexpr float kPitch = 25.0f;  // between the stock buttons

// buttons under the stock ones: their clips, the flashes on them and the first one's depth, the others' over it
constexpr char kVersus[] = "VersusButton";
constexpr char kCoop[] = "CoopButton";
constexpr char kButtonName[] = "QuitButton";
// The title without Continue skips the first entry.
constexpr const char* kAdded[] = {"RC_Profile", kCoop, kVersus, "UpdateButton", kButtonName};
constexpr const char* kFlashes[] = {"RC_Flash0", "RC_Flash1", "RC_Flash2", "RC_Flash3", "RC_Flash4"};
constexpr int kMostAdded = int(std::size(kAdded));
constexpr int kButtonDepth = 100;
constexpr int kFlashDepth = kButtonDepth + kMostAdded;

struct Entry {
    const char* text;
    const char* page;  // the page it opens
};
constexpr Entry kQuit = {"$FE_QUIT", kConfirmPage};
constexpr Entry kNone = {};

// a stock button that takes another's place in the list
struct Renamed {
    const char* button;
    const char* clip;
    Entry entry;
};

struct TitleMenu {
    const char* page;
    const char* last_clip;  // in Main.TextAnim, ours goes under it
    const char* first;      // the ring's first and last button objects
    const char* last;
    int flash;    // the last button's flash in Main.TextAnim, its depth and the frame it plays from
    int flash_frame;
    int added;  // how many go under the last
    Entry add[kMostAdded];
    int renamed;
    Renamed rename[2];
};
// as the game loads them (0x1F8BF2, 0x1F8C04); longest name first, they are compared by prefix
constexpr TitleMenu kTitleMenus[] = {
    {"blacktitlemenu2", "options_text", "startButton", "optionsButton", 7, 46, 4, {kNone, kNone, kNone, kQuit}, 0, {}},
    {"blacktitlemenu", "operatorprofile_text", "continueButton", "profileButton", 11, 49,
     5, {{"$FE_OPERATORPROFILE", "OperatorProfile"}, kNone, kNone, kNone, kQuit},
     2, {{"optionsButton", "options_text", {"$RC_LOADMISSION", "MissionModeSelect"}},
         {"profileButton", "operatorprofile_text", {"$FE_OPTIONS", "OptionsMenuXbox"}}}},
};

// FEAudio's id for each PAudio id, by the clip that plays it: Select, Open, Error, Change, Close, Back
constexpr uint32_t kFrontEndSound[] = {8, 6, 7, 10, 5, 4};
constexpr uint32_t kSoundArg = 4;  // the Flash sound callback's id, cdecl

const TitleMenu* g_return = &kTitleMenus[1];  // the title menu No goes back to
// A profile's Continue now resumes a solo checkpoint. Take the squad to the
// native map screen through Load Mission, or Start on the no-profile page.
const char* SquadStartButton(const TitleMenu& title) {
    return title.renamed ? "optionsButton" : title.first;
}

bool g_confirm_ready = false;  // the page's No and back lead there
bool restartQuestion = false;
bool quitMission = false;
bool g_quitting = false;
bool g_reported = false;  // a failure is logged once

// page names differ in case between the game and the scripts
bool HasPrefix(const char* text, const char* prefix) { return _strnicmp(text, prefix, std::strlen(prefix)) == 0; }

const TitleMenu* FindTitleMenu(const char* page) {
    for (const TitleMenu& menu : kTitleMenus)
        if (HasPrefix(page, menu.page)) return &menu;
    return nullptr;
}

bool InFrontEnd() {
    uint32_t game = R32(kGame);
    return game && R32(game + kGameState) == game + kFrontEnd;
}

void SetConfirmText(X86Context& ctx, uint32_t binding, uint32_t id) {
    ctx.ecx = R32(kStrings);
    uint32_t text = CallGuest(ctx, kLookup, {id});
    ctx.eax = binding;
    ctx.ebx = text;
    CallGuest(ctx, kSetBindingText, {});
}

// a stopped copy of the last stock button
uint32_t CopyButton(X86Context& ctx, const TitleMenu& title, uint32_t holder, int row) {
    constexpr const char* rows[]={"CoHost","CoJoin","CoSetup","CoBack","CoName","CoStatus","CoPlayer","CoLives",
        "CoRow06","CoRow07","CoRow08","CoRow09","CoRow10","CoRow11","CoRow12","CoRow13","CoRow14","CoRow15","CoDetails","CoTitle","CoBuild"};
    std::string path = std::string("_level4.Main.TextAnim.") + title.last_clip;
    return flash::Copy(ctx, holder, path.c_str(), rows[row], kFlashDepth + kMostAdded + row);
}

// the button and its text lead to the entry's page
bool SetEntry(X86Context& ctx, uint32_t button, uint32_t clip, const Entry& entry) {
    uint32_t field = flash::FindField(clip, nullptr);
    if (!button || !field || !flash::Set(ctx, field, "variable", flash::String(ctx, entry.text))) return false;
    return flash::Set(ctx, button, "actionSelectPage", flash::String(ctx, entry.page));
}

// it keeps its place under the last stock button, which the page fades in
void Follow(uint32_t button, uint32_t lead, int row = 0) {
    G<float>(button + flash::kClipX) = G<float>(lead + flash::kClipX);
    G<float>(button + flash::kClipY) = G<float>(lead + flash::kClipY) + kPitch * float(row + 1);
    std::memcpy(HostPtr(button + flash::kClipColours), HostPtr(lead + flash::kClipColours), flash::kColoursSize);
}

// the step that failed, null once the buttons are in; back asks the quit question too
const char* AddButtons(X86Context& ctx, const TitleMenu& title, uint32_t root, uint32_t holder, uint32_t lead) {
    uint32_t first = Member(ctx, root, title.first);
    uint32_t above = Member(ctx, root, title.last);
    uint32_t menu = Member(ctx, root, "MyMenu");
    if (!first || !above || !menu) return "find";
    std::string from = std::string("_level4.Main.TextAnim.") + title.last_clip;
    uint32_t buttons[kMostAdded] = {};
    for (int i = 0; i < title.added; i++) {
        buttons[i] = flash::Copy(ctx, holder, from.c_str(), kAdded[kMostAdded - title.added + i], kButtonDepth + i);
        if (!buttons[i]) return "copy";
        if (title.add[i].page) {
            if (!SetEntry(ctx, buttons[i], buttons[i], title.add[i])) return "entry";
        } else if (kAdded[kMostAdded - title.added + i] == kCoop) {
            if (!game::CoopLabel(ctx, buttons[i])) return "co-op label";
        } else if (kAdded[kMostAdded - title.added + i] == kVersus) {
            if (!game::CoopRow(ctx,22,buttons[i],"VERSUS")) return "versus label";
        } else if (!game::CoopRow(ctx, 21, buttons[i], updates::label(false))) return "update label";
        Follow(buttons[i], lead, i);
    }
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (int i = 0; i < title.added; i++) {
        if (!flash::Button(ctx, buttons[i], first)) return "button";
        flash::Link(ctx, above, buttons[i]);
        above = buttons[i];
    }
    flash::Link(ctx, above, first);
    for (int i = 0; i < title.renamed; i++) {
        const Renamed& r = title.rename[i];
        if (!SetEntry(ctx, Member(ctx, root, r.button), Member(ctx, holder, r.clip), r.entry)) return "rename";
    }
    return flash::Set(ctx, menu, "mstrPageBack", flash::String(ctx, kConfirmPage)) ? nullptr : "back";
}

// each shows and flashes after the one above it, and the lines around the buttons take them in
void PlayEffects(X86Context& ctx, const char* page, const TitleMenu& title, uint32_t holder) {
    for (int i = 0; i < title.added; i++) {
        uint32_t button = Member(ctx, holder, kAdded[kMostAdded - title.added + i]);
        if (!button) return;
        float y = G<float>(button + flash::kClipY);
        effects::SetPath({page, y + effects::kLinesDrop});
        int late = flash::Frame(holder) - title.flash_frame - effects::kFlashStep * (i + 1);
        if (late < 0) G<float>(button + flash::kClipColours) = 0.0f;
        if (late < 0 || late >= effects::kFlashWindow || Member(ctx, holder, kFlashes[i])) continue;
        effects::CopyFlash(ctx, holder, flash::ChildAt(holder, title.flash), kFlashes[i], kFlashDepth + i, y);
    }
}

void ReportOnce(const char* page, const char* what) {
    if (g_reported) return;
    g_reported = true;
    LOGE("quit: %s, %s failed", page, what);
}

static constexpr int kCoopHeading=19;
static constexpr int kCoopBuild=kCoopHeading+1;
static uint32_t lobbyRows[kCoopBuild+1]{};
static bool previewRequested=std::getenv("BLACK_PREVIEW_SERVERS")!=nullptr;
static bool lobbyOpen=false;
static ULONGLONG headingStart=0;
static bool autoLobby=previewRequested || std::getenv("BLACK_OPEN_LOBBY")!=nullptr;
static uint32_t stock[12]{};
static int stockCount=0;
static ULONGLONG launchUntil=0,pressAt=0;
// The briefing uses campaign order (0..7), not the loader's map IDs.
static int briefing=-1;
static unsigned nativeResult=0;
static int previousSkill=-1;
static void ApplyHostDifficulty() {
    if(!coop::enabled() || !R32(kGame)) return;
    auto field=R32(kGame)+0x2014c;
    if(previousSkill<0) previousSkill=int(R32(field));
    W32(field,coop::nativeSkill(coop::difficulty()));
}
static int LobbyBriefing() {
    auto join=coop::pendingJoin();
    if(join.mission) for(int i=0;i<8;i++)
        if(coop::missionMaps[i]+1==join.mission) return i;
    return int(coop::missionChoice());
}
static void Visible(uint32_t clip,bool show) {
    auto flags=R32(clip+flash::kClipFlags);
    W32(clip+flash::kClipFlags,show?flags|flash::kClipShown:flags&~flash::kClipShown);
}
static bool MakeRows(X86Context& ctx,const TitleMenu& title,uint32_t holder,uint32_t root) {
    auto like=Member(ctx,root,title.first);
    stockCount=0;
    for(auto b=like;b && stockCount<12;b=Member(ctx,b,"buttonDown")) {
        auto clip=Member(ctx,b,"movieClip");
        if(flash::IsClip(clip)) stock[stockCount++]=clip;
        if(b==Member(ctx,root,title.last)) break;
    }
    for(int i=0;i<=kCoopBuild;i++) {
        auto row=CopyButton(ctx,title,holder,i);
        if(!row || !game::CoopRow(ctx,i,row,i==kCoopHeading?"CO-OP":i==kCoopBuild?"BUILD " BLACK_COOP_BUILD:" ") || ((i<5 || i==6 || (i>=8 && i<18)) && !flash::Button(ctx,row,like))) return false;
        lobbyRows[i]=row;
        Visible(row,false);
    }
    CallGuest(ctx,flash::kRunActions,{R32(flash::kPlayer)});
    for(int i=0;i<4;i++) flash::Link(ctx,lobbyRows[i],lobbyRows[(i+1)%4]);
    return true;
}
// Reuse the four animated title buttons and the stock focus/navigation ring.
struct NetworkSetup {
    unsigned cursor=0;

    bool key[256]{};
    bool pressed(int vk) {
        DWORD pid=0;
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        bool down=pid==GetCurrentProcessId() && GetAsyncKeyState(vk)<0;
        bool edge=down && !key[vk];
        key[vk]=down;
        return edge;
    }
    bool nameRow=false;
    void nameField(X86Context& ctx,uint32_t ui,unsigned action,int field,std::string* server=nullptr) {
        W32(ui+kMenuInput,0);
        using Edit=input::CoopNameEditor;
        // Keyboard entry is handled in the window. A/B can still close the
        // field, but the pad and menu arrows never type characters.
        if(action==kInputConfirm) input::coopName.act(Edit::Accept);
        if(action==kInputBack) input::coopName.act(Edit::Cancel);
        auto view=input::coopName.read();
        if(view.result==Edit::Saved) {
            if(server) *server=view.text;
            else coop::setName(view.text);
        }
        if(view.result==Edit::Editing)
            game::CoopRow(ctx,field,0,((server?"SERVER  ":"PLAYER  ")+view.text).c_str());
    }
};
static NetworkSetup setup;
static constexpr const char* skills[]={"EASY","NORMAL","HARD","BLACK OPS","AGAINST ALL ODDS"};
static_assert(std::size(skills)==coop::AgainstAllOdds+1);
static const char* missionNames[]={"VEBLENSK","TRENESKA","NASZRAN TOWN","FOUNDRY","ASYLUM","DOCKYARD","BRIDGE","GULAG"};
static std::string RespawnLabel(unsigned count) {
    if(count>99) return "RESPAWNS  --";
    return count?"RESPAWNS  "+std::to_string(count):"RESPAWNS  UNLIMITED";
}
struct ServerBrowser {
    enum Page {Root,Server,Games,Host,Code,Pending,Lan,LanGames,LanHost,LanDirect,LanInfo} page=Root;
    std::string address,selectedId;
    unsigned seats=4;
    bool hidden=false;
    std::string name,code,error;
    unsigned first=0;
    int linked=-1,edit=-1,lanFocus=0,serverFocus=0;
    bool preview=false;
    static constexpr int order[]={0,1,2,4,3,8,9,10,11,12,13,14,15,16,17};
    static constexpr int capacity=15;
    static constexpr int listRows=6,codeRow=listRows-1;
    bool footer=false;
    int listCount=0,selectedRow=-1;
    static online::Directory sampleRooms() {
        static const char* names[]={"ALPHA","BISHOP","BRAVO","CINDER","COBRA","DELTA","ECHO","FALCON",
            "GHOST","HUNTER","LAZ","NOMAD","RAVEN","SABRE","VIPER"};
        online::Directory d;
        for(unsigned i=0;i<15;i++) {
            unsigned count=1+(i+1)%3;
            d.rows.push_back({"",names[i],missionNames[(i+1)%8],count,i%3?i+1:0,i%2?0u:1u,
                              count>1?24+i*4:0u});
            d.rows.back().compatible=i%5!=0;
            d.rows.back().silver=i%2==0;
            d.rows.back().movement=(i+2)&coop::MovementMask;
        }
        return d;
    }
    // Scroll at the edge like Recomp Settings. Leave the end links to
    // Flash, so Up from the first server also reaches the code button.
    void scroll(X86Context& ctx,uint32_t ui,int count,int visible,int row,unsigned input) {
        listCount=count;
        // A pointer step targets a visible clip. Only wheel, key and pad
        // navigation should move the underlying server window.
        if(count<=visible || MenuPointerSeeking()) return;
        if(input==kInputDown && row==visible-1 && first<unsigned(count-visible)) ++first;
        else if(input==kInputUp && row==0 && first) --first;
        else {
            if(input==kInputDown && row==(footer?codeRow:visible-1)) first=0;
            if(input==kInputUp && row==(footer?codeRow:0)) first=unsigned(count-visible);
            return;
        }
        W32(ui+kMenuInput,0);
        ctx.eax=flash::Text("_level4.MyMenu");
        CallGuest(ctx,flash::kCall,{flash::Text("PlayChangeSound"),0,0});
    }
    void layout(X86Context& ctx,int count,bool withCode=false) {
        for(int i=0;i<capacity;i++) Visible(lobbyRows[order[i]],i<count || (withCode && i==codeRow));
        if(auto pad=std::getenv("BLACK_TEST_PAD")) {
            static int last=-1;
            if(last!=page || linked!=count) {
                last=page;
                if(auto f=std::fopen((std::string(pad)+".cloud").c_str(),"a")) {
                    fprintf(f,"page %d rows %d\n",int(page),count);fclose(f);
                }
            }
        }
        if(linked==count && footer==withCode) return;
        footer=withCode;
        int n=count+int(footer);
        auto button=[&](int i){return lobbyRows[order[i==count?codeRow:i]];};
        for(int i=0;i<n;i++) flash::Link(ctx,button(i),button((i+1)%n));
        linked=count;
    }
    void go(X86Context& ctx,Page next,int index=0) {
        page=next;selectedId.clear();selectedRow=-1;listCount=0;first=0;edit=-1;input::coopName.reset();error.clear();
        flash::Focus(ctx,lobbyRows[order[index]]);
    }
    bool draw(X86Context& ctx,uint32_t ui,uint32_t focus,unsigned input) {
        int row=-1;
        for(int i=0;i<capacity;i++) if(focus==lobbyRows[order[i]]) row=i;
        auto show=[&](int i,const std::string& label){game::CoopRow(ctx,order[i],0,label.c_str());};
        auto note=[&](const std::string& label){
            Follow(lobbyRows[5],lobbyRows[order[linked-1]]);
            G<float>(lobbyRows[5]+flash::kClipY)+=kPitch*0.5f;
            Visible(lobbyRows[5],true);
            game::CoopRow(ctx,5,0,label.c_str());
        };
        auto place=[&](int id,float offset,float size=1.f) {
            auto clip=lobbyRows[id],anchor=lobbyRows[0];
            if(clip!=anchor) Follow(clip,anchor);
            G<float>(clip+flash::kClipY)=G<float>(anchor+flash::kClipY)+offset;
            G<float>(clip+flash::kClipScaleX)=G<float>(clip+flash::kClipScaleY)=size;
            Visible(clip,true);
        };
        auto details=[&](const std::string& map,unsigned players,unsigned lives,unsigned fire,unsigned ping,unsigned difficulty,unsigned seats,bool silver,unsigned movement,bool lan) {
            float y=linked*kPitch+8.f;
            place(5,y,difficulty==coop::AgainstAllOdds?.72f:.84f);place(7,y+18.f,.84f);place(18,y+36.f,.84f);
            auto line=map+"   "+std::to_string(players)+"/"+std::to_string(seats)+"   "+skills[difficulty];
            auto info=std::string("FF ")+(fire==1?"ON":fire==0?"OFF":"--")+
                      (lan?"    PING ":"    AVG PING ")+(ping?std::to_string(ping)+" MS":"--");
            game::CoopRow(ctx,5,0,line.c_str());
            auto rules=RespawnLabel(lives)+(silver?"     SW ON":"     SW OFF");
            game::CoopRow(ctx,7,0,rules.c_str());
            game::CoopRow(ctx,18,0,info.c_str());
            place(12,y+54.f,.78f);
            auto features=std::string("ADS ")+(movement&coop::Ads?"ON":"OFF")+
                "   LEAN "+(movement&coop::Lean?"ON":"OFF")+"   SPRINT "+(movement&coop::Sprint?"ON":"OFF");
            game::CoopRow(ctx,12,0,features.c_str());
        };
        bool ok=input==kInputConfirm,back=input==kInputBack;
        bool arrow=input==kInputLeft || input==kInputRight;
        if(ok || back || arrow) W32(ui+kMenuInput,0);
        if(page==Lan) {
            layout(ctx,3);
            show(0,"HOST GAME");show(1,"JOIN GAME");show(2,"DIRECT IP");
            if(!error.empty()) note(error);
            if(back) go(ctx,Root,1);
            else if(ok && row==0) {
                lanFocus=0;
                go(ctx,LanHost);
            } else if(ok && row==1) {
                lanFocus=1;go(ctx,LanGames);
            } else if(ok && row==2) {
                lanFocus=2;address.clear();setup.cursor=0;go(ctx,LanDirect);
            }
            return true;
        }
        if(page==LanInfo) {
            layout(ctx,1);
            auto anchor=lobbyRows[0];
            auto top=G<float>(anchor+flash::kClipY);
            auto label=[&](int id,float x,float y,const char* text){
                auto clip=lobbyRows[id];
                Follow(clip,anchor);
                G<float>(clip+flash::kClipX)+=x;
                G<float>(clip+flash::kClipY)=top+y;
                G<float>(clip+flash::kClipScaleX)=G<float>(clip+flash::kClipScaleY)=.84f;
                game::CoopRow(ctx,id,0,text);
                Visible(clip,true);
            };
            label(8,0,0,"THE HOST USES THESE UDP PORTS:");
            label(9,0,36,"PLAYER LIMIT");
            label(10,126,36,"HOST PORTS");
            label(11,0,61,"2 PLAYERS");label(12,126,61,"32910");
            label(13,0,86,"3 PLAYERS");label(14,126,86,"32910, 32912");
            label(15,0,111,"4 PLAYERS");label(16,126,111,"32910, 32912, 32914");
            G<float>(anchor+flash::kClipY)=top+153;
            show(0,"BACK");
            if(ok || back) go(ctx,LanDirect,1);
            return true;
        }
        if(page==LanDirect) {
            layout(ctx,error=="JOINING" || edit==0?1:2);
            if(back && edit==0){edit=-1;error.clear();return true;}
            if(back) {coop::closeLanList();address.clear();go(ctx,Lan,2);return true;}
            if(error=="JOINING") {
                coop::pollLan(error);
                if(coop::enabled()) {
                    address.clear();layout(ctx,5);go(ctx,Lan);return true;
                }
                if(error=="JOINING") {show(0,"JOINING");return true;}
                coop::closeLanList();
            }
            show(1,"INFO");
            if(row==1 && edit<0){
                show(0,"IP  "+address);
                if(ok) go(ctx,LanInfo);
                return true;
            }
            // Keep up/down available for navigation until controller editing starts.
            if(edit<0 && (arrow || (ok && address.empty()))){
                edit=0;ok=false;layout(ctx,1);
            }
            if(edit==0) W32(ui+kMenuInput,0);
            auto& pos=setup.cursor;
            const std::string chars="0123456789.";
            if(input==kInputLeft && pos) --pos;
            if(input==kInputRight && pos<address.size()) ++pos;
            bool changed=false;
            if(setup.pressed(VK_BACK) && pos) {address.erase(--pos,1);changed=true;}
            if(setup.pressed(VK_DELETE)) {address.clear();pos=0;changed=true;}
            for(int i=0;i<11;i++) {
                bool key=setup.pressed(i==10?VK_OEM_PERIOD:'0'+i);
                bool pad=setup.pressed(i==10?VK_DECIMAL:VK_NUMPAD0+i);
                if((key || pad) && address.size()<15) {
                    address.insert(pos++,1,chars[i]);changed=true;
                }
            }
            if(edit==0 && !changed && (input==kInputUp || input==kInputDown)) {
                if(pos==address.size() && pos<15) address+='0';
                else if(pos<address.size()) {
                    auto n=chars.find(address[pos]);
                    address[pos]=chars[(n+(input==kInputUp?1:10))%11];
                }
                changed=true;
            }
            if(changed) error.clear();
            auto entry=address;entry.insert(pos,"_");
            show(0,"IP  "+entry);
            if(ok) {edit=-1;error=coop::directLan(address)?"JOINING":"INVALID IP";}
            note(error.empty()?"ENTER HOST IPV4":error);
            return true;
        }
        if(page==LanGames) {
            if(back) {coop::closeLanList();go(ctx,Lan,1);return true;}
            auto& games=coop::pollLan(error);
            if(coop::enabled()) {
                layout(ctx,5);go(ctx,Lan);return true;
            }
            if(games.empty() || error=="JOINING") {
                first=0;listCount=0;
                layout(ctx,1);
                if(row!=0) flash::Focus(ctx,lobbyRows[0]);
                show(0,error.empty()?"NO GAMES FOUND":error);
                return true;
            }
            int count=int(games.size()),visible=std::min(count,listRows);
            if(first>unsigned(count-visible)) first=count-visible;
            layout(ctx,visible);
            if(row<0 || row>=visible) {
                flash::Focus(ctx,lobbyRows[0]);row=0;ok=false;
            }
            scroll(ctx,ui,count,visible,row,input);
            for(int i=0;i<visible;i++) show(i,(games[first+i].compatible?"":"! ")+games[first+i].name);
            auto& selected=games[first+row];
            if(input==kInputUp || input==kInputDown) error.clear();
            details(missionNames[selected.map],selected.count,selected.respawns,selected.fire,selected.ping,selected.difficulty,selected.capacity,selected.silver,selected.movement,true);
            if(!selected.compatible){game::CoopRow(ctx,5,0,coopbuild::warning);game::CoopRow(ctx,7,0,"PLEASE UPDATE YOUR GAME");return true;}
            if(!error.empty()) game::CoopRow(ctx,5,0,error.c_str());
            if(ok) {
                if(selected.count==selected.capacity) error="GAME FULL";
                else {error.clear();coop::selectLan(selected);}
            }
            return true;
        }
        if(edit>=0) {
            if(focus!=lobbyRows[order[edit]]) flash::Focus(ctx,lobbyRows[order[edit]]);
            layout(ctx,page==LanHost?3:5);
            setup.nameField(ctx,ui,input,order[edit],page==Host && edit==0?&name:nullptr);
            if(!input::coopName.active()) edit=-1;
            return true;
        }
        if(back) {
            if(page==LanHost) {go(ctx,Lan);return true;}
            if(page==Code) {go(ctx,Games,codeRow);return true;}
            if(page==Root) return false;
            if(!preview && (page==Games || page==Pending)) online::cancelRoom();
            preview=false;
            go(ctx,page==Server?Root:Server,page==Server?0:serverFocus);return true;
        }
        if(page==Root || page==Server) {
            const int count=2;
            layout(ctx,count);
            show(0,page==Root?"SERVER":"HOST GAME");
            show(1,page==Root?"LAN":"JOIN GAME");
            if(!error.empty()) note(error);
            if(!ok || row<0 || row>=count) return true;
            if(page==Server) serverFocus=row;
            if(page==Root) {
                if(row==0) go(ctx,Server);
                else go(ctx,Lan);
            } else if(row==0) {
                go(ctx,Host);
            } else {
                online::browse();go(ctx,Games);
            }
            return true;
        }
        if(page==Host || page==LanHost) {
            bool lan=page==LanHost;
            int options=lan?1:3;
            layout(ctx,options+2);
            auto player=coop::configuredName();
            auto serverName=name.empty()?player:name;
            if(!lan) {
                if(row==2 && (ok || arrow)) hidden=!hidden;
                show(0,"SERVER  "+(serverName.empty()?"BLACK":serverName));
                show(2,hidden?"< PRIVATE >":"< PUBLIC >");
            }
            show(lan?0:1,"PLAYER  "+(player.empty()?"DEFAULT":player));
            if(row==options && (ok || arrow)) seats=2+(seats-2+(input==kInputLeft?2:1))%3;
            show(options,"< MAX PLAYERS  "+std::to_string(seats)+" >");
            show(options+1,"CREATE GAME");
            if(!error.empty()) note(error);
            if(ok && (row==0 || (!lan && row==1))) {
                edit=row;
                input::coopName.begin((lan || row)?player:serverName);
            }
            if(ok && row==options+1) {
                if(!lan) {
                    online::publish(serverName,hidden,0,1,seats);go(ctx,Pending);
                } else if(coop::begin(true,0,1,2,coop::Route::Lan,1,seats)) {
                    layout(ctx,5);go(ctx,Lan);
                } else error=coop::lanHostError();
            }
            return true;
        }
        if(page==Code) {
            layout(ctx,1);W32(ui+kMenuInput,0);
            const std::string chars="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
            auto& pos=setup.cursor;
            if(setup.pressed(VK_BACK) && pos) code.erase(--pos,1);
            if(input==kInputLeft && pos) --pos;
            if(input==kInputRight && pos<code.size()) ++pos;
            bool typed=false;
            for(char c:chars) if(setup.pressed(c) && code.size()<6) {code.insert(pos++,1,c);typed=true;}
            if(!typed && (input==kInputUp || input==kInputDown)) {
                if(pos==code.size() && pos<6) code+='A';
                else if(pos<code.size()) code[pos]=chars[(chars.find(code[pos])+(input==kInputUp?1:35))%36];
            }
            auto entry=code;entry.insert(pos,"_");show(0,"CODE  "+entry);
            if(ok && code.size()==6) {online::joinRoom(code,true);go(ctx,Pending);}
            return true;
        }
        auto d=preview?sampleRooms():online::directory();
        if(page==Pending) {
            layout(ctx,1);show(0,d.message);
            if(d.seat) {
                if(coop::begin(d.seat==1,0,d.room,d.seat==1?2:d.seat,coop::Route::Server,1,d.seat==1?seats:4)) {
                    layout(ctx,5);go(ctx,Root);
                } else {online::cancelRoom();go(ctx,Server,serverFocus);error="CONNECTION FAILED";}
            } else if(!d.busy && ok) go(ctx,Server,serverFocus);
            return true;
        }
        const int count=int(d.rows.size());
        const int visible=std::min(count,codeRow);
        // Searching has only the footer. Focus the first result when it arrives,
        // without redirecting a simultaneous confirm to a public game.
        if(visible && footer && linked==0 && row==codeRow && !input) {
            row=0;
            flash::Focus(ctx,lobbyRows[0]);
        }
        layout(ctx,visible,true);
        first=std::min(first,unsigned(count-visible));
        if(row!=codeRow && (row<0 || row>=visible)) {
            row=visible?0:codeRow;
            ok=false;
            flash::Focus(ctx,lobbyRows[order[row]]);
        }
        scroll(ctx,ui,count,visible,row,input);
        if(!preview && row!=codeRow && row==selectedRow && input!=kInputUp && input!=kInputDown) {
            // Never confirm a replacement row on the frame a host disappears.
            if(selectedId.empty()) ok=false;
            else if(d.rows[first+row].id!=selectedId) {
                auto it=std::find_if(d.rows.begin(),d.rows.end(),[&](auto& item){return item.id==selectedId;});
                if(it==d.rows.end()) ok=false;
                else {
                    int index=int(it-d.rows.begin());
                    first=unsigned(std::clamp(index-row,0,count-visible));
                    row=index-int(first);
                    flash::Focus(ctx,lobbyRows[order[row]]);
                }
            }
        }
        for(int i=0;i<visible;i++) show(i,(d.rows[first+i].compatible?"":"! ")+d.rows[first+i].name);
        place(order[codeRow],visible?visible*kPitch+86.f:kPitch+8.f);
        show(codeRow,"JOIN BY CODE");
        selectedRow=row;
        if(!visible) {
            place(5,0);
            game::CoopRow(ctx,5,0,d.message.c_str());
        }
        if(row==codeRow) {
            selectedId.clear();
            if(ok) {go(ctx,Code);setup.cursor=unsigned(code.size());}
            return true;
        }
        auto& selected=d.rows[first+row];
        selectedId=selected.id;
        details(selected.map,selected.count,selected.respawns,selected.fire,selected.ping,selected.difficulty,selected.capacity,selected.silver,selected.movement,false);
        if(!selected.compatible){game::CoopRow(ctx,5,0,coopbuild::warning);game::CoopRow(ctx,7,0,"PLEASE UPDATE YOUR GAME");return true;}
        if(ok && !preview) {online::joinRoom(selected.id,false);go(ctx,Pending);}
        return true;
    }
};
static ServerBrowser servers;

// Share the native Flash rows, but never advertise or join a campaign
// session from the Versus front end.
struct VersusMenu {
    enum Page { Network, Action, Host, Rules, Join, Summary } page=Network;
    bool open=false, lan=false, team=false, hidden=false, fire=false;
    bool ads=true, lean=true, sprint=true;
    int edit=-1, map=0, seats=8, score=25, minutes=10;
    bool silver=false, hasArena=false, loadError=false;
    std::string server;

    void go(X86Context& ctx,Page next,int row=0) {
        input::versusSettings=next==Host || next==Rules;
        input::versusStep=0;
        page=next;
        edit=-1;
        flash::Focus(ctx,lobbyRows[ServerBrowser::order[row]]);
    }
    bool draw(X86Context& ctx,uint32_t ui,uint32_t focus,unsigned action) {
        const int count=page==Rules?10:page==Host?countHost():page==Summary?1:page==Join?1:page==Network && hasArena?3:2;
        servers.layout(ctx,count);
        int row=-1;
        for(int i=0;i<count;i++) {
            auto clip=lobbyRows[ServerBrowser::order[i]];
            if(i) {
                Follow(clip,lobbyRows[0]);
                G<float>(clip+flash::kClipY)=G<float>(lobbyRows[0]+flash::kClipY)+i*(count>7?21.f:kPitch);
            }
            if(clip==focus) row=i;
        }
        auto show=[&](int i,const std::string& label){game::CoopRow(ctx,ServerBrowser::order[i],0,label.c_str());};
        bool ok=action==kInputConfirm, back=action==kInputBack;
        int keyStep=input::versusStep.exchange(0);
        int step=action==kInputLeft?-1:(ok || action==kInputRight)?1:0;
        if(edit>=0) {
            setup.nameField(ctx,ui,action,ServerBrowser::order[edit],!lan && edit==0?&server:nullptr);
            if(!input::coopName.active()) edit=-1;
            return true;
        }
        if(!action && keyStep) step=keyStep;
        if(back && page==Network) return false;
        if(back || step) W32(ui+kMenuInput,0);
        if(back) {
            if(page==Action) go(ctx,Network,lan);
            else if(page==Rules) go(ctx,Host,countHost()-1);
            else if(page==Summary) go(ctx,Rules,9);
            else go(ctx,Action,page==Join);
            return true;
        }
        auto player=coop::configuredName();
        auto room=server.empty()?player:server;
        auto mode=team?"TEAM DEATHMATCH":"DEATHMATCH";
        if(page==Network) {
            show(0,"SERVER");show(1,"LAN");
            if(hasArena) show(2,loadError?"MAP UNAVAILABLE":"TEST PVP1");
            if(ok && row==2 && hasArena) {
                loadError=!arena::start(ctx);
            } else if(ok && row>=0) {lan=row==1;go(ctx,Action);}
        } else if(page==Action) {
            show(0,"HOST GAME");show(1,"JOIN GAME");
            if(ok && row>=0) go(ctx,row?Join:Host);
        } else if(page==Join) {
            show(0,"BACK");
            if(ok) go(ctx,Action,1);
        } else if(page==Host) {
            if(!lan) {
                if(row==2 && step) hidden=!hidden;
                show(0,"SERVER  "+(room.empty()?"BLACK":room));
                show(2,hidden?"< PRIVATE >":"< PUBLIC >");
            }
            show(!lan,"PLAYER  "+(player.empty()?"DEFAULT":player));
            if(row==count-2 && step) seats=2+(seats-2+step+7)%7;
            show(count-2,"< MAX PLAYERS  "+std::to_string(seats)+" >");
            show(count-1,"MATCH SETTINGS");
            if(ok && (row==0 || row==!lan)) {
                edit=row;
                input::coopName.begin(lan || row?player:room);
            } else if(ok && row==count-1) go(ctx,Rules);
        } else if(page==Rules) {
            if(step) switch(row) {
                case 0: team=!team;break;
                case 1: map=(map+step+8)%8;break;
                case 2: score=(score+step*5+105)%105;break;
                case 3: minutes=(minutes+step*5+65)%65;break;
                case 4: silver=!silver;break;
                case 5: if(team) fire=!fire;break;
                case 6: ads=!ads;break;
                case 7: lean=!lean;break;
                case 8: sprint=!sprint;break;
                case 9: if(ok) go(ctx,Summary);break;
            }
            auto choice=[&](int i,std::string text){show(i,"< "+text+" >");};
            choice(0,team?"TEAM DEATHMATCH":"DEATHMATCH");
            choice(1,missionNames[map]);
            choice(2,"KILL LIMIT  "+(score?std::to_string(score):"OFF"));
            choice(3,"TIME  "+(minutes?std::to_string(minutes)+" MIN":"OFF"));
            choice(4,silver?"SW  ON":"SW  OFF");
            if(team) choice(5,fire?"FRIENDLY FIRE  ON":"FRIENDLY FIRE  OFF");
            else show(5,"FRIENDLY FIRE  --");
            choice(6,ads?"ADS  ON":"ADS  OFF");
            choice(7,lean?"LEAN  ON":"LEAN  OFF");
            choice(8,sprint?"SPRINT  ON":"SPRINT  OFF");
            show(9,"REVIEW MATCH");
        } else {
            show(0,"EDIT SETTINGS");
            auto detail=[&](int i,std::string label) {
                auto clip=lobbyRows[8+i];
                Follow(clip,lobbyRows[0]);
                G<float>(clip+flash::kClipY)+=10.f+i*23.f;
                Visible(clip,true);
                game::CoopRow(ctx,8+i,0,label.c_str());
            };
            detail(0,lan?"LAN":hidden?"PRIVATE SERVER":"PUBLIC SERVER");
            detail(1,mode);
            detail(2,std::string(missionNames[map])+"   "+std::to_string(seats)+" PLAYERS");
            detail(3,(score?std::to_string(score)+" KILLS":"NO KILL LIMIT")+std::string("   ")+(minutes?std::to_string(minutes)+" MIN":"NO TIMER"));
            detail(4,silver?"SW  ON":"SW  OFF");
            detail(5,std::string("ADS ")+(ads?"ON":"OFF")+"   LEAN "+(lean?"ON":"OFF"));
            detail(6,std::string("SPRINT ")+(sprint?"ON":"OFF")+(team?(fire?"   FF ON":"   FF OFF"):""));
            if(ok) go(ctx,Rules);
        }
        return true;
    }
    int countHost() const {return lan?3:5;}
};
static VersusMenu versus;
static constexpr struct { coop::MovementRule bit; const char* label; } squadRules[]={
    {coop::Ads,"ADS"}, {coop::Lean,"LEAN"}, {coop::Sprint,"SPRINT"}
};

static void NativeLobby(X86Context& ctx,uint32_t ui,const TitleMenu& title,uint32_t root,uint32_t lead,uint32_t extra,uint32_t versusButton,uint32_t quit) {
    auto focus=Member(ctx,Member(ctx,root,"MyMenu"),"mFocusButton");
    auto input=InputTaken(ui)?R32(ui+kMenuInput):0;
    auto now=GetTickCount64();
    if(launchUntil>now) {
        W32(ui+kMenuInput,kNoInput);
        if(now>=pressAt && InputTaken(ui) && !R32(ui+kPageLeaving)) {
            flash::Focus(ctx,Member(ctx,root,SquadStartButton(title)));
            W32(ui+kMenuInput,kInputConfirm);
            pressAt=now+650;
        }
        return;
    }
    if(!lobbyOpen) {
        if(coop::enabled()) {
            coop::titleLobby(false,false);
            // A stock campaign selection after returning from co-op is solo.
            // Dedicated test launches bypass the interactive lobby.
            if(!autoLobby && input==kInputConfirm && focus!=extra &&
               !std::getenv("BLACK_TEST_PAD")) coop::leave();
        }
        if(!autoLobby && ((focus!=extra && focus!=versusButton) || input!=kInputConfirm)) return;
        versus.open=!autoLobby && focus==versusButton;
        versus.page=VersusMenu::Network;
        versus.hasArena=versus.open && arena::available();
        versus.loadError=false;
        versus.edit=-1;
        game::CoopRow(ctx,kCoopHeading,0,versus.open?"VERSUS":"CO-OP");
        autoLobby=false;
        if(previewRequested) {
            previewRequested=false;
            servers.preview=true;servers.serverFocus=1;
            servers.go(ctx,ServerBrowser::Games);
        }
        W32(ui+kMenuInput,0);
        lobbyOpen=true;
        headingStart=now;
        input=0;
        flash::Focus(ctx,lobbyRows[0]);
    }
    for(int i=0;i<stockCount;i++) Visible(stock[i],false);
    Visible(quit,false);
    Visible(extra,false);
    for(int i=0;i<=kCoopBuild;i++) {
        if(i>=8) Visible(lobbyRows[i],false);
        G<float>(lobbyRows[i]+flash::kClipScaleX)=G<float>(lead+flash::kClipScaleX);
        G<float>(lobbyRows[i]+flash::kClipScaleY)=G<float>(lead+flash::kClipScaleY);
    }
    Visible(lobbyRows[5],false);
    Visible(lobbyRows[6],false);
    Visible(lobbyRows[7],false);
    int pick=-1;
    for(int i=0;i<4;i++) {
        auto row=lobbyRows[i];
        Visible(row,true);
        Follow(row,lead);
        G<float>(row+flash::kClipY)=G<float>(lead+flash::kClipY)+(i+1-stockCount)*kPitch;
        if(focus==row && input==kInputConfirm) pick=i;
    }
    auto heading=lobbyRows[kCoopHeading];
    Follow(heading,lobbyRows[0]);
    G<float>(heading+flash::kClipX)-=2.f;
    G<float>(heading+flash::kClipY)=G<float>(lobbyRows[0]+flash::kClipY)-67.f;
    Visible(heading,now-headingStart>=65);
    auto build=lobbyRows[kCoopBuild];
    game::CoopRow(ctx,kCoopBuild,0,versus.open?
        (versus.page==VersusMenu::Join?"MATCHMAKING NOT AVAILABLE":versus.page==VersusMenu::Network && versus.hasArena?"LOCAL MAP TEST":"MATCH SETUP PREVIEW"):"BUILD " BLACK_COOP_BUILD);
    Follow(build,heading);
    G<float>(build+flash::kClipY)=G<float>(lobbyRows[0]+flash::kClipY)-32.f;
    G<float>(build+flash::kClipScaleX)=G<float>(build+flash::kClipScaleY)=.72f;
    Visible(build,true);
    if(!setup.nameRow) {
        flash::Link(ctx,lobbyRows[2],lobbyRows[4]);
        flash::Link(ctx,lobbyRows[4],lobbyRows[3]);
        setup.nameRow=true;
    }
    Visible(lobbyRows[4],true);
    {
        Follow(lobbyRows[4],lobbyRows[2]);
        Follow(lobbyRows[3],lobbyRows[4]);

        if(versus.open) {
            if(versus.draw(ctx,ui,focus,input)) return;
        } else if(coop::enabled()) {
            bool host=coop::seat()==1;
            constexpr int rows[]={0,1,12,2,4,8,9,10,11,6,3};
            if(servers.linked!=-2) {
                servers.layout(ctx,5);
                for(size_t i=0;i<std::size(rows);++i)
                    flash::Link(ctx,lobbyRows[rows[i]],lobbyRows[rows[(i+1)%std::size(rows)]]);
                servers.linked=-2;
            }
            for(size_t i=1;i<std::size(rows);++i) {
                auto row=lobbyRows[rows[i]];
                Follow(row,lobbyRows[0]);
                G<float>(row+flash::kClipY)=G<float>(lobbyRows[0]+flash::kClipY)+float(i)*20.f;
                Visible(row,true);
            }
            if(input::coopName.active()) {
                if(focus!=lobbyRows[6]) flash::Focus(ctx,lobbyRows[6]);
                setup.nameField(ctx,ui,input,6);
                input=0;
                pick=-1;
            } else {
                auto player=coop::configuredName();
                game::CoopRow(ctx,6,0,("PLAYER  "+(player.empty()?std::string("DEFAULT"):player)).c_str());
                if(focus==lobbyRows[6] && input==kInputConfirm) {
                    W32(ui+kMenuInput,0);
                    coop::titleLobby(false,false);
                    input::coopName.begin(player);
                    return;
                }
            }
            if(focus==lobbyRows[12] && (input==kInputConfirm || input==kInputLeft || input==kInputRight)) {
                W32(ui+kMenuInput,0);
                coop::changeDifficulty(input==kInputLeft?-1:1);
                input=0;
            }
            if(focus==lobbyRows[4] && (input==kInputConfirm || input==kInputLeft || input==kInputRight)) {
                W32(ui+kMenuInput,0);
                if(host) coop::toggleFriendlyFire();
                input=0;
            }
            auto text=!host && online::active() && online::connection()!="CONNECTED"?"FRIENDLY FIRE  --":
                coop::friendlyFire()?"FRIENDLY FIRE  ON":"FRIENDLY FIRE  OFF";
            game::CoopRow(ctx,4,0,host?("< "+std::string(text)+" >").c_str():text);
            if(focus==lobbyRows[8] && (input==kInputConfirm || input==kInputLeft || input==kInputRight)) {
                W32(ui+kMenuInput,0);
                if(host) coop::toggleSilverWeapons();
                input=0;
            }
            for(size_t i=0;i<std::size(squadRules);++i) {
                if(focus!=lobbyRows[9+i] || (input!=kInputConfirm && input!=kInputLeft && input!=kInputRight)) continue;
                W32(ui+kMenuInput,0);
                if(host) coop::toggleMovement(squadRules[i].bit);
                input=0;
            }
        } else {
            if(servers.draw(ctx,ui,focus,input)) return;
        }
    }
    if(input==kInputConfirm || input==kInputBack) W32(ui+kMenuInput,0);
    if((pick==3 || input==kInputBack) && coop::enabled()) {
        bool server=online::active();
        coop::titleLobby(false,false);
        coop::leave();
        if(server) servers.go(ctx,ServerBrowser::Server,servers.serverFocus);
        else servers.go(ctx,ServerBrowser::Lan,servers.lanFocus);
        return;
    }
    if(pick==3 || input==kInputBack) {
        for(auto row:lobbyRows) Visible(row,false);
        lobbyOpen=false;
        for(int i=0;i<stockCount;i++) Visible(stock[i],true);
        Visible(extra,true); Visible(quit,true);
        flash::Focus(ctx,versus.open?versusButton:extra);
        versus.open=false;
        coop::titleLobby(false,false);
        if(coop::enabled()) coop::leave();
        return;
    }
    bool connected=coop::enabled();
    if(connected && coop::seat()==1 && focus==lobbyRows[2] &&
              (pick==2 || input==kInputLeft || input==kInputRight)) {
        W32(ui+kMenuInput,0);
        coop::changeRespawns(input==kInputLeft?-1:1);
    }
    if(connected && focus==lobbyRows[1] && (input==kInputLeft || input==kInputRight || pick==1)) {
        W32(ui+kMenuInput,0);
        if(coop::seat()==1) coop::chooseMission(input==kInputLeft?-1:1);
    }
    auto lobby=coop::poll();
    auto state=coop::titleLobby(!app::MenuOpen() && !input::coopName.active(),connected && pick==0);
    bool host=coop::seat()==1;
    using S=coop::StartState;
    if(state==S::Launch) {
        ApplyHostDifficulty();
        briefing=LobbyBriefing();
        launchUntil=now+20000;
        pressAt=now+250;
        flash::Focus(ctx,Member(ctx,root,SquadStartButton(title)));
    }
    std::string missionLabel,lifeLabel;
    const char* labels[]={"","","","BACK"};
    if(coop::enabled()) {
        labels[0]=state==S::Waiting?(host?"WAITING FOR PLAYERS":"WAITING FOR HOST"):
                  state==S::Ready?(host?"START MISSION":"WAITING FOR HOST"):"STARTING";
        if(state==S::Join) labels[0]="JOIN IN PROGRESS";
        if(state==S::Rejoin) labels[0]="REJOIN MISSION";
        if(state==S::ResumeBriefing) labels[0]="RETURN TO BRIEFING";
        auto choice=coop::missionChoice();
        if(host && online::active()) online::updateLobby(choice,coop::respawnLimit(),coop::friendlyFire(),coop::silverWeapons(),coop::movementRules(),coop::difficulty());
        missionLabel=std::string(host?"< ":"HOST  ")+std::to_string(choice+1)+" "+missionNames[choice]+(host?" >":"");
        labels[1]=missionLabel.c_str();
        lifeLabel=RespawnLabel(!host && !lobby.connected?100:coop::respawnLimit());
        if(host) lifeLabel="< "+lifeLabel+" >";
        labels[2]=lifeLabel.c_str();
        labels[3]="DISCONNECT";
        const char* silver=!host && !lobby.connected?"SILVER WEAPONS  --":
            coop::silverWeapons()?"SILVER WEAPONS  ON":"SILVER WEAPONS  OFF";
        game::CoopRow(ctx,8,0,host?("< "+std::string(silver)+" >").c_str():silver);
        for(size_t i=0;i<std::size(squadRules);++i) {
            auto [rule,name]=squadRules[i];
            auto value=!host && !lobby.connected?"--":coop::allowed(rule)?"ON":"OFF";
            auto label=std::string(host?"< ":"")+name+"  "+value+(host?" >":"");
            game::CoopRow(ctx,9+i,0,label.c_str());
        }
    }
    std::string network=online::status(),connection=online::connection();
    if(connected) {
        if(!host && !lobby.connected) {
            labels[0]="CONNECTING TO HOST";
            labels[1]="AWAITING GAME DATA";
            if(online::active()) {
                if(connection=="CONNECTING") labels[1]="EOS CONNECTING";
                auto service=online::directory().message;
                if(!service.empty() && service!="WAITING FOR SLOT") {
                    missionLabel=service;
                    labels[1]=missionLabel.c_str();
                }
            }
        }
        if(!network.empty()) network+="   ";
        network+=std::to_string(lobby.count)+"/"+std::to_string(coop::playerLimit())+" PLAYERS";
        auto level=!host && !lobby.connected?"--":skills[coop::difficulty()];
        auto skill=std::string(host?"< ":"")+(coop::againstAllOdds()?"":"DIFFICULTY  ")+level+(host?" >":"");
        game::CoopRow(ctx,12,0,skill.c_str());
        Follow(lobbyRows[5],lobbyRows[3]);
        G<float>(lobbyRows[5]+flash::kClipScaleX)=G<float>(lobbyRows[5]+flash::kClipScaleY)=.84f;
        Visible(lobbyRows[5],true);
        game::CoopRow(ctx,5,0,network.c_str());
    }
    if(auto pad=std::getenv("BLACK_TEST_PAD")) {
        static std::string last;
        auto line=std::string(labels[0])+" "+connection+" players "+std::to_string(lobby.count);
        if(last!=line) {
            last=line;
            if(auto f=std::fopen((std::string(pad)+".cloud").c_str(),"a")) {
                fprintf(f,"%s\n",line.c_str());fclose(f);
            }
        }
    }
    for(unsigned i=0;i<4;i++) game::CoopRow(ctx,i,0,labels[i]);
}

void UpdateButton(X86Context& ctx, uint32_t ui, const TitleMenu& title, uint32_t root) {
    uint32_t holder = Member(ctx, Member(ctx, root, "Main"), "TextAnim");
    uint32_t lead = Member(ctx, holder, title.last_clip);
    // none until Main places TextAnim
    if (!flash::IsClip(lead)) return;
    if (uint32_t button = Member(ctx, holder, kButtonName)) {
        uint32_t extra = Member(ctx, holder, kCoop);
        auto profile = title.renamed ? Member(ctx, holder, kAdded[0]) : 0;
        if (profile) Follow(profile, lead);
        if (extra) Follow(extra, profile ? profile : lead);
        auto vs=Member(ctx,holder,kVersus);
        if(vs && extra) Follow(vs,extra);
        auto update=Member(ctx,holder,"UpdateButton");
        if(update && extra) {
            Follow(update,vs?vs:extra);
            const bool confirm=!lobbyOpen && launchUntil<=GetTickCount64() && InputTaken(ui) &&
                R32(ui+kMenuInput)==kInputConfirm &&
                Member(ctx,Member(ctx,root,"MyMenu"),"mFocusButton")==update;
            if(confirm) W32(ui+kMenuInput,0);
            const char* status=updates::label(confirm);
            game::CoopRow(ctx,21,0,status);
            if(std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_COMBAT_TRACE")) {
                static std::string prior;
                if(prior!=status || confirm) {
                    prior=status;
                    if(auto f=std::fopen("front.log","a")) {
                        std::fprintf(f,"UpdateButton %s\n",status);
                        std::fclose(f);
                    }
                }
            }
        }
        Follow(button,update ? update : (extra ? extra : lead));
        if(extra && lobbyRows[0]) NativeLobby(ctx,ui,title,root,lead,extra,vs,button);
        if(vs) Visible(vs,!lobbyOpen);
        if(update) Visible(update,!lobbyOpen);
        if(profile) Visible(profile,!lobbyOpen);
        if(!lobbyOpen) PlayEffects(ctx, static_cast<const char*>(HostPtr(ui + kPageName)), title, holder);
        return;
    }
    if (R32(ui + kPageLeaving) || R32(ui + kPageAsked) == 1) return;
    arena::leave();
    if(servers.page==ServerBrowser::Games && !servers.preview && !coop::enabled()) online::cancelRoom();
    servers.linked=-1;servers.preview=false;
    servers.page=ServerBrowser::Root;servers.edit=-1;servers.address.clear();
    coop::closeLanList();
    input::versusSettings=false;
    input::versusStep=0;
    lobbyOpen=setup.nameRow=false;
    input::coopName.reset();
    launchUntil=0;
    briefing=-1;
    const char* failed = AddButtons(ctx, title, root, holder, lead);
    if(!failed && !MakeRows(ctx,title,holder,root)) { lobbyRows[0]=0; failed="co-op rows"; }
    if (failed) {
        ReportOnce(title.page, failed);
    } else {
        LOGI("quit: button added to %s", title.page);
    }
}

// as the question is asked, before the page loads and reads its text
void ApplyQuestion(X86Context& ctx, uint32_t ui, const TitleMenu& title) {
    const char* target = static_cast<const char*>(HostPtr(ui + kTargetPage));
    if (R32(ui + kPageAsked) != 1 || !HasPrefix(target, kConfirmPage)) return;
    SetConfirmText(ctx, kConfirmTitle, kQuitId);
    SetConfirmText(ctx, kConfirmMessage, kQuitQuestionId);
    g_return = &title;
}

// No and back lead to the title menu; the page took them from what the last pause menu left, or none
bool PointBack(X86Context& ctx, uint32_t root) {
    uint32_t menu = Member(ctx, root, "MyMenu");
    uint32_t no = Member(ctx, root, "noButton");
    if (!menu || !no) return false;
    return flash::Set(ctx, no, "actionSelectPage", flash::String(ctx, g_return->page)) &&
           flash::Set(ctx, menu, "mstrPageBack", flash::String(ctx, g_return->page));
}

// Yes is answered here and its input taken, so the game code a pause menu left on it never runs
void UpdateConfirm(X86Context& ctx, uint32_t ui, uint32_t root) {
    if (!g_confirm_ready) g_confirm_ready = PointBack(ctx, root);
    if (R32(ui + kPageLeaving) || R32(ui + kPageAsked) == 1 || !InputTaken(ui)) return;
    if (R32(ui + kMenuInput) != kInputConfirm) return;
    uint32_t yes = Member(ctx, root, "yesButton");
    uint32_t focus = Member(ctx, Member(ctx, root, "MyMenu"), "mFocusButton");
    if (!yes || focus != yes) return;
    W32(ui + kMenuInput, 0);
    if (g_quitting) return;
    g_quitting = true;
    LOGI("quit: closing the window");
    PostMessageW(static_cast<HWND>(app::Window()), WM_CLOSE, 0, 0);
}

void Tick(X86Context& ctx, uint32_t ui) {
    const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
    bool confirm = HasPrefix(page, kConfirmPage) && InFrontEnd();
    if (!confirm) g_confirm_ready = false;
    bool running=R32(flash::kPlayerReady)==1 && R32(flash::kPlayer) && R32(ui+kPageReady)==kPageRunning;
    uint32_t root=running?flash::Level(flash::kMenuLevel):0;
    if (!root) {
        // Until the briefing can report readiness, no button may start it.
        if(briefing>=0 && HasPrefix(page,"MissionModeSelect")) W32(ui+kMenuInput,kNoInput);
        return;
    }
    if(std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_COMBAT_TRACE")) {
        static std::string last;
        if(last!=page || R32(ui+kMenuInput)) {
            last=page;
            if(auto f=std::fopen("front.log","a")) {
                fprintf(f,"%llu %s input %u taken %d leaving %u asked %u\n",GetTickCount64(),page,R32(ui+kMenuInput),int(InputTaken(ui)),R32(ui+kPageLeaving),R32(ui+kPageAsked));
                fclose(f);
            }
        }
    }
    // RestartLevel from Pause reloads just this machine. Guests can dismiss
    // the warning but cannot commit a separate attempt.
    if(restartQuestion && coop::seat()>1 && HasPrefix(page,kConfirmPage)) {
        auto no=Member(ctx,root,"noButton");
        auto yesClip=Member(ctx,Member(ctx,root,"yesButton"),"movieClip");
        auto noClip=Member(ctx,no,"movieClip");
        if(flash::IsClip(yesClip) && flash::IsClip(noClip)) {
            if(R32(yesClip+flash::kClipFlags)&flash::kClipShown) {
                game::CoopRow(ctx,0,noClip,"BACK");
                flash::Focus(ctx,no);
                Visible(yesClip,false);
            }
            if(R32(ui+kMenuInput)!=kInputBack && R32(ui+kMenuInput)!=kInputConfirm)
                W32(ui+kMenuInput,kNoInput);
        }
        if(R32(ui+kMenuInput)==kInputConfirm) W32(ui+kMenuInput,kInputBack);
    }
    // A guest may have opened a local confirmation while the host was deciding.
    // Back out first, without answering it or consuming the retry early.
    static bool failureDialog=false;
    const bool failedPage=HasPrefix(page,"MissionFailed");
    if(coop::seat()<2 || !coop::endScreen()) failureDialog=false;
    else if(failedPage) failureDialog=true;
    else if(!HasPrefix(page,kConfirmPage)) failureDialog=false;
    if(failureDialog && !R32(ui+kPageLeaving) && R32(ui+kPageAsked)!=1) {
        if(!failedPage) {
            if(InputTaken(ui) && coop::hostRetry(false)!=coop::Retry::None) {
                W32(ui+kMenuInput,kInputBack);
                return;
            }
        } else {
            auto retry=coop::hostRetry();
            if(retry!=coop::Retry::None) {
                W32(ui+kMenuInput,0);
                CallGuest(ctx,retry==coop::Retry::Lobby?0x124750:
                    retry==coop::Retry::Restart?0x124190:0x1240d0,{});
                return;
            }
        }
    }
    // Keep the game-side teardown in co-op until we reach the title.
    if(!coop::enabled()) quitMission=false;
    else if(quitMission && FindTitleMenu(page)) {
        quitMission=false;
        coop::leave();
    }
    if(previousSkill>=0 && FindTitleMenu(page) && !coop::enabled() && R32(kGame)) {
        game::SetOddsHealth(false);
        W32(R32(kGame)+0x2014c,previousSkill);
        previousSkill=-1;
    }
    // The scrolling credits are a native front-end overlay, not a movie.
    // Signal the same "finished" byte as the last line of the roll (20859F).
    // Keep relaying a guest's skip while another machine is entering Results.
    if(coop::enabled() && R32(kGame) && G<uint8_t>(R32(kGame)+0x2020c)==8) {
        auto roll=R32(kGame)+kFrontEnd+0x218;
        bool credits=HasPrefix(page,"FMVPlayer") && G<uint8_t>(roll);
        if(credits || HasPrefix(page,"ResultsScreen")) {
            unsigned key=R32(ui+kMenuInput);
            bool pressed=credits && (key==kInputConfirm || key==kInputBack);
            bool shared=coop::skipFilm(coop::CreditsRoll,pressed);
            if(credits && (pressed || shared)) {
                G<uint8_t>(roll+8)=1;
                W32(ui+kMenuInput,0);
            }
        }
    }
    static bool afterResults=false,advance=false,missedTarget=false;
    static int finishedMission=-1;
    if(!coop::enabled()) finishedMission=-1;
    if(!coop::enabled() || FindTitleMenu(page)) {
        // Some post-results pages exit directly to the title without going
        // through the map's Back handler. Keep the same co-op room there too.
        if(afterResults && coop::enabled() && !advance) {
            if(coop::seat()==1) coop::quitTransition();
            autoLobby=true;
            lobbyOpen=false;
            launchUntil=0;
            W32(ui+kMenuInput,kNoInput);
        }
        if(!coop::enabled() || afterResults) briefing=-1;
        afterResults=advance=missedTarget=false;
    }
    if(!coop::enabled() || FindTitleMenu(page) || HasPrefix(page,"FMVPlayer")) nativeResult=0;
    bool easyResults=HasPrefix(page,"ResultsEasy");
    if(coop::enabled() && !afterResults && R32(kGame) &&
       (easyResults || (nativeResult && (HasPrefix(page,"ResultsScreen") || HasPrefix(page,"Unlocks"))))) {
        // Replaying an earlier mission must not jump to the furthest
        // unlock on either player's profile. Replay Gulag after the finale.
        auto completed=G<uint8_t>(R32(kGame)+0x2020c);
        for(unsigned i=0;i<std::size(coop::missionMaps);i++) if(coop::missionMaps[i]==completed) {
            // Use the same verdict as the native rewards page (11C0A0).
            // 1 = missed the side-objective target, 2 = passed. A profile
            // can still earn an Easy unlock after failing on Normal.
            missedTarget=!easyResults && nativeResult==1;
            finishedMission=int(i);
            coop::beginResults(i,!missedTarget);
            briefing=missedTarget && coop::seat()==1?i:coop::resultsBriefing(i);
            afterResults=true;
            break;
        }
    }
    // Only dismiss the reward notice. Profile creation, save slots and
    // confirmation prompts remain under the individual player's control.
    if(afterResults && missedTarget && HasPrefix(page,"Unlocks") &&
       InputTaken(ui) && !R32(ui+kPageLeaving) && R32(ui+kPageAsked)!=1)
        W32(ui+kMenuInput,kInputConfirm);
    if(briefing>=0) {
        bool initial=!afterResults;
        bool select=HasPrefix(page,"MissionModeSelect");
        bool open=select && InputTaken(ui) && !R32(ui+kPageLeaving) &&
            R32(ui+kPageAsked)!=1 && !app::MenuOpen();
        auto key=R32(ui+kMenuInput);
        bool back=open && key==kInputBack;
        // A late join follows an already playing host, who cannot confirm again.
        bool joining=initial && coop::pendingJoin().late;
        unsigned map=R32(0x2ac320);
        open=open && map==unsigned(briefing);
        auto state=joining?coop::StartState::Launch:
            coop::nextLobby(open,open && key==kInputConfirm,map,initial,back);
        if(state==coop::StartState::ReturnLobby && !initial) briefing=finishedMission;
        if(select) {
            if(state==coop::StartState::ReturnLobby) {
                autoLobby=true;
                lobbyOpen=false;
                launchUntil=0;
                W32(ui+kMenuInput,InputTaken(ui) && !R32(ui+kPageLeaving) &&
                    R32(ui+kPageAsked)!=1?kInputBack:kNoInput);
                return;
            }
            if(initial) launchUntil=GetTickCount64()+20000;
            W32(ui+kMenuInput,0);
            if(open && state==coop::StartState::Launch) {
                W32(ui+kMenuInput,kInputConfirm);
                advance=true;
            }
        } else if(!initial && advance && HasPrefix(page,"Difficulty")) {
            W32(ui+kMenuInput,InputTaken(ui) && !R32(ui+kPageLeaving)?kInputConfirm:0);
        } else if(advance && HasPrefix(page,"FMVPlayer")) {
            // A lobby launch after Mission Failed can reuse the same world
            // without ever showing Results. The normal loader disarms this
            // fallback if it already reset the attempt before scripts start.
            if(coop::enabled()) coop::armReplay(coop::missionMaps[briefing]);
            finishedMission=-1;
            afterResults=advance=false;
        }
    }
    // The local pair launcher may advance the non-interactive intro. Never
    // confirm storage prompts, profile changes or the mission itself here.
    if(autoLobby && (HasPrefix(page,"PressStart") || HasPrefix(page,"IntroCredits")) &&
       GetTickCount64()>=pressAt && InputTaken(ui)) {
        input::TapConfirm();
        pressAt=GetTickCount64()+750;
    }
    if (const TitleMenu* title = FindTitleMenu(page)) {
        UpdateButton(ctx, ui, *title, root);
        ApplyQuestion(ctx, ui, *title);
    }
    if(briefing>=0 && HasPrefix(page,"FMVPlayer") && R32(kGame)) {
        G<uint8_t>(R32(kGame)+0x2020c)=uint8_t(coop::missionMaps[briefing]);
        G<uint8_t>(R32(kGame)+0x2020d)=1;
        briefing=-1;
    }
    if(launchUntil>GetTickCount64() && InputTaken(ui) && GetTickCount64()>=pressAt &&
       (HasPrefix(page,"Difficulty") || HasPrefix(page,"FMVPlayer"))) {
        W32(ui+kMenuInput,kInputConfirm);
        pressAt=GetTickCount64()+650;
        if(HasPrefix(page,"FMVPlayer")) {
            input::TapConfirm();
            launchUntil=0;
        }
    }
    if (confirm) UpdateConfirm(ctx, ui, root);
}

}  // namespace


// Overlay coordinates are in the title movie's 480-line space.
bool CoopMenuEffects(unsigned& elapsed,int& total,int& visible,int& first) {
    if(!lobbyOpen || launchUntil>GetTickCount64()) return false;
    elapsed=unsigned(GetTickCount64()-headingStart);
    bool list=servers.page==ServerBrowser::Games || servers.page==ServerBrowser::LanGames;
    total=list && !coop::enabled()?servers.listCount:0;
    visible=servers.linked;
    first=int(servers.first);
    return elapsed<600 || (visible>0 && total>visible);
}

// Against All Odds borrows BLACK OPS for the objective target only. The
// native results routine also grants lower difficulty unlocks, bonus weapons
// and career records. Let it evaluate the real mission into a scratch profile
// before any save UI opens, without publishing those rewards.
X86_EXTERN_FUNC(__imp__sub_001FC5D0);
X86_FUNC(sub_001FC5D0) {
    constexpr uint32_t profile=0x2d0d80,bytes=0x530;
    if(!coop::againstAllOdds() || R32(ctx.esp+4)!=profile)
        return __imp__sub_001FC5D0(ctx,base);
    static const auto scratch=mem::AllocSystem(bytes,16);
    std::memcpy(HostPtr(scratch),HostPtr(profile),bytes);
    W32(ctx.esp+4,scratch);
    // The notification queues are global even when the profile is private.
    uint8_t rewards[0x77];
    std::memcpy(rewards,HostPtr(0x2d4778),sizeof(rewards));
    auto unlocked=G<uint16_t>(0x2f412c);
    __imp__sub_001FC5D0(ctx,base);
    std::memcpy(HostPtr(0x2d4778),rewards,sizeof(rewards));
    G<uint16_t>(0x2f412c)=unlocked;
}

// Observe the game's own evaluation. Never recompute or write profile data.
X86_EXTERN_FUNC(__imp__sub_001F5B90);
X86_FUNC(sub_001F5B90) {
    __imp__sub_001F5B90(ctx,base);
    if(coop::enabled() && (ctx.eax==1 || ctx.eax==2)) nativeResult=ctx.eax;
}

// Opening Pause, then resuming or restarting, must not disband the room
// when a later Results screen returns the squad to the title movie.
static void ConfirmMissionQuit() {
    quitMission=coop::enabled();
    if(quitMission && coop::quitTransition()) {
        quitMission=false;
        autoLobby=true;
        lobbyOpen=false;
        launchUntil=0;
        briefing=-1;
        return;
    }
    // Start the asynchronous handoff on confirmation. Some title pages
    // take a long time to appear, or bypass the normal title menu.
    if(quitMission && coop::seat()==1 && online::active()) online::stop();
}
X86_EXTERN_FUNC(__imp__sub_00124850);
X86_FUNC(sub_00124850) { // QuitLevel
    ConfirmMissionQuit();
    __imp__sub_00124850(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_00124750);
X86_FUNC(sub_00124750) { // QuitFromMissionFailed
    ConfirmMissionQuit();
    __imp__sub_00124750(ctx,base);
}

// SetupConfirmWarning also serves Quit. Only change the restart prompt.
X86_EXTERN_FUNC(__imp__sub_0011A660);
X86_FUNC(sub_0011A660) {
    const auto question=R32(ctx.esp+4);
    restartQuestion=coop::seat()>1 && question &&
        HasPrefix(static_cast<const char*>(HostPtr(question)),"RestartConfirm");
    __imp__sub_0011A660(ctx,base);
    if(restartQuestion) {
        auto call=ctx;
        call.eax=kConfirmMessage;
        call.ebx=flash::Text("ONLY THE HOST CAN RESTART THE MISSION");
        CallGuest(call,kSetBindingText,{});
    }
}

// Pause uses RestartLevel, a different callback from MissionFailed.
// Reuse the attempt-scoped retry announcement so a slower client catches
// the restart even if the host has already finished loading.
X86_EXTERN_FUNC(__imp__sub_00124250);
X86_FUNC(sub_00124250) {
    if(coop::seat()>1) return;
    if(coop::seat()==1) {
        if(R32(kWorld)) coop::armReplay(G<uint8_t>(R32(kWorld)+0x5aec));
        coop::reportMissionFailure();
        coop::confirmRetry(coop::Retry::Restart);
    }
    __imp__sub_00124250(ctx,base);
}

// These are the confirmed RestartMission and ContinueMission callbacks.
X86_EXTERN_FUNC(__imp__sub_00124190);
X86_FUNC(sub_00124190) {
    if(coop::seat()>1 && coop::pendingRetry()!=coop::Retry::Restart) return;
    if(coop::seat()==1) coop::confirmRetry(coop::Retry::Restart);
    __imp__sub_00124190(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001240D0);
X86_FUNC(sub_001240D0) {
    if(coop::seat()>1 && coop::pendingRetry()!=coop::Retry::Continue) return;
    if(coop::seat()==1) coop::confirmRetry(coop::Retry::Continue);
    __imp__sub_001240D0(ctx,base);
}
// The stock page picks the last unlocked mission unless it has a previous
// selection. Seed that selection before Flash builds the map and markers.
X86_EXTERN_FUNC(__imp__sub_00115030);
X86_FUNC(sub_00115030) {
    if(briefing<0 || !coop::enabled()) return __imp__sub_00115030(ctx,base);
    ApplyHostDifficulty();
    W32(0x2ac320,briefing);
    __imp__sub_00115030(ctx,base);
}

// The stock difficulty page forwards its highlighted index to the mission
// initializer. Pass the host's index before it computes campaign settings.
X86_EXTERN_FUNC(__imp__sub_00124F00);
X86_FUNC(sub_00124F00) {
    if(coop::enabled()) {
        ApplyHostDifficulty();
        const char index[]={char('0'+coop::nativeSkill(coop::difficulty())),0};
        W32(ctx.esp+4,flash::Text(index));
    }
    __imp__sub_00124F00(ctx,base);
}

// LevelSelect and StartLevel both test the active difficulty's unlock byte.
// Expose only this mission for the duration of the synchronous menu callback.
static void BriefingCallback(X86Context& ctx,uint8_t* base,bool select,void (*run)(X86Context&,uint8_t*)) {
    if(!coop::enabled() || !R32(kGame)) return run(ctx,base);
    int mission=briefing;
    // With no profile, Difficulty can invoke StartLevel directly before
    // the briefing is built. BLACK OPS is locked on a fresh profile.
    if(mission<0 && !select && coop::againstAllOdds()) {
        auto map=G<uint8_t>(R32(kGame)+0x2020c);
        for(int i=0;i<8;i++) if(coop::missionMaps[i]==map) mission=i;
    }
    if(mission<0 || mission>=8) return run(ctx,base);
    ApplyHostDifficulty();
    auto difficulty=coop::nativeSkill(coop::difficulty());
    if(difficulty>=4) return run(ctx,base);
    auto flag=0x2d0d9e+32*(difficulty*8+mission);
    auto old=G<uint8_t>(flag);
    G<uint8_t>(flag)=1;
    if(select) {
        const char index[]={char('0'+briefing),0};
        W32(ctx.esp+4,flash::Text(index));
    }
    run(ctx,base);
    G<uint8_t>(flag)=old;
}
X86_EXTERN_FUNC(__imp__sub_0011B890);
X86_FUNC(sub_0011B890) { BriefingCallback(ctx,base,true,__imp__sub_0011B890); }
X86_EXTERN_FUNC(__imp__sub_00124CF0);
X86_FUNC(sub_00124CF0) { BriefingCallback(ctx,base,false,__imp__sub_00124CF0); }

// ebp the front end, after the cursor's input and before the Flash player runs the page's script
void ExitMenu(X86Context& ctx, uint8_t*) {
    X86Context saved = ctx;
    // 0x124374 consumes pending page requests. Reject only attract movies
    // from the title while the co-op controls own it, before the fade starts.
    auto ui=ctx.ebp;
    // On return from Results the stock Continue button is live before
    // TextAnim creates the co-op rows. Consume input even on frames where
    // Tick cannot access Flash yet. NativeLobby clears autoLobby on focus.
    auto page=static_cast<const char*>(HostPtr(ui+kPageName));
    if((autoLobby || updates::reviewing()) && FindTitleMenu(page)) W32(ui+kMenuInput,kNoInput);
    // This mode has no single-player profile slot to save. Only redirect
    // the post-results save question. Never answer a storage dialog.
    if(coop::againstAllOdds() && briefing>=0 && nativeResult && R32(ui+kPageAsked)==1 &&
       HasPrefix(static_cast<const char*>(HostPtr(ui+kPageName)),"ResultsScreen") &&
       HasPrefix(static_cast<const char*>(HostPtr(ui+kTargetPage)),"memcardmessage"))
        std::memcpy(HostPtr(ui+kTargetPage),"MissionModeSelect",sizeof("MissionModeSelect"));
    // Without a profile, Start normally skips the briefing altogether.
    // Enter the same native map screen as a player with an existing save.
    if(coop::enabled() && lobbyOpen && briefing>=0 && launchUntil>GetTickCount64() &&
       R32(ui+kPageAsked)==1 && HasPrefix(static_cast<const char*>(HostPtr(ui+kPageName)),"blacktitlemenu2") &&
       HasPrefix(static_cast<const char*>(HostPtr(ui+kTargetPage)),"Difficulty"))
        std::memcpy(HostPtr(ui+kTargetPage),"MissionModeSelect",sizeof("MissionModeSelect"));
    if((updates::reviewing() || (lobbyOpen && !launchUntil && briefing<0)) && R32(ui+kPageAsked)==1 &&
       FindTitleMenu(static_cast<const char*>(HostPtr(ui+kPageName))) &&
       HasPrefix(static_cast<const char*>(HostPtr(ui+kTargetPage)),"FMVPlayer")) {
        W32(ui+kPageAsked,0);
        G<uint8_t>(ui+kTargetPage)=0;
    }
    Tick(ctx, ctx.ebp);
    ctx = saved;
}

// the Flash sound callback 0x11A610, before it plays the id
void ExitMenuSounds(X86Context& ctx, uint8_t*) {
    uint32_t ui = R32(kUi);
    const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
    if (!HasPrefix(page, kConfirmPage) || !InFrontEnd()) return;
    uint32_t arg = ctx.esp + kSoundArg;
    uint32_t id = R32(arg);
    if (id >= 1 && id <= std::size(kFrontEndSound)) W32(arg, kFrontEndSound[id - 1]);
}
