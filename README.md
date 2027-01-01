# BLACK Online Co-op

<p align="center">
  <img src="docs/black-coop.gif" alt="BLACK Online Co-op gameplay">
</p>

## Co-op features

- **2–4 players online** — All eight campaign missions available from the start.
- **Server browser** — Scroll through online and LAN games by name. Check the mission, difficulty, player count, respawn limit, silver weapons (SW), friendly fire (FF), ping and whether ADS, lean and sprint are enabled before joining.
- **Host settings** — Choose the mission, difficulty, player limit, friendly fire and respawn limit. Toggle aim down sights (ADS), lean and sprint independently for the whole squad. Enable **Silver Weapons** to give the squad unlimited reserve ammo. You still need to reload.
- **Join in progress** — Start solo and let friends join mid-mission. New arrivals can spectate the squad and spawn on a safe teammate without spending a respawn.
- **Host migration** — Lose connection? No problem. The game automatically tries to reconnect. If the host drops out, a teammate can take over and keep the mission going.
- **Shared campaign** — Complete objectives, collect intel and finish missions together. Any player can skip a cutscene.
- **World sync** — Share enemy waves, allied NPCs, destruction, pickups and weapons dropped during swaps.
- **Squad healing** — See each teammate’s distance, health and remaining health packs on their name tag. Aim at an injured teammate up close and hold the heal button for half a second to use one of your packs on them.
- **Spectating and respawns** — After you die, the camera stays with you for a short time before switching to a teammate. Cycle through living players and confirm a safe spawn once the five-second countdown ends.
- **Squad tools** — Text chat, down alerts and a scoreboard showing kills, deaths, ping and remaining respawns.

## AI and networking

- **Host control** — The host manages campaign progress, runs allied NPCs and assigns one machine to run enemy AI in each area.
- **Split squads** — When a player enters an area the host hasn’t loaded, the host can delegate enemy AI to that player’s PC and relay updates to the squad.
- **Enemy targeting** — BLACK’s original AI checks distance, field of view and cover for every living player.
- **Expanded AI capacity** — Up from 16 to 64 independent AI controllers for enemies and allies, plus three dedicated controllers for remote players.
- **Soldier capacity** — 128 total soldier slots, up to 48 bodies and synchronization for up to 64 enemies per area.

These are co-op capacity limits. Mission scripts determine encounter sizes. Single-player retains the original limits.

We built co-op on top of [TGP482’s native PC port](https://github.com/TGP482/BLACK-XBERecomp), starting from [72830d4](https://github.com/TGP482/BLACK-XBERecomp/commit/72830d4bb141a7cabacae659ada14fd71aa2a4b3). Co-op is a work in progress.

## Start a game

Everyone needs the same co-op build and their own game files. We test with the **USA Xbox release**. If you’re building from source, install Python 3 and follow the [build instructions](#building).

Server games use Epic Online Services for device sign-in, lobby discovery and peer connections with relay fallback. LAN works independently. For build requirements, see [co-op setup](COOP.md#internet-hosting).

1. Open **Co-op** and choose **Server** for online play or **LAN** for a local game.
2. To host, choose **Host Game**. For online play, choose **Public** or **Private**. Create the game, set the mission, difficulty and squad rules, then select **Start Mission**. For a private game, share the six-character lobby code with your friends.
3. To join, choose **Join Game**. Scroll with the mouse wheel, arrow keys or D-pad and select a game by name.
   - **Private online game** — Select **Join by Code** at the bottom of the list and enter the six-character code. This works even when no public games are listed.
   - **LAN** — If the game doesn’t appear, go back to **LAN > Direct IP** and enter the host’s local address.

You can start solo and let friends join later. If you start together, everyone must reach the mission map before the host can launch it. If the mission is already underway, you’ll join in spectator mode.

## Co-op controls

| Action | Keyboard / mouse | Controller |
| --- | --- | --- |
| Heal a nearby teammate | Hold H | Hold D-pad down |
| Orbit the selected teammate | Mouse | Right stick |
| Previous living teammate | Left arrow | D-pad Left |
| Next living teammate | Right arrow | D-pad Right |
| Confirm spawn or respawn | Enter | A |
| Show scoreboard | Hold Tab | Hold Back / Select |
| Open / send / cancel chat | Y / Enter / Esc | — |
| Pass host to a player (host only) | Type `/host p2` in chat | — |
| Kick a player (host only) | Type `/kick p2` in chat | — |
| Ban a player (host only) | Type `/ban p2` in chat | — |

Once you're in a room, press **Y** to chat in the lobby, at the mission briefing, during play or on the pause and results screens. **Enter** sends your message and **Esc** cancels it. Both leave the current menu open.

At the briefing, guests can back out to the lobby and choose **Return to Briefing** when they're ready. If the host backs out, the whole squad returns to the lobby. Only the host can restart the mission.

Use `p2`, `p3` or `p4` even if the player has a custom name. The new host becomes P1 and you take their slot. Kicked players can rejoin immediately. Bans last until the host leaves. On LAN, restarting the banned player's game also clears the ban.

## Original PC port
An unofficial native PC port of the original Xbox version of Black, with extended graphics options, keyboard and mouse support, and other enhancements.

This port was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) tool.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation
- Put your game files in the `assets` folder. This can be an ISO, or the extracted data files, of the USA or Europe release.
- Run `BLACK.exe`. The first start compiles the game's code for your PC, this only happens once.
- Recomp settings can be adjusted in the in-game options menu while the game is running, or through the Settings overlay, which is opened with F10 by default, or Back and Start together on a controller.
<img width="1920" height="1080" alt="{5852D359-24A0-48C8-9319-07C3A619E355}" src="https://github.com/user-attachments/assets/e0156eb8-c1b5-49d9-ab93-3abb46bf5f47" />


## Features
### Display
- **Monitor** - Picks the monitor the game shows on, for Fullscreen and Borderless (and where Windowed opens). Lists every connected monitor by its Windows number and desktop resolution.
- **Display Mode** - Switch between Fullscreen, Borderless and Windowed.
- **Resolution** - Lists every mode your monitor reports and defaults to your desktop resolution, replacing the original 640x480 resolution.
- **Render Resolution** - Renders the game at 20% to 200% of the output resolution, allowing supersampling or downscaling independent of the window size.
- **Field of View** - Sets the horizontal field of view during gameplay from 45 to 140 degrees, with 70 being the game's default.
- **Viewmodel Field of View** - Adjusts the first-person weapon and arms field of view.
- **Max Frame Rate** - Caps the frame rate to your monitor's refresh rate or a custom value, or removes the cap entirely, replacing the Xbox's 30 FPS limiter.
- **V-Sync** - Reduces screen tearing.
- **HDR Output** - Enables HDR10 output on displays with Windows HDR turned on, detected automatically. Highlights extend up to the display's peak brightness.
- **FPS Counter** - Displays the frame rate on screen.
- **FMV Scale** - Choose between Fill, which zooms the 4:3 FMVs to fill widescreen displays, and 4:3, which keeps them at their original aspect ratio.
- **Colour Blind Mode** - Adjusts the colours for Protanopia, Deuteranopia or Tritanopia.

### Graphics
- **Renderer** - Choose between DirectX 12, DirectX 11 and Vulkan, which can be switched while the game is running.
- **Anti Aliasing** - Enables 2x, 4x or 8x MSAA to smooth jagged edges while preserving a sharp image, TAA, or AMD FSR 3.
- **Subpixel Morphological Antialiasing (SMAA)** - Enables SMAA to smooth jagged edges across the whole frame with a softer image. SMAA also smooths alpha-tested edges such as fences and foliage, and can be combined with MSAA.
- **Anisotropic Filtering** - Forces the selected anisotropic filtering level on all textures.
- **Draw Distance** - Increases the level of detail and draw distances past the game's values: 2x, 4x, 8x, 12x or 16x.
- **Ambient Occlusion** - Adds screen space ambient occlusion, creating soft contact shadows where surfaces meet. Choose between SSAO and GTAO.
- **Reload Blur** - Toggles the blur effect while reloading.

### Textures
- **Texture Replacement** - Replaces the game's textures with the `.dds` or `.png` images in the `textures\replacement` folder beside the exe.
- **Texture Dumping** - Saves every texture the game uses into the `textures\dumps` folder beside the exe.
- **Dump Format** - Choose between PNG or DDS, which keeps the original compression and mipmaps.

### Input
- **Mouse and Keyboard** - Full keyboard and mouse support with raw input, adjustable horizontal and vertical sensitivity, inverted look and rebindable controls.
- **Controller** - Controller with SDL3 support and additional features.
- **Gyro Aiming** - Adds gyro aiming for controllers with motion sensors, such as the DualSense, DualShock 4 and Switch Pro Controller, with adjustable sensitivity. Works together with the right stick.

### Gameplay
- **Sprint** - Adds a sprinting mechanic to the game, off by default.
- **Leaning** - Adds leaning left and right with the keyboard and mouse, off by default.
- **Aim Down Sights** - Raises the gun to the eye when aiming, off by default.
- **Silver Weapons** - Lets you turn off the silver weapons and unlimited ammo unlocked by finishing the game.

### General
- **Skip Intro** - Skips the intro logos.
- **Pause On Focus Loss** - Pauses the game and its sound while the window is in the background or minimized.
- **Checkpoint Saving** - Keeps your last checkpoint after closing the game, and lets you load it from the main menu or pause menu.
- **Voice Volume** - Adjusts the volume of dialogue and radio communications.

### Miscellaneous
- **Custom Menu Cursor** - Place a `cursor.png` (or `cursor.dds`) beside the exe to replace the Windows arrow in the game's menus.

## System Requirements
### Minimum
- **OS**
  - Windows 10 64-bit
- **CPU** with 2 cores and support for SSE4.2 and POPCNT
  - Intel Nehalem (Intel Core 1st Generation)
  - AMD Bulldozer (AMD FX series)
- **GPU** with support for Direct3D 11 or Direct3D 12
  - NVIDIA GeForce GT 630 (Kepler)
  - AMD Radeon HD 7750
  - Intel HD Graphics 510 (Skylake)
- **Memory**
  - 4 GB
- **Storage**
  - 3 GB for the game files, the compiled game code and saves

## Building

The default build supports LAN and direct IP. To enable the Server browser and online play, supply your own Epic Online Services SDK and game client credentials as described in [COOP.md](COOP.md). Keep the credentials header outside the repository.

### 1. Clone the Repository
Clone this repository using [Git](https://git-scm.com/).
```
git clone https://github.com/Nobbie248/BLACK-XBERecomp-Online.git
cd BLACK-XBERecomp-Online
```

### 2. Add the Required Game Files
Place your extracted game data files in the `assets` folder. `default.xbe` from the USA release must be there, with the rest of the game's files beside it.


### 3. Install Dependencies
Install [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) and select the following **Workloads** and **Individual components**:
- Desktop development with C++
- C++ Clang tools for Windows
- C++ CMake tools for Windows

> [!TIP]
> `build.bat` offers to install the Clang and CMake components for you if they're missing.

### 4. Build the Project
- Run `build.bat`. The first build recompiles the entire game and can take 30 to 90 minutes on weaker systems.
- When it finishes, run `out\build\release\BLACK.exe`.

## Credits

- AMD FSR 3, built from the open source [AMD FSR SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) under the MIT license. AMD, FSR and FidelityFX are trademarks of Advanced Micro Devices, Inc.
