#pragma once
#include "app/game_info.h"

struct ImFont;

namespace game {

// the options menu's font for the F10 panel, no letters when the file can't be read
app::PictureFont MenuFont();
void BeginUiFrame();
ImFont* ChatFont();

}  // namespace game
