// Frame rate (top left) and the main menu watermark, drawn by the game in its small font over the finished frame.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

#include "app/app.h"
#include "common/aspect.h"
#include "common/menu.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/coop.h"
#include "xdk/hle.h"
#include "xdk/layout.h"

using namespace kernel;
using namespace layout;
using flash::kClipNext;
using flash::kClipX;
using flash::kClipY;

namespace {

// the game's 2D layer: Text(font, wide text, x, y, size, rgba floats), viewport pixels from the top left
constexpr uint32_t kBegin = 0xD99A0;
constexpr uint32_t kText = 0xD9600;
constexpr uint32_t kFlush = 0xD4C50;
constexpr uint32_t kEnd = 0xD3740;
constexpr uint32_t kApplyStates = 0x29EF0;
constexpr uint32_t kQuads = 0x2F3710;
constexpr uint32_t kTexture = 0x56EF30;
constexpr uint32_t kFont = 0x2F433C;  // the small font

// on a frame 480 high
constexpr float kSize = 15;
constexpr float kMargin = 8;
constexpr float kGrey = 186 / 255.0f;  // the HUD's text

// as SCDA: at rest it ends 80 in from the right, on the row of the menu's button legend
constexpr char kWatermark[] = "XBE Recomp V3";
constexpr float kWatermarkRight = 80;
constexpr float kWatermarkTop = 427;
// the page's Main slides its legend in from the right and back out; x is the confirm prompt's at rest (frame 29)
struct TitlePage {
    const char* name;
    float legend_rest_x;
};
// longest name first, they are compared by prefix
constexpr TitlePage kTitlePages[] = {{"BlackTitleMenu2", -44.0f}, {"BlackTitleMenu", -53.5f}};

struct View {
    float unit;    // viewport pixels per line of a 480 frame
    float narrow;  // a wide frame is shown stretched: glyphs are drawn narrower by as much
};

// the glyph 0xD9600 draws for a code
uint32_t Glyph(uint32_t font, uint16_t code) {
    uint32_t glyph = R32(font + kFontGlyphs + (code & 0x7F) * 4);
    uint32_t last = R32(font + kFontLastGlyph);
    while (G<uint16_t>(glyph + kGlyphCode) != code && glyph != last) glyph += kGlyphSize;
    return glyph;
}

// in lines of a 480 frame, at kSize
float TextWidth(uint32_t font, const char* text) {
    float advance = 0;
    for (const char* c = text; *c; c++) advance += G<float>(Glyph(font, uint8_t(*c)) + kGlyphAdvance);
    return advance * G<float>(font + kFontScale) * kSize;
}

// x and y in lines of a 480 frame from the output's top left
struct Tint { float r,g,b,a=1; };
void DrawText(X86Context& ctx, uint32_t font, const View& view, const char* text, float x, float y, bool shadow,
              float size=kSize,Tint tint={kGrey,kGrey,kGrey}) {
    static const uint32_t block = mem::AllocSystem(0x60);
    uint32_t colour = block;
    uint32_t chars = block + 0x10;
    int n = std::min(int(std::strlen(text)), 31);
    for (int i = 0; i <= n; i++) G<uint16_t>(chars + i * 2) = i < n ? uint8_t(text[i]) : 0;
    for (int s = shadow; s >= 0; s--) {
        Tint ink=s ? Tint{0,0,0} : tint;
        std::memcpy(HostPtr(colour),&ink,sizeof(ink));
        float px = (x + s) * view.unit * view.narrow;
        float py = (y + s) * view.unit;
        CallGuest(ctx, kText, {font, chars, std::bit_cast<uint32_t>(px), std::bit_cast<uint32_t>(py),
                               std::bit_cast<uint32_t>(size * view.unit), colour});
    }
}

// The USA HUD batches four 24-byte vertices per glyph at D6C93.
// Sample the solid centre of the font's I for the slanted HUD strips.
// Reserve through Text so texture changes and batch flushes stay native.
static void Strip(X86Context& ctx,uint32_t font,const View& view,float mid,float x,float y,float w,float h,float slope,Tint color) {
    DrawText(ctx,font,view,"I",mid,y,false,kSize,color);
    auto count=R32(kQuads);
    if(count<4 || count>256 || count%4) return;
    auto q=0x563120u+(count-4)*24;
    float u=(G<float>(q+8)+G<float>(q+56))*.5f;
    float v=(G<float>(q+12)+G<float>(q+60))*.5f;
    for(unsigned i=0;i<4;i++) {
        bool lower=i==1 || i==2;
        auto vertex=q+24*i;
        G<float>(vertex)=(mid+x+(i>=2?w:0)-(lower?slope:0))*view.unit*view.narrow;
        G<float>(vertex+4)=(y+(lower?h:0))*view.unit;
        G<float>(vertex+8)=u;
        G<float>(vertex+12)=v;
    }
}
static void DrawAligned(X86Context& ctx,uint32_t font,const View& view,const char* line,
                        float anchor,float y,float size,Tint ink,float align) {
    // The native renderer adds spacing beyond the glyph advances.
    // Keep aligned lines in one batch and use the actual visible bounds.
    if(align && R32(kQuads)+8*std::strlen(line)>256) CallGuest(ctx,kFlush,{});
    unsigned first=R32(kQuads);
    DrawText(ctx,font,view,line,anchor,y,true,size,ink);
    unsigned end=R32(kQuads);
    if(!align || end<=first || end>256) return;
    auto vx=[](unsigned i)->float& {return G<float>(0x563120u+24*i);};
    float left=vx(first),right=left;
    for(unsigned i=first;i<end;i++) {
        left=std::min(left,vx(i));
        right=std::max(right,vx(i));
    }
    float shift=(anchor)*view.unit*view.narrow-(left+(right-left)*align);
    for(unsigned i=first;i<end;i++) vx(i)+=shift;
}
static void DrawLink(X86Context& ctx,uint32_t font,const View& view,float mid,app::LinkHud hud) {
    using Mode=app::LinkNotice;
    constexpr Tint gold{.80f,.68f,.37f},white{.85f,.85f,.82f},grey{.58f,.58f,.55f};
    constexpr Tint black{0,0,0,.86f};
    auto strip=[&](float x,float y,float w,float h,float slope,Tint color) {
        Strip(ctx,font,view,mid,x,y,w,h,slope,color);
    };
    auto text=[&](const char* line,float x,float y,float size,Tint ink,float align=0.f) {
        DrawAligned(ctx,font,view,line,mid+x,y,size,ink,align);
    };
    if(coop::pausePage() && hud.mode==Mode::None) return;
    if(hud.mode==Mode::None && !coop::showingScores()) {
        const char* suffix="TO HEAL SQUADMATE";
        const bool keyboard=input::KeyboardActive();
        if(keyboard || coop::packLayout().onY) {
            // Native Y glyph from the game's pickup prompt table.
            auto key=keyboard?input::ButtonKey(9):std::string("\xB0");
            if(key.empty()) return;
            auto label="HOLD "+key;
            float x=(TextWidth(font,label.c_str())-TextWidth(font,suffix))*.5f;
            text(label.c_str(),x-4,265,kSize,white,1);
            text(suffix,x+4,265,kSize,white);
            return;
        }
        const std::string label="HOLD";
        float x=(TextWidth(font,label.c_str())-TextWidth(font,suffix))*.5f;
        text(label.c_str(),x-14,265,kSize,white,1);
        text(suffix,x+14,265,kSize,white);
        // D-pad with the lower arm highlighted.
        strip(x-4,263,8,20,0,black);
        strip(x-10,269,20,8,0,black);
        strip(x-3,264,6,18,0,white);
        strip(x-9,270,18,6,0,white);
        strip(x-3,275,6,7,0,gold);
        for(int i=0;i<3;i++) strip(x-2.5f+i,277+i,5-2*i,1,0,black);
        return;
    }
    if(hud.mode==Mode::None && coop::showingScores()) {
        auto board=coop::scores();
        strip(-211,145,450,212,28,black);
        strip(-211,145,450,2,0,gold);
        text("CO-OP", -190,155,20,white);
        text("SQUAD", -190,187,14,gold);
        text("KILLS", -34,187,12,gold,1);
        text("DEATHS", 30,187,12,gold,1);
        text("LEFT", 96,187,12,gold,1);
        text("PING", 185,187,12,gold,1);
        strip(-191,207,379,1,0,grey);
        for(int i=0;i<4;i++) {
            float y=214+26*i;
            char line[32];
            bool online=board.mask&(1u<<i) || i+1==coop::seat();
            auto ink=i+1==coop::seat()?gold:online?white:grey;
            std::snprintf(line,sizeof line,"%s%s",coop::playerName(i+1).c_str(),!online?"   OFFLINE":i==0?"   HOST":i+1==coop::seat()?"   YOU":"");
            text(line,-190,y,12,ink);
            auto row=board.seats[i];
            std::snprintf(line,sizeof line,"%u",row.kills); text(line,-34,y,14,ink,1);
            std::snprintf(line,sizeof line,"%u",row.deaths); text(line,30,y,14,ink,1);
            unsigned limit=coop::respawnLimit();
            if(!online || !limit) std::snprintf(line,sizeof line,"%s",online?"INF":"-");
            else std::snprintf(line,sizeof line,"%u",limit-std::min(limit,row.respawnsUsed));
            text(line,96,y,14,ink,1);
            if(online && (i==0 || row.ping)) std::snprintf(line,sizeof line,"%u MS",row.ping);
            else std::snprintf(line,sizeof line,"-");
            text(line,185,y,15,ink,1);
        }
        strip(-191,322,379,1,0,grey);
        text(coop::respawnLimit()?"LEFT = RESPAWNS REMAINING":"UNLIMITED RESPAWNS",0,330,12,gold,.5f);
        return;
    }
    if(hud.mode==Mode::Restored || hud.mode==Mode::Hidden) {
        bool back=hud.mode==Mode::Restored;
        float w=back?242.f:282.f;
        strip(8-w/2,70,w,29,16,black);
        strip(8-w/2,70,w,1,1,gold);
        text(back?"CONNECTION RESTORED":"ENTER / START   RECONNECT",0,77,15,back?Tint{.48f,.81f,.37f}:gold,.5f);
        return;
    }
    strip(-188,162,403,151,27,black);
    strip(-188,162,403,2,0,gold);
    for(int i=0;i<10;i++) strip(142+i*6,170,3,10,6,gold);
    text("CO-OP", -174,174,15,gold);
    text("CONNECTION LOST",-176,196,26,white);
    strip(-177,230,354,1,0,grey);
    char line[32];
    std::snprintf(line,sizeof line,"%s    ROOM %u",coop::playerName(hud.seat).c_str(),hud.room);
    text(line,-177,239,12,white);
    std::snprintf(line,sizeof line,"%02u:%02u OFFLINE",hud.seconds/60,hud.seconds%60);
    text(line,173,239,15,grey,1);
    std::snprintf(line,sizeof line,"RECONNECTING    ATTEMPT %u",hud.attempts);
    text(line,-178,259,14,grey);
    strip(-199,280,390,1,0,gold);
    if(hud.hover) strip(hud.hover==1?-196.f:36.f,282,hud.hover==1?225.f:149.f,27,6,{.5f,.41f,.2f,.5f});
    text(hud.mode==Mode::Retry?"RETRYING...":"ENTER / A   RETRY NOW",-181,288,15,hud.hover==2?white:gold);
    text("ESC / B   HIDE",166,288,15,hud.hover==2?gold:white,1);
}

const TitlePage* CurrentTitlePage() {
    uint32_t ui = R32(kUi);
    if (!ui) return nullptr;
    const char* name = static_cast<const char*>(HostPtr(ui + kPageName));
    for (const TitlePage& page : kTitlePages)
        if (_strnicmp(name, page.name, std::strlen(page.name)) == 0) return &page;
    return nullptr;
}

uint32_t Child(uint32_t clip, const char* name) {
    int left = 4096;
    for (uint32_t child = flash::FirstChild(clip); child && left; child = R32(child + kClipNext), left--)
        if (flash::IsClip(child) && _stricmp(flash::Name(child), name) == 0) return child;
    return 0;
}

// a prompt is a clip of a "Button" icon and a "Text"; the lowest one confirms
uint32_t ConfirmPrompt(uint32_t main) {
    uint32_t found = 0;
    int left = 4096;
    for (uint32_t child = flash::FirstChild(main); child && left; child = R32(child + kClipNext), left--) {
        if (!flash::IsClip(child) || !Child(child, "Button") || !Child(child, "Text")) continue;
        if (!found || G<float>(child + kClipY) > G<float>(found + kClipY)) found = child;
    }
    return found;
}

// how far the legend is from its rest, in lines of a 480 frame like a stage pixel; none while the page has no legend
std::optional<float> LegendSlide(const TitlePage& page) {
    uint32_t prompt = ConfirmPrompt(Child(flash::Level(flash::kMenuLevel), "Main"));
    if (!prompt) return std::nullopt;
    return G<float>(prompt + kClipX) - page.legend_rest_x;
}

}  // namespace

bool CoopMenuEffects(unsigned& elapsed,int& total,int& visible,int& first);

// Match the Options subtitle sweep without restarting the title movie
// (which would reset focus and the co-op lobby). The lettering stays in Flash.
static void DrawCoopEffects(X86Context& ctx,uint32_t font,const View& view,float mid) {
    unsigned ms;
    int total,visible,first;
    if(!CoopMenuEffects(ms,total,visible,first)) return;
    auto box=[&](float x,float y,float w,float h,float opacity) {
        if(opacity>0) Strip(ctx,font,view,mid,x,y,w,h,0,{.94f,.96f,.96f,opacity});
    };
    if(ms<600) {
        float t=float(ms);
        float head=std::clamp((t-45)/240.f,0.f,1.f);
        if(t<285) {
            for(int i=0;i<9;i++) {
                float age=head*9-i;
                if(age>=0 && age<5) box(-40+i*33,77,13+20*head,32,1-age*.2f);
            }
        } else box(-40,77,297,32,.69f*std::max(0.f,1-(t-285)/175));
        float fade=std::min(1.f,(600-t)/90);
        box(-44+300*head,64,2,10,fade);
        box(-42+286*head,114,10,2,fade);
    }
    if(visible>0 && total>visible) {
        float height=visible*25.f-4;
        float thumb=std::max(8.f,height*visible/total);
        box(217,145,2,height,.24f);
        box(216,145+(height-thumb)*first/(total-visible),4,thumb,.91f);
    }
}

// D3DVIEWPORT8
constexpr uint32_t kViewportWidth = 8;
constexpr uint32_t kViewportHeight = 12;

// the back buffer is the target here, the frame is shown next
void DrawOverlay(X86Context& ctx, uint8_t*) {
    uint32_t font = R32(kFont);
    uint32_t viewport = SYM(D3D_Device) + XDK_CDevice_Viewport;
    float w = float(R32(viewport + kViewportWidth));
    float h = float(R32(viewport + kViewportHeight));
    bool fps = game::Opt().fps_counter;
    const TitlePage* title = CurrentTitlePage();
    std::optional<float> slide = title ? LegendSlide(*title) : std::nullopt;
    bool watermark = slide.has_value();
    if (!(fps || watermark || coop::enabled()) || !font || !(h > 0)) return;
    View view{h / 480, w / h / game::Aspect()};
    float& width = G<float>(font + kFontScale);
    float game_width = width;
    float output_width = game::Aspect() * 480;
    float watermark_x = output_width - kWatermarkRight - TextWidth(font, kWatermark) + slide.value_or(0.0f);
    CallGuest(ctx, kBegin, {});
    width = game_width * view.narrow;
    if (fps) {
        char text[32];
        std::snprintf(text, sizeof text, "FPS: %.1f", double(game::g_fps.load()));
        DrawText(ctx, font, view, text, kMargin, kMargin, true);
    }
    if (coop::enabled() && !title) {
        auto hud=app::ReconnectHud();
        bool dialog=coop::pausePage() || hud.mode==app::LinkNotice::Lost || hud.mode==app::LinkNotice::Retry;
        coop::Marker marker[4]{};
        if(!dialog) DrawText(ctx, font, view, coop::status(marker), kMargin, 26, true);
        if(!dialog && coop::spectating()) {
            char prompt[48];
            if(coop::spawnPrompt(prompt)) {
                // The game's A-button glyph is U+00B2. DrawText widens each byte.
                const char* action=input::KeyboardActive()?"PRESS ENTER":"PRESS \xB2";
                float split=(output_width+TextWidth(font,action)-TextWidth(font,prompt))*.5f;
                constexpr Tint ink{kGrey,kGrey,kGrey};
                DrawAligned(ctx,font,view,action,split-4,420,kSize,ink,1);
                DrawAligned(ctx,font,view,prompt,split+4,420,kSize,ink,0);
            } else {
                DrawText(ctx,font,view,prompt,(output_width-TextWidth(font,prompt))*.5f,420,true);
            }
            const char* cycle=input::KeyboardActive()?"LEFT / RIGHT ARROWS TO CYCLE":"D-PAD LEFT / RIGHT TO CYCLE";
            if(!coop::selfOrbit()) DrawText(ctx,font,view,cycle,(output_width-TextWidth(font,cycle))*.5f,442,true);
        }
        for(int i=0;i<4;i++) if(marker[i].visible){
            auto label=coop::playerName(i+1);
            if(marker[i].firing) label+='*';
            float x=marker[i].x*output_width,y=marker[i].y*480;
            DrawAligned(ctx,font,view,label.c_str(),x,y-12,kSize,{kGrey,kGrey,kGrey},.5f);
            if(auto ticks=coop::healthSegments(marker[i].vitality)) {
                Tint ink=coop::criticalHealth(ticks)?Tint{.90f,.08f,.04f}:Tint{.15f,.68f,.18f};
                // Quantize the whole meter once. Fractional tick pitch made
                // adjacent diagonals alternate in weight as the marker moved.
                const float sx=view.unit*view.narrow, sy=view.unit;
                const float pitch=std::max(3.f,std::round(2.5f*sx));
                const float gap=std::max(1.f,std::round(pitch*.28f));
                const float height=std::max(2.f,std::round(1.5f*sy));
                const float slope=std::round(height*.5f);
                // Pair health ticks to halve the width without blurring the gaps.
                const float span=pitch*(coop::HealthSegments/2)-gap;
                const float left=std::round(x*sx-(span-slope)*.5f);
                const float top=std::round((y+6)*sy);
                const float pad=std::max(1.f,std::round(.5f*sy));
                Strip(ctx,font,view,left/sx,-pad/sx,(top-pad)/sy,
                      (span+2*pad)/sx,(height+2*pad)/sy,slope/sx,{0,0,0,.85f});
                for(unsigned tick=0;tick<ticks;tick+=2) {
                    float width=pitch-gap;
                    if(tick+1==ticks) width=std::round(width*.5f);
                    Strip(ctx,font,view,left/sx,(tick/2)*pitch/sx,top/sy,
                          width/sx,height/sy,slope/sx,ink);
                }
                // Divide the full meter into three pixel-aligned pack slots.
                float start=std::round(x*sx-span*.5f);
                float line=std::max(1.f,std::round(sy*.65f));
                for(unsigned k=0;k<marker[i].packs;k++){
                    float a=std::round(k*(span+2*pad)/3.f);
                    float b=std::round((k+1)*(span+2*pad)/3.f)-2*pad;
                    Strip(ctx,font,view,start/sx,a/sx,(top+height+2*pad)/sy,
                          (b-a)/sx,line/sy,0,{1,1,1,1});
                }
            }
        }
        if(!dialog && !coop::showingScores() && coop::inMission()) {
            char pickup[32]{};
            if(coop::collectibleNotice(pickup)) {
                const char* heading="SECONDARY OBJECTIVE";
                DrawText(ctx,font,view,heading,(output_width-TextWidth(font,heading))*.5f,340,true,kSize,{.46f,.78f,.51f});
                DrawText(ctx,font,view,pickup,(output_width-TextWidth(font,pickup))*.5f,360,true);
            }
            auto chat=coop::chatView();
            for(int i=0;i<4;i++) if(chat.lines[i][0])
                DrawText(ctx,font,view,chat.lines[i],18,310+i*17,true,13,chat.healed[i]?Tint{.32f,.94f,.42f}:chat.down[i]?Tint{1.f,.18f,.14f}:Tint{.97f,.97f,.91f});
            if(chat.editing) {
                char line[32];
                std::snprintf(line,sizeof line,"> %.27s_",chat.draft);
                DrawText(ctx,font,view,line,18,384,true,15,{1,.83f,.35f});
                DrawText(ctx,font,view,"ENTER SEND   ESC CANCEL",18,405,true,11);
            }
        }
        bool heal=coop::healPrompt() && coop::inMission() && !coop::spectating() && !coop::typing() && !app::MenuOpen();
        if(heal || coop::pausePage() || hud.mode!=app::LinkNotice::None || coop::showingScores()) DrawLink(ctx,font,view,output_width*.5f,hud);
    }
    if (watermark) DrawCoopEffects(ctx,font,view,output_width*.5f+slide.value_or(0.f));
    if (watermark) DrawText(ctx, font, view, kWatermark, watermark_x, kWatermarkTop, false);
    width = game_width;
    if (R32(kQuads)) CallGuest(ctx, kFlush, {});
    CallGuest(ctx, kEnd, {});
    W32(kTexture, 0);
    CallGuest(ctx, kApplyStates, {});
}
