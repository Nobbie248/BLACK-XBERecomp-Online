#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "game/coop.h"
#include "app/panel.h"
#include "audio/audio.h"
#include "sound/peer.h"
#include "common/menu.h"
#include "common/coop_name.h"
#include "common/updates.h"
#include "common/menu_font.h"
#include "common/monitor.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"

namespace game {

namespace {

static std::atomic<unsigned> menuPress{};
static std::atomic<ULONGLONG> chatClosed{};
static std::atomic<int> chatRelease{};
constexpr uint32_t kHostApplyDisplay = WM_APP + 1;  // main.cpp's kApplyDisplay
constexpr intptr_t kKeyWasDown = 1 << 30;  // WM_KEYDOWN lParam: a held key's repeat

// the game's menus have their own cursor, play none
HCURSOR WindowCursor() {
    if (input::CursorShown()) return static_cast<HCURSOR>(app::CursorImage());
    return nullptr;
}

// The panel only knows F10: the key bound to it goes there as F10, an F10 bound to something else doesn't. Escape
// answers a key capture instead
uintptr_t PanelKey(uintptr_t wp) {
    if (input::PanelKey(int(wp))) return VK_F10;
    return wp == VK_F10 || (wp == VK_ESCAPE && app::Capturing()) ? 0 : wp;
}

// the panel's keys and the mouse; F3 and the display mode stay with the host
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    using namespace app;
    if(input::coopName.active() && !MenuOpen()) {
        using Edit=input::CoopNameEditor;
        if(msg==WM_KILLFOCUS) input::coopName.act(Edit::Accept);
        if(msg==WM_CHAR) {
            if(wp==1) input::coopName.act(Edit::SelectAll); // Ctrl+A
            else input::coopName.type(unsigned(wp));
            *result=0;
            return true;
        }
        if(msg==WM_KEYDOWN) {
            switch(wp) {
            case VK_LEFT: input::coopName.act(Edit::Left); break;
            case VK_RIGHT: input::coopName.act(Edit::Right); break;
            case VK_HOME: input::coopName.act(Edit::Home); break;
            case VK_END: input::coopName.act(Edit::End); break;
            case VK_DELETE: input::coopName.act(Edit::Delete); break;
            case VK_BACK: input::coopName.act(Edit::Backspace); break;
            case VK_RETURN: if(!(lp&kKeyWasDown)) input::coopName.act(Edit::Accept); break;
            case VK_ESCAPE: if(!(lp&kKeyWasDown)) input::coopName.act(Edit::Cancel); break;
            }
            *result=0;
            return true;
        }
    }
    if(msg==WM_KEYDOWN && input::versusSettings && !MenuOpen() && !input::coopName.active() &&
       (wp==VK_LEFT || wp==VK_RIGHT || wp=='A' || wp=='D')) {
        input::versusStep=(wp==VK_LEFT || wp=='A')?-1:1;
        *result=0;
        return true;
    }
    bool key = msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP;
    const bool overlay = MenuOpen() && !panel::IsOpen();
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) &&
        ((overlay && wp == VK_ESCAPE) || ((overlay || coop::typing()) && input::PanelKey(int(wp))))) {
        if (!(lp & kKeyWasDown)) {
            if (updates::reviewing()) updates::closeReview();
            else ReconnectInput(false, true);
        }
        *result = 0;
        return true;
    }
    if (panel::Message(hwnd, msg, key ? PanelKey(wp) : wp, lp, result)) return true;
    switch (msg) {
        case WM_CREATE:
            UpdateSplashMonitor();
            UpdateWindowMonitor(hwnd);
            break;
        case kHostApplyDisplay:
            UpdateWindowMonitor(hwnd);
            break;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if(msg==WM_KEYDOWN && !MenuOpen() && coop::seat() &&
               (coop::typing() || (wp=='Y' && !(lp&kKeyWasDown) &&
                !input::TextInputBusy()))) {
                menuPress=0;
                if(wp==VK_RETURN || wp==VK_ESCAPE) {
                    chatRelease=int(wp);
                    chatClosed=GetTickCount64()+200;
                }
                if(!coop::typing() || wp==VK_RETURN || wp==VK_ESCAPE || wp==VK_BACK) {
                    if(!(lp&kKeyWasDown) || wp==VK_BACK) coop::chatKey(int(wp));
                } else {
                    BYTE keys[256]{}; WCHAR chars[4]{};
                    if(GetKeyboardState(keys) && ToUnicode(UINT(wp),UINT(lp>>16)&255,keys,chars,4,4)==1 &&
                       chars[0]>=32 && chars[0]<=126) coop::chatKey(int(chars[0]));
                }
                *result=0;return true;
            }
            if(msg==WM_KEYDOWN && coop::pausePage() && !MenuOpen() &&
               (wp==VK_RETURN || wp==VK_ESCAPE || wp==VK_UP || wp==VK_DOWN)) {
                if(!(lp&kKeyWasDown)) menuPress=unsigned(wp);
                *result=0;return true;
            }
            // Catch short Enter taps between pad polls and ignore key repeats.
            if (msg == WM_KEYDOWN && wp == VK_RETURN && !MenuOpen() && coop::spectating()) {
                if (!(lp & kKeyWasDown)) coop::requestRespawn();
                *result = 0;
                return true;
            }
            if (!(lp & kKeyWasDown) && !MenuOpen() && input::HudKey(int(wp))) {
                g_hide_hud = !g_hide_hud;
                *result = 0;
                return true;
            }
            if (!(lp & kKeyWasDown) && !MenuOpen() && input::TexturesKey(int(wp))) {
                ToggleTextureReplacement();
                *result = 0;
                return true;
            }
            break;
        case WM_SYSCOMMAND:
            // a bound Alt must not open the window menu
            if ((wp & 0xFFF0) == SC_KEYMENU) {
                *result = 0;
                return true;
            }
            break;
        case WM_CHAR:
            if(!coop::typing()) input::OnChar(unsigned(wp));
            break;
        case WM_INPUT:
            input::OnRawInput(reinterpret_cast<void*>(lp));
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) input::ReleaseCursor();
            break;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && !MenuOpen()) {
                SetCursor(WindowCursor());
                *result = TRUE;
                return true;
            }
            break;
    }
    return false;
}

// A pad that has not reported yet can read its triggers half pressed (Proton, Steam Deck): fire held.
// A trigger counts once seen released.
void UpdateTriggerRest(int port, input::Pad& pad) {
    constexpr uint8_t kReleased = 0x20;
    constexpr int kLeftTrigger = 6;
    static std::atomic<uint8_t> rested[4];  // bit 0 left trigger, bit 1 right
    if (port < 0 || port > 3) return;
    if (!pad.connected) {
        rested[port] = 0;
        return;
    }
    for (int t = 0; t < 2; t++) {
        uint8_t& value = pad.analog[kLeftTrigger + t];
        uint8_t bit = uint8_t(1u << t);
        if (value <= kReleased) rested[port] |= bit;
        if (rested[port] & bit) continue;
        value = 0;
    }
}

// port 0 has the keyboard; the game sees no input while the panel is open
constexpr float kStickMax = 32767.0f;

// The game drops a stick axis inside its own dead zone: the axis is moved so that zone starts where the chosen
// one does, the identity at the game's own
int16_t MoveDeadZone(int16_t value, float zone) {
    float v = std::min(std::fabs(float(value)) / kStickMax, 1.0f);
    if (v <= zone) return 0;
    float out = (kGameDeadZone + (v - zone) / (1.0f - zone) * (1.0f - kGameDeadZone)) * kStickMax;
    return int16_t(std::lround(value < 0 ? -out : out));
}

void ApplyDeadZone(input::Pad& pad, float zone) {
    if (zone <= 0.0f || zone == kGameDeadZone) return;
    for (int16_t* axis : {&pad.lx, &pad.ly, &pad.rx, &pad.ry}) *axis = MoveDeadZone(*axis, zone);
}

void Pad(int port, input::Pad& pad) {
    UpdateTriggerRest(port, pad);
    input::SeenPad(pad);
    if (port == 0) pad.connected = true;
    if (Opt().invert_controller_x) pad.rx = int16_t(-1 - pad.rx);  // not plain negation: -32768 has no positive
    ApplyDeadZone(pad, Opt().controller_dead_zone);
    if (!app::MenuOpen() || app::panel::IsOpen()) app::panel::Pad(port, pad);
    bool confirm=pad.analog[0]>64,back=pad.analog[1]>64;
    const auto pack = port==0 && coop::seat() && coop::inMission() && !coop::pausePage() &&
        !coop::endScreen() && !coop::spectating() ? coop::packLayout() : coop::PackLayout{};
    if (app::MenuOpen()) pad = input::Pad{.connected = pad.connected};
    else if (port == 0) input::Keyboard(pad, coop::spectating(), pack.onY);
    // Local integration harness. Read one virtual pad command from the test directory.
    static const char* script = std::getenv("BLACK_TEST_PAD");
    static bool manualPlay=false;
    if (port == 0 && script && !manualPlay) {
        static ULONGLONG next = 0;
        static int command = 0;
        auto now = GetTickCount64();
        if (now >= next) {
            next = now + 40;
            command = 0;
            if (FILE* f = std::fopen(script, "r")) {
                command = std::fgetc(f);
                std::fclose(f);
            }
        }
        // Release the launch harness permanently for interactive play.
        if (command == '!') manualPlay=true;
        else pad = input::Pad{.connected = true};
        if (command == 'A') pad.analog[0] = 255;
        if (command == 'B') pad.analog[1] = 255;
        if (command == 'S') pad.buttons = 16;
        if (command == 'T') pad.buttons = 32;
        if (command == 'D') pad.buttons = 2;
        if (command == 'C') pad.buttons = 64;
        if (command == 'G') pad.analog[6] = 255;
        if (command == 'F') pad.analog[7] = 255;
        if (command == 'W') pad.ly = 24000;
        if (command == 'V') { pad.ly = 32767; pad.analog[4] = 255; }
        if (command == 'I' || command == '[' || command == ']') pad.buttons |= 128;
        input::TestLean((command == 'Q' || command == '[') ? -1 : (command == 'Z' || command == ']') ? 1 : 0);
        if (command >= '1' && command <= '8' && std::getenv("BLACK_TEST_WALK")) {
            // Clockwise from forward, with constant stick magnitude.
            static constexpr short axis[]={0,13000,18400,13000,0,-13000,-18400,-13000};
            int i=command-'1';
            static constexpr short full[]={0,23170,32767,23170,0,-23170,-32767,-23170};
            auto stick=std::getenv("BLACK_TEST_RUN")?full:axis;
            pad.lx=stick[i];
            pad.ly=stick[(i+2)%8];
        }
        if (command == 'X') pad.analog[2] = 255;
        if (command == 'E') pad.buttons = 8;
        if (command == 'U') pad.ry = 18000;
        if (command == 'J') pad.ry = -18000;
        if (command == 'L') pad.rx = -18000;
        if (command == 'R') pad.rx = 18000;
    }
    if(port==0 && coop::enabled()) {
        static bool prevA=false,prevB=false,prevStart=false,blockA=false,blockB=false,blockStart=false;
        // Flash polls held keys independently of the window messages. A long
        // Enter or Esc used for chat must not start a match or leave the room.
        int release=chatRelease.load();
        if(release && GetAsyncKeyState(release)>=0) chatRelease.compare_exchange_strong(release,0);
        if(coop::typing() || chatRelease.load() || GetTickCount64()<chatClosed.load()) {
            menuPress=0;
            coop::packInput(false,false);
            coop::holdScores(false);
            pad=input::Pad{.connected=true};return;
        }
        confirm=confirm || pad.analog[0]>64;
        back=back || pad.analog[1]>64;
        bool start=(pad.buttons&16)!=0;
        bool panel=app::ReconnectInput(confirm && !prevA,back && !prevB,start && !prevStart);
        bool pressedStart=start&&!prevStart;
        prevA=confirm; prevB=back; prevStart=start;
        // Consume the whole button press, including frames after the dialog closes.
        blockA=confirm && (panel || blockA);
        blockB=back && (panel || blockB);
        blockStart=start && (panel || blockStart);
        bool play=coop::inMission() && !coop::endScreen() && !coop::spectating() &&
            !panel && !app::MenuOpen() && !coop::pausePage() && !pressedStart;
        coop::packInput(pack.read(pad,play),play);
        if(panel) {pad=input::Pad{.connected=true};return;}
        if(blockA) pad.analog[0]=0;
        if(blockB) pad.analog[1]=0;
        if(blockStart) pad.buttons &= ~16u;
        if(coop::endScreen()) {
            // Flash still needs confirm, back and directional navigation.
            unsigned directions=pad.buttons&15;
            if(pad.ly>16000) directions|=1;
            if(pad.ly<-16000) directions|=2;
            if(pad.lx<-16000) directions|=4;
            if(pad.lx>16000) directions|=8;
            auto a=pad.analog[0],b=pad.analog[1];
            pad=input::Pad{.connected=true};
            pad.buttons=directions;
            pad.analog[0]=a;pad.analog[1]=b;
            coop::holdScores(false);
            return;
        }
        bool scores=coop::inMission() && !coop::pausePage() && !app::MenuOpen() &&
                    ((pad.buttons&32) || (GetActiveWindow() && GetAsyncKeyState(VK_TAB)<0));
        coop::holdScores(scores);
        if(scores) pad.buttons &= ~32u;
        if(coop::inMission() && !app::MenuOpen() && !coop::pausePage() && pressedStart && !blockStart) {
            coop::setPausePage(true);
            blockStart=true;
            pad=input::Pad{.connected=true};return;
        }
        if(coop::pausePage()) {
            const auto key=menuPress.exchange(0);
            unsigned dirs=pad.buttons&15;
            if(pad.ly>16000 || key==VK_UP) dirs|=1;
            if(pad.ly<-16000 || key==VK_DOWN) dirs|=2;
            if(pad.lx<-16000) dirs|=4;
            if(pad.lx>16000) dirs|=8;
            auto a=pad.analog[0],b=pad.analog[1];
            pad=input::Pad{.connected=true};
            pad.buttons=dirs;
            pad.analog[0]=key==VK_RETURN?255:a;
            pad.analog[1]=(key==VK_ESCAPE || (pressedStart && !blockStart))?255:b;
            coop::holdScores(false);
            return;
        } else if(coop::spectating()) {
            coop::cyclePlayer((pad.buttons&4)!=0,(pad.buttons&8)!=0);
            coop::confirmRespawn(pad.analog[0]>64);
            auto x=pad.rx,y=pad.ry;
            pad=input::Pad{.connected=true};
            pad.rx=x; pad.ry=y;
            if(start && !blockStart) pad.buttons|=16;
        }
    }
}

// the vibration at the rumble intensity, none while the keyboard and mouse are in use
void Rumble(int port, uint16_t& left, uint16_t& right) {
    uint32_t percent = std::clamp(Opt().rumble_intensity, 10u, 200u);
    if (port == 0 && input::KeyboardActive()) percent = 0;
    left = uint16_t(std::min(left * percent / 100, 0xFFFFu));  // past 100% the motors saturate
    right = uint16_t(std::min(right * percent / 100, 0xFFFFu));
}

// the Windows display language when the game has it, else English
std::string SystemLanguage() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_FRENCH: return "fra";
        case LANG_GERMAN: return "deu";
        case LANG_ITALIAN: return "ita";
        case LANG_SPANISH: return "esp";
        default: return "int";
    }
}

float ReadFloat(const toml::table& t, const char* key, float fallback) {
    return float(t[key].value_or(double(fallback)));
}

bool g_settings_read = false;  // Load ran: there was a settings file

// what the options list cannot hold
void Load(const void* table) {
    const toml::table& t = *static_cast<const toml::table*>(table);
    Options& o = Opt();
    g_settings_read = true;
    app::Get().custom_textures = t["custom_textures"].value_or(kCustomTexturesDefault);
    o.monitor = t["monitor"].value_or(o.monitor);
    o.mouse_sensitivity = ReadFloat(t, "mouse_sensitivity", o.mouse_sensitivity);
    // absent in files from before the split: the one sensitivity they had
    o.mouse_vertical_sensitivity = ReadFloat(t, "mouse_vertical_sensitivity", o.mouse_sensitivity);
    o.aim_horizontal_sensitivity = ReadFloat(t, "aim_horizontal_sensitivity", o.aim_horizontal_sensitivity);
    o.aim_vertical_sensitivity = ReadFloat(t, "aim_vertical_sensitivity", o.aim_vertical_sensitivity);
    o.controller_sensitivity = ReadFloat(t, "controller_sensitivity", o.controller_sensitivity);
    o.controller_vertical_sensitivity = ReadFloat(t, "controller_vertical_sensitivity", o.controller_sensitivity);
    o.controller_aim_horizontal_sensitivity =
        ReadFloat(t, "controller_aim_horizontal_sensitivity", o.controller_aim_horizontal_sensitivity);
    o.controller_aim_vertical_sensitivity =
        ReadFloat(t, "controller_aim_vertical_sensitivity", o.controller_aim_vertical_sensitivity);
    o.controller_dead_zone = ReadFloat(t, "controller_dead_zone", o.controller_dead_zone);
    o.gyro.sensitivity = float(t["gyro_sensitivity"].value_or(double(o.gyro.sensitivity)));
    std::string language = t["language"].value_or(o.language);
    bool known = std::find(std::begin(kLanguages), std::end(kLanguages), language) != std::end(kLanguages);
    if (known || language == "auto") o.language = language;
    if (const toml::table* keys = t["keys"].as_table())
        for (auto&& [id, value] : *keys)
            if (auto v = value.value<std::string>()) o.keys[std::string(id.str())] = *v;
}

// after the settings load, before boot
void Init() {
    sound::InstallPeerMixer();
    if (!g_settings_read) {
        app::Get().custom_textures = kCustomTexturesDefault;
        app::Get().fps_cap = app::kFpsCapRefresh;
    }
    app::InitMenu();
    BootLanguage();  // latched before the panel can change the setting
    input::LoadBindings();
    audio::SetOutputMode(Opt().audio_output);
}

void Save(void* table) {
    toml::table& t = *static_cast<toml::table*>(table);
    const Options& o = Opt();
    t.insert("monitor", o.monitor);
    t.insert("mouse_sensitivity", double(o.mouse_sensitivity));
    t.insert("mouse_vertical_sensitivity", double(o.mouse_vertical_sensitivity));
    t.insert("aim_horizontal_sensitivity", double(o.aim_horizontal_sensitivity));
    t.insert("aim_vertical_sensitivity", double(o.aim_vertical_sensitivity));
    t.insert("controller_sensitivity", double(o.controller_sensitivity));
    t.insert("controller_vertical_sensitivity", double(o.controller_vertical_sensitivity));
    t.insert("controller_aim_horizontal_sensitivity", double(o.controller_aim_horizontal_sensitivity));
    t.insert("controller_aim_vertical_sensitivity", double(o.controller_aim_vertical_sensitivity));
    t.insert("controller_dead_zone", double(o.controller_dead_zone));
    t.insert("gyro_sensitivity", double(o.gyro.sensitivity));
    t.insert("language", o.language);
    toml::table keys;
    for (const auto& [id, value] : o.keys) keys.insert(id, value);
    t.insert("keys", keys);
}

}  // namespace

Options& Opt() {
    static Options o;
    return o;
}

std::string ResolveLanguage(const std::string& setting) { return setting == "auto" ? SystemLanguage() : setting; }

const std::string& BootLanguage() {
    static const std::string language = ResolveLanguage(Opt().language);
    return language;
}

}  // namespace game

const app::GameInfo app::kGame = {
    .title = L"Black - XBE Recomp",
    .short_title = L"Black",
    .name = L"Black",
    .log = "black",
    .settings = "black.toml",
    .splash = L"BlackLogo",
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with GlobData.bin and the "
               L"chars, data, export, language, levels, sound and videos folders beside it.",
    .images = {{"default.xbe", "Black"}},
    .options = {{"skip_intros", &game::Opt().skip_intros, nullptr},
                {"fps_counter", &game::Opt().fps_counter, nullptr},
                {"reload_blur", &game::Opt().reload_blur, nullptr},
                {"fmv_scale", nullptr, &game::Opt().fmv_scale},
                {"colour_blind", nullptr, &game::Opt().colour_blind},
                {"hdr_output", &game::Opt().hdr_output, nullptr},
                {"invert_mouse", &game::Opt().invert_mouse, nullptr},
                {"invert_mouse_x", &game::Opt().invert_mouse_x, nullptr},
                {"invert_controller_x", &game::Opt().invert_controller_x, nullptr},
                {"hold_aim", &game::Opt().hold_aim, nullptr},
                {"fov", nullptr, &game::Opt().fov},
                {"msaa", nullptr, &game::Opt().msaa},
                {"taa", &game::Opt().taa, nullptr},
                {"fsr", &game::Opt().fsr, nullptr},
                {"smaa", &game::Opt().smaa, nullptr},
                {"pause_on_focus_loss", &game::Opt().pause_on_focus_loss, nullptr},
                {"draw_distance", nullptr, &game::Opt().draw_distance},
                {"ambient_occlusion", nullptr, &game::Opt().ambient_occlusion},
                {"viewmodel_fov", nullptr, &game::Opt().viewmodel_fov},
                {"audio_output", nullptr, &game::Opt().audio_output},
                {"voice_volume", nullptr, &game::Opt().voice_volume},
                {"controller_hold_aim", &game::Opt().controller_hold_aim, nullptr},
                {"aim_assist", &game::Opt().aim_assist, nullptr},
                {"rumble_intensity", nullptr, &game::Opt().rumble_intensity},
                {"gyro_aiming", &game::Opt().gyro.enabled, nullptr},
                {"gyro_axis", nullptr, &game::Opt().gyro.axis},
                {"gyro_button", nullptr, &game::Opt().gyro.button},
                {"gyro_button_mode", nullptr, &game::Opt().gyro.button_mode},
                {"gyro_recenter_button", nullptr, &game::Opt().gyro.recenter_button},
                {"sprint", &game::Opt().sprint, nullptr},
                {"lean", &game::Opt().lean, nullptr},
                {"aim_down_sights", &game::Opt().aim_down_sights, nullptr},
                {"silver_weapons", &game::Opt().silver_weapons, nullptr},
                {"menu_animations", &game::Opt().menu_animations, nullptr}},
    .load = game::Load,
    .save = game::Save,
    .init = game::Init,
    .loaded = nullptr,
    .window = input::StartMouse,
    .message = game::Message,
    .ui = app::DrawUi,
    .pad = game::Pad,
    .rumble = game::Rumble,
    .picture_font = game::MenuFont,
};
