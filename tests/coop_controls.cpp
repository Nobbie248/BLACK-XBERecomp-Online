// Exercise the game's binder and pad translation without taking window focus
// or writing settings. Use US positions regardless of the test PC's layout.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <cstdio>

static int heldKey;
static bool editing;
#define GetForegroundWindow() ((HWND)1)
#define GetAsyncKeyState(k) ((k)==heldKey?-1:0)
#define MapVirtualKeyExW(scan,mode,layout) 0u
#include "common/mouse_keyboard.cpp"

namespace game {
Options& Opt() { static Options o; return o; }
}
namespace app {
void Save() {}
bool MenuOpen() { return false; }
Renderer DefaultRenderer() { return {}; }
Settings& Get() { static Settings s; return s; }
Mode Output() { return {}; }
}
namespace coop {
bool typing() { return editing; }
bool allowed(MovementRule rule,bool) { return rule==Lean; }
}

int main() {
    using namespace input;
    g_hwnd=(HWND)1;
    LoadBindings();
    Pad pad{};
    g_take_ms=NowMs();
    heldKey='Q';
    Keyboard(pad);
    assert(Lean()==-1);
    editing=true;
    assert(!Lean());
    heldKey='E';
    Keyboard(pad);
    assert(!Lean());
    editing=false;
    Keyboard(pad);
    assert(!Lean());
    heldKey=0;
    Keyboard(pad);
    heldKey='E';
    Keyboard(pad);
    assert(Lean()==1);
    puts("PASS chat blocks both lean directions until release");

    constexpr auto pack=HostAction("health_pack");
    assert(HealthPackKeys()=="H");
    Bind(pack,'K');
    assert(HealthPackKeys()=="K");
    for(bool onY:{false,true}) {
        heldKey='K';
        pad={};
        Keyboard(pad,false,onY);
        assert(coop::PackLayout{onY}.read(pad,true));
        heldKey='H';
        pad={};
        Keyboard(pad,false,onY);
        assert(!coop::PackLayout{onY}.read(pad,true));
    }
    Bind(pack,VK_XBUTTON1,1);
    assert(HealthPackKeys()=="K / MOUSE4");
    LoadBindings();
    assert(HealthPackKeys()=="K / MOUSE4");
    Unbind(pack);
    assert(HealthPackKeys().empty());
    puts("PASS heal prompt follows primary and alternate bindings across both controller presets");

    using Edit=CoopNameEditor;
    coopName.begin("OLD");
    coopName.act(Edit::SelectAll);
    for(char c:std::string("zaZ  901-_y!")) coopName.type(c);
    assert(coopName.read().text=="ZAZ  901-_Y_");
    heldKey=VK_SPACE;
    pad={};
    Keyboard(pad);
    assert(!pad.analog[0] && TextInputBusy());
    coopName.act(Edit::Accept);
    coopName.type('Q');
    auto saved=coopName.read();
    assert(saved.result==Edit::Saved && saved.text=="ZAZ 901-_Y" && !TextInputBusy());
    puts("PASS co-op names keep typed order and spaces without activating menu shortcuts");

    coopName.begin("0123456789AB");
    coopName.type('C');
    coopName.act(Edit::Home);
    coopName.act(Edit::Backspace);
    coopName.act(Edit::Right);
    coopName.act(Edit::Delete);
    coopName.type('X');
    coopName.act(Edit::End);
    coopName.act(Edit::Left);
    coopName.act(Edit::Backspace);
    assert(coopName.read().text=="0X23456789_B");
    coopName.act(Edit::Cancel);
    coopName.act(Edit::Accept);
    assert(coopName.read().result==Edit::Discarded);
    coopName.begin("TEST");
    coopName.act(Edit::SelectAll);
    coopName.act(Edit::Delete);
    coopName.act(Edit::Accept);
    assert(coopName.read().text.empty());
    puts("PASS co-op name editing, length limit, cancel and clearing the saved name");
}
