# BLACK co-op prototype

The tested game is in out/build/release/BLACK.exe. The normal main menu now includes CO-OP between Options and Quit. The lobby uses the title screen's own buttons, navigation and text.

## Internet hosting

Open **Co-op > Server > Host Game**, name the server, choose public or private and select Create Game. Pick the mission in the lobby. The host runs the mission. Epic Online Services (EOS) handles device sign-in, lobby discovery and peer connections with automatic relay fallback. Two copies on one Windows PC can share an Epic device ID. Joining a local host through Server uses a local pipe for gameplay and reserves a normal player slot. Use separate devices to test EOS peer connections and relay fallback. LAN remains independent.

The game saves your chosen player name in `coop-name.txt`. It does not save an IP address book or configure the router.

For Server builds, point the CMake variable `BLACK_EOS_SDK` at the Epic C SDK folder containing Include, Lib and Bin. Export a game client header from Epic as `BLCKONLINE.credentials.h` under %LOCALAPPDATA% or set `BLACK_EOS_CONFIG` to its containing directory outside Git. Use only an untrusted client with authenticated lobby permissions. Distributed executables contain the game client credentials. Never use a trusted server client. Keep the matching EOSSDK-Win64-Shipping.dll next to BLACK.exe. Without the SDK or header the build supports LAN only.

**Server > Join Game** lists up to 99 open games alphabetically. Scroll with the mouse wheel, arrow keys or D-pad and confirm a name to join. The list automatically refreshes every four seconds while open. Failed searches retry with a longer delay. For a private game, select **Join by Code** at the bottom of **Server > Join Game** and enter the host's six-character code. Guests can change their player name in the connected lobby.

## LAN

Choose **LAN > Direct IP** to join by the host’s IPv4 address when broadcast discovery is unavailable. Type the address and press Enter, or use Up/Down to cycle digits and dots, Left/Right to move and A to connect. Esc or B cancels. The game requests an open seat from the host and does not save the address.

In **Server > Host Game** or **LAN > Host Game**, choose the player limit (2–4 including the host), then select **Create Game**. In the lobby, choose Easy, Normal, Hard, Black Ops or Against All Odds under the mission. Defaults are Normal and four players. You can start alone and friends can join during the mission. On the same local network, choose **LAN > Join Game** and select the host by name. The list updates automatically and shows up to 99 games. Both browsers show the mission, difficulty, player count and limit. **SW** beside the respawn limit shows whether Silver Weapons are enabled. **FF** shows the friendly fire setting. The next line shows ADS, lean and sprint. The host assigns an available guest slot. Esc or B returns to LAN.

## Against All Odds

This co-op difficulty uses Black Ops enemies and objectives, Hard’s starting weapons and weapon pickups, and Normal’s health pack locations. Silver Weapons stays off unless the host turns it on.

Players have 375 HP, half the health of Black Ops. Weapons and explosions deal their usual damage. One health pack fully heals you or a squadmate.

Meet the Black Ops objective target to advance together. The host starts the next mission once everyone reaches the map. Missing the target returns the squad to the lobby with the same mission selected. After Gulag you can replay the finale. Against All Odds skips the post-mission save prompt and keeps its results out of your single-player Black Ops records.

## Silver weapons

The host can switch **Silver Weapons** on or off below Friendly Fire in the lobby. It starts off for every new session. Turning it on gives the whole squad the original silver weapons and unlimited reserve ammo. You still need to reload. Turning it off restores standard weapons and limited ammo, even on a completed profile. This setting also applies to players joining mid-mission and carries over to the next mission.

## Friendly fire

In **Host Game**, select **Friendly Fire** below Respawns and press Left, Right or Confirm to switch it on. It starts off for new sessions. Guests see the host's setting and cannot change it. Friendly Fire controls whether bullets and rockets can hurt teammates. Grenades and exploding scenery can hurt everyone, including the thrower, even when Friendly Fire is off.

## Host chat commands

During a mission, press **Y**, type the command and press **Enter**. Use the player number even if the player has a custom name. Only the host can use these commands.

- `/host p2` hands the mission to P2. They become P1 and you take their slot. Other players keep their numbers. On LAN, all guests must be ready and able to reach the new host. On Server, EOS must approve the transfer and each player needs a separate device identity.
- `/kick p2` removes P2 and lets them rejoin immediately.
- `/ban p2` removes P2 and blocks their return while the current host runs the room.

Replace `p2` with `p3` or `p4` as needed. Commands and confirmations stay out of squad chat. The removed player can use Pause > Quit to return to the title.

Server bans use the EOS Product User ID from device sign-in. No Epic account login is required. LAN and same-PC sessions use a temporary identifier that changes when the game closes. Bans stay in memory and end when the host leaves. They do not save IP addresses.

## Player names and healing

Use the same build on every device. Select **Player** in the online host setup or as a guest in the lobby. Type up to 12 letters, digits, spaces, hyphens or underscores, or use Up/Down to change a character and Left/Right to move the cursor. Back removes a character. Enter or A saves the name locally. Save an empty field to use your player number.

Name tags show distance in metres. The meter beneath a teammate's name uses the game's 22-segment health scale. It stays green until four or fewer segments remain, then turns red. Tap the health pack button (H or D-pad Down by default) to heal yourself on release. To give one of your packs to an injured teammate, aim at them from within 2.5 metres and hold the button for half a second. Keep holding if they move away. The heal stays with the teammate you first targeted. Release before giving another pack. Both players hear the health-pack sound when the heal succeeds. Only the recipient sees the green chat notice naming the healer.

## Co-op soldier capacity

Co-op supports 64 independent native AI controllers for enemies and campaign allies plus three dedicated controllers for remote models. The 128 actors share lists with capacities of 67 active, 16 dying and 48 dead. Physics storage holds 84 character records, including the local player. Animation sorting has separate space for active and dying soldiers. Single-player keeps its original runtime limits. Additional storage is constructed before mode selection. Building requires Python 3. The build generates local overrides from the recompiled US game using tests/characters.py. Keep generated files local.

For a synthetic capacity test only, set BLACK_TEST_BRAINS=1 along with BLACK_TEST_PAD, BLACK_COMBAT_TRACE and BLACK_TEST_NASZRAN on two isolated local copies. Stay at spawn. The harness creates local soldiers independently of the campaign roster and is unsuitable for ordinary play. Run python tests/brain_capacity.py with the host and guest combat.log paths in that order. Each bit in the host tick mask represents a distinct NPC index that returned from the original AI routine during that update. The host test also checks that each of the 16 NPC turns serves four brains, leaving two engine turns free. At 30 ticks per second one full rotation takes 0.6 seconds. Guest skips for host-owned soldiers are expected.

The Naszran Town stress test reached 67 distinct actors with separate physics, registration, animation and controller records per instance. The host repeatedly completed all 64 NPC updates in one tick. This does not establish behavior for 64 hostile soldiers in a campaign encounter. Native squad masks still hold 16 members and world targeting uses 32 indexed entities. Overflow actors can run without a world index. Legacy group communication and targeting may be limited. The co-op skinned mesh draw list holds 256 entries. The original 32-entry list silently discarded body submissions while weapons continued drawing. The same two-instance test reached 65 distinct queued soldier transforms on P1 and 67 on P2. Queue counts include overlapping models and do not measure visible pixels.

The physics world simulates two full ragdolls concurrently. Additional co-op deaths can wait upright until one becomes available. At capacity the native cleanup policy selects a victim first. If it excludes all friendly bodies, the mod recycles the oldest body from that list. The two-player Naszran Town stress test used 90 synthetic stand-in deaths per instance. It exercised all 16 death controllers and left 48 corpses on each side. It did not measure Steam Deck performance.

Use the same build on every machine. Each simulator can replicate 64 enemy records, including animation, aim, motion, encounters and standby snapshots. Larger messages omit zero words and split into at most two LAN datagrams of 1,404 bytes each or three EOS packets of 1,170 bytes each. A missing fragment discards that update. Later snapshots refresh the state.

## Setup

1. Select CO-OP and choose SERVER or LAN. For LAN, choose HOST GAME on one PC and JOIN GAME on the others.
2. Stay in the lobby. P1 can cycle through all eight missions with Left or Right regardless of campaign progress. Guests see the host's choice as text. P1 can select START MISSION alone and leave the game open for late joins. If guests are already connected, everyone must be ready.
3. BACK and DISCONNECT both close the local connection. The paired launcher opens the lobby automatically. Every guest follows the host launch from the co-op lobby.

Hold Tab or controller Back/Select in a mission for squad kills, deaths, remaining respawns and round-trip ping to P1. LEFT shows each player's remaining respawns. INF means unlimited. P1 shows zero. Ping includes game scheduling time.

Use a trusted LAN. The host uses UDP 32910, 32912 and 32914. Guests use 32911, 32913 and 32915 respectively. Rooms filter packets but do not authenticate users. Do not expose these ports publicly. Windows may prompt about the firewall. No firewall rules are installed by the mod.

## Joining an active mission

Leave P1 in the mission. Select the host under LAN > JOIN GAME, then choose JOIN IN PROGRESS or REJOIN MISSION when offered.

After two seconds without host contact the guest sees a reconnect panel with their seat, room, elapsed time and attempt count. The client retries automatically. Use Enter or A to retry immediately. Esc or B hides the panel while retries continue. Enter or Start reopens it. The panel closes when the host responds. If the game closed, reopen the list and select the current host.

Before starting from the lobby or joining in progress, the guest waits for a fresh playable mission from the host. A local Continue save cannot select a different map. The guest loads the advertised mission and matches its objective table and attempt before entering spectator orbit. On LAN and Server, Join in Progress and Rejoin start on a living teammate without the death countdown. Use the Left and Right arrows or D-pad Left and Right to cycle, then Enter or A to spawn when the selected teammate and the placement are safe. This initial spawn costs no respawn. Squads starting together still spawn directly. The host shares the pickup journal and recent prop changes. Live enemy state comes from the current area controller. Treneska also loads the tunnel and far area before placing a guest with teammates beyond it. A new process uses the mission loadout. Personal ammo, health and inventory are not restored from a previous process. Exact checkpoint scripts and later area transitions in other missions need further testing.

## Spawn layout

P2 starts 1.5 metres left of P1, P3 to the right and P4 ahead at the same distance. If blocked, they move closer in 25 cm steps before trying another direction. Each client tests alternate positions if the intended spot is obstructed or uneven. A blocked opening formation keeps the native start position. Local checkpoints can differ. Players can move freely after loading. The host relays guest poses. Use matching builds on all machines. The current packet layout differs from earlier builds.

## Co-op soldier models

Each game uses the original Veblensk ally for the three remote seats in a full group. Use a test profile. Later missions can spawn the same partner independently from a loaded encounter definition. The ally mesh and texture come from the local USA Veblensk stage archive. Its original allies remain in the mission. The extra AI takes a character slot and may affect scripts or collision.

The games exchange camera pose, trigger, animation identifiers, weapon family, magazine and shot counts at up to 60 Hz. The soldier receives movement speed, heading and pitch. Its native animation controller chooses the final pose. The Veblensk soldier uses a two-handed grip on the starting pistol and the suppressed pistol. The left wrist follows the right with a small offset for the palms. The mod rotates the left shoulder and elbow on the 25-bone teammate skeleton, preserving the original right wrist and gun attachment. Long guns keep the normal two-handed pose. Stationary turns pivot in place. The native weapon reload state and animation request trigger the shared upper-body soldier reload for every gun. The pistol and shotgun clip checks also cover their multi-stage sequences. The support hand releases for the pistol reload and blends back onto the grip during the final lift of the soldierÃ¢â‚¬â„¢s upper-body animation. The SMG reload was observed advancing on the remote model. Timing and individual weapon variants still need wider testing.

The last twelve projectiles are sent for 400 ms. Each receiver runs local bullet physics, triggers native muzzle effects and draws tracers from the remote weapon to the local hit point, capped at 30 metres. Replays use the remote soldier's weapon record so a forwarded guest shot cannot be reported as a new local hit. The opening chair reacted in both games during a two-pistol test. Arbitrary destruction, debris and missed history can still differ.

### Host and guest combat

The area's assigned controller runs navigation, cover, targeting and firing for tracked living enemies. In the original single-area setup this is the host. The guest skips their brain updates and uses host movement direction, speed, body rotation, aim and stance for native animation. It corrects positions from host snapshots and stops driving movement after 500 ms without motion updates. Tracked enemies use full pose updates even when P1 looks away. The host shares base and upper-body clip names, and the guest resolves them in its own animation bank. The host bypasses distant and off-camera bone reductions and transmits the evaluated skeleton for tracked enemies up to 32 bones. The guest applies matching rigs for up to 200 ms after receipt. This costs up to about 47 KB/s per active enemy at 60 Hz before transport overhead. The host reports scripted exits separately from deaths and repeats the last 16 releases. The guest waits for the host's wave ID before constructing a new enemy. Each guest receives the host's bone matrices before the native animation routine derives weapon sockets. Guns and hands use the same animation sample. The guest uses the local player as the aim point when replaying a shot addressed to that seat. Local hit tests, scripts, spawn timing and ragdoll physics can differ. UDP snapshots repeat the last 40 enemy shots for up to 750 ms and retain the latest 24 deaths. A spawn ID and its wave ordinal identify each enemy so an old kill cannot remove a reinforcement using the same ID. The guest defers local kills for tracked enemies. Automatic bursts stop when the shooter dies. Shots are processed in host order before death events. The campaign test compares every sampled host shot ID and spawn key against guest replays, allowing 950 ms for delivery. It checks firing events only. Each guest reports cumulative bullet damage per enemy spawn and wave from its own native hit calculation. The host applies the increase once, resolves deaths and ignores duplicate enemy damage from a replayed guest projectile. Guest damage stays in the snapshot until that actor slot is reused or the mission resets. Use matching builds on trusted peers. The host trusts guest hit reports. Explosions use their own replication path. All seats send scripted and weapon explosions as described below. The host merges matching mission objective updates from all guests. Local saves and checkpoints can still diverge.

Co-op respawn gives one native ammo pickup for the equipped weapon only when both its magazine and reserve are empty. The grant loads the magazine first. Overflow goes into reserve. A missing pack size falls back to one magazine.

Dropped health packs use the enemy wave ID. The shared drop decision uses a deterministic 25% roll for optional drops and preserves scripted drop settings. The native enemy drop routine tags health, ammunition and weapons by enemy wave ID, pickup kind and occurrence. The area controller repeats positions for matching active items in the 64-slot pool. A peer that never creates the item cannot reconstruct it from a position alone. Placed health packs, weapons and other consumables are matched by type, variant and location rounded to a tenth of a metre. Each side repeats the last 96 distinct collected locations. Removal on the other side is silent and grants no additional inventory. Only the collector receives the weapon. Mission objectives that require both players to collect the same gun may not progress on the other PC. Simultaneous pickups can still grant both players the item. Respawning items at the same location are not distinguished.

## Reproduce the tests

The working base is BLACK upstream 6091771 and XboxXBE-Recomp SDK 204eb0e0 with Clang 20.1.8. The existing assets junction uses the extracted USA files in the sibling upstream folder. Keep that folder in place. A new build requires the user's own game files. Use build.bat from this checkout.

From the stable folder, run tests/run.ps1 for the MinGW network and projection tests. Run tests/campaign.ps1 separately to launch the isolated campaign pair and exercise movement, aim and shooting. The script reads the trace files under out/smoke-host and out/smoke-guest. Set BLACK_STANDIN=1 in the test environment to enable the Veblensk experiment. With the experiment enabled, the script checks soldier creation, positive and negative pitch, a movement clip, sustained standing idle after walking, a living enemy update and shot replay counts. Inspect visual appearance separately. The visual soldier test was done separately. Close other BLACK instances first so both UDP ports are free.

The optional coop.ps1 script is for local loopback testing with separate profile folders. The normal in-game menu needs no script. No game assets or recompiled game binaries are in the patch.

Run tests/four.ps1 separately to launch four local game instances. It uses Python 3 to verify all twelve peer observations and check spawn placement within one centimetre.


### Triggered explosions in the USA build

Both players capture the ten direct calls to the common explosion routine at 0x1E0970. The last 24 explosions repeat for 1.5 seconds. Each peer replays missing events with the native position, direction, radius, damage, source category and area flag. Effect IDs must resolve to loaded assets on the receiving PC. No object pointer crosses the network.

| Call sites | Native behavior |
| --- | --- |
| 1805A6, 1E2F2D, 208FCB | Type 13 impulses with 150 or 200 damage |
| 1E15FF | Effect without area damage |
| 1E17E1 | Triggered object with radius, damage and effect from its definition |
| 1E35B1, 1E375E | Type 2 and 3 ordnance |
| 1E41DF, 1E5B14 | Actor effects driven by object definitions |
| 2066D4 | Type 2 at an actor position with 100 damage |

Matching local and remote calls consume one occurrence each within two seconds and half a game unit. Object triggers at 1E17E1 use a separate 256-entry mission history and a 0.05-unit position tolerance so long delays are covered. A later local call still returns to its script. The match only skips the duplicate blast. Long delays, divergent positions or separate identical blasts can defeat matching. This does not replicate the entire mission interpreter, destroy an absent source object, align every fracture or unlock objectives. Test with both players in the same mission from the start.


### Destructible props

All PCs report part health and destruction stages for USA single-part and multipart props. The receiver matches the original transform and asset in its active world list. It calls native damage and stage-change functions only for the matching part and stage. Up to 512 changed entries rotate through snapshots. Repeated snapshots cannot heal a part. When a physics prop breaks loose, the peer replays the recorded impact. Depleted detached single-part obstacles enter native cleanup after about 1.5 seconds. Native expiry also propagates to the peer. Loose debris, physical resting positions and objects that lack a unique loaded match can differ.

To reproduce the controlled test, set BLACK_STANDIN, BLACK_TEST_PROPS and BLACK_TEST_FIGHT to 1 in the test shell. Run tests/campaign.ps1 followed by tests/world.ps1 -RequireProps -RequireKills. The fixtures use the isolated virtual pad sessions. They trigger two kills on the host and destroy one part of each prop class per player. The verifier compares the native death records and checks each remote part reached the removed stage exactly once. Unset the two BLACK_TEST variables for normal play.


### Testing guest combat

Run tests/p2.ps1 from PowerShell for a controlled two-instance damage test. The virtual pad fixture fires native guest pistol rounds from near the target. It checks that lethal guest hits yield exactly one host death and one guest replay per spawn. Run tests/p2.ps1 -Target for a separate test. It places the host-side P2 soldier near the starting allies, checks for shots with P2 selected and verifies the guest replay. Both tests require evidence that a normally deferred pose was processed. They do not measure visual quality or guarantee a bullet hit P2.


### Street combat check

Use an isolated pair with BLACK_TEST_PAD, BLACK_COMBAT_TRACE, BLACK_STANDIN and BLACK_TEST_STREET enabled. Leave the injected kill, prop, target and hit fixtures unset. Start Veblensk and leave P1 in the starting room. The guest reads a waypoint file named street.txt in its working directory. Each line below represents a separate replacement of the file. The first field identifies a new placement, followed by camera coordinates.

    1 -16 -1.9 67.3
    2 -46 -1.9 23
    3 -69 -1.95 33

After the opening titles, use the first waypoint. Turn the guest to face the parking soldier near the blue car at about -82 degrees yaw. Wait for incoming fire, check that no tutorial interrupts gameplay, and shoot the soldier with P2's pistol. Watch the street to the right for the next shooter. After the scripted exits, use the second waypoint and face west to check for stranded models behind the stairs. The last waypoint places P2 near the allies. Keep P1 at spawn throughout. Save the combat logs as out/street-host.log and out/street-guest.log and run tests/street.ps1. The checker uses the first parking encounter and compares releases, health and observed clip names. Verify the visuals separately. The client can request a locally triggered encounter while P1 remains at the starting position.

### Spectating and respawn

In the host lobby, highlight Respawns and use Left or Right to choose Unlimited or 1–99 per player per mission attempt. Players who run out can still watch and cycle teammates. A fresh attempt resets the count. A disconnected player starting a new process gets a fresh allowance.

Death leaves a native soldier ragdoll at the fall location. Respawn creates a fresh soldier. When the host reports mission failure, the remaining soldiers fall and spectators leave orbit. The engine simulates and cleans up bodies locally, so resting poses and cleanup times can differ between players.

Use the same build on all machines. Start or Esc opens the original pause screen. Use the original menu for Continue, Objectives Status, Restart Mission, Options and Quit. Press Y during play to type up to 54 printable ASCII characters excluding %. Enter sends and Esc cancels. Messages are visible to the squad. The simulation keeps running, so enemies can still hurt you. Navigation does not move or fire your soldier. Co-op bypasses hint prompts and focus pauses. Objective text can still display. Lethal damage with a living teammate switches the view to that player. Look rotates the camera. Use the Left and Right arrows or D-pad Left and Right to cycle through living teammates. The host ends the mission when everyone is down. While the mission remains resident, co-op suppresses native pause requests during play, failure and completion. After level teardown, the menu polls the connection until the next level loads.

The camera orbits your fallen soldier for three seconds, then follows a living teammate for the last two seconds. After the five-second countdown, press Enter or controller A to respawn beside the teammate you are watching. Changing teammates keeps the countdown running. The teammate you watch sees your name at the bottom of their screen. Early or held inputs do not queue a respawn. A living enemy within 10 metres of the selected teammate blocks respawning even through walls. From beyond 10 metres through 50 metres, an enemy blocks respawning only if there is a clear line of sight to the teammate, regardless of facing. The teammate must stay safe for half a second. Both peers check the destination. The player returns at full observed health. The game checks terrain activation, headroom, floor support and obstructions, trying positions from half a metre to 1.2 metres away. If none fit, move the survivor onto open ground and try again. Spectating hides the gameplay HUD while keeping the spectator prompts visible. Respawning restores your previous HUD setting.

For the two-player regression use the street combat setup. Keep P1 at spawn for the first 12 logged runner samples. After the titles place the survivor at -10 -2 54 and the other player at -77 -1.95 36, adding an optional fifth waypoint field of 1 to lower their health. Wait for actual enemy fire. Verify that look orbits, fire preserves ammo and the parking soldier blocks respawn. Move the survivor to -4.34 1.116 52.96 when clear and press Enter to spawn. Save combat.log and the pose trace as out/orbit-host.log and out/orbit-host.txt with corresponding guest files. Run tests/orbit.ps1 with -Dead host or -Dead guest. It checks changing bone values on the distant runner, spectator duration, restored health and spawn offset.

### Host-controlled encounters

All players must use the updated build. For campaign encounters, each guest sends activation requests by level node, spawn ID and expected wave. The host looks up its own encounter, checks occupancy, script gates and remaining waves, then runs its native spawn timer. Only successful creations enter the repeated host roster. The guest resolves that roster against its own loaded level data and constructs a local soldier for rendering, collision and hit detection. It can do this even with its local trigger disabled. Each soldier uses the host wave number. The host continues to control enemy brains, damage resolution, death and removal.

A missing local soldier can be recreated from the same host wave. A fresh roster that excludes an actor for half a second can clear a missed scripted removal. Lost packets alone do not authorize removal. These changes cover the campaign enemy factory and polled encounter nodes. Both machines still load the mission, run local scripts, render scenery and simulate physics. Objectives, checkpoint transitions, cutscenes and other actor factories have not been moved wholesale to the host. A guest needs the matching level definition loaded. Internet latency, later missions and more than two players are unverified.

For the isolated fault test use the street setup with BLACK_TEST_AUTHORITY=1 on both sides. This holds the parking soldier until P2 activates the encounter, disables a guest runner trigger, frees the guest parking soldier once and hides one guest retirement event. Move P2 to the first street waypoint and shoot the restored soldier. Save both combat logs as out/fault-host.log and out/fault-guest.log. Run tests/authority.ps1 -Prefix out/fault -Faults after the first scripted removals have settled. Unset the fixture for normal play.

### Automatic recovery during a mission

Every two seconds each connected guest reports living enemy IDs and checksums for shared pickups, object damage, collectibles and objectives. The host compares each guest separately. It resends only the affected groups, up to 64 pickup IDs and 12 object records per update. A difference in objective or collectible progress brings forward the next campaign update. Later checks catch lost corrections.

The host retains up to 8,192 confirmed deaths per attempt, including deaths reported by the controller of a delegated area. Each death identifies an area, spawn and wave. Guests check that the matching actor is still alive before applying a correction. Missing packets alone never cause a kill.

Checksums cover shared records. They cannot prove that scenery rendered correctly, that an area loaded or that a script executed. Repairs preserve newer progress and cannot undo extra client-side destruction. Use the same build on every machine.

Run `tests/run.ps1` for the UDP recovery tests. To simulate missed deaths, run the two-player test with `BLACK_TEST_PAD` set to each test input file and enable `BLACK_COMBAT_TRACE=1`, `BLACK_TEST_FIGHT=1` and `BLACK_TEST_MISS_DEATH=1`. This suppresses the ordinary enemy death list. Look for `audit compared`, `audit received` and `audit recovered death` in the combat logs. A scripted retirement can remove an enemy before a correction arrives.

### Remote soldier motion

Each seat has a two-stage position and aim filter with a 24 ms time constant per stage. At 60 fps it adds about 33 ms of visual delay during steady movement. The soldier, marker and spectator camera follow the same filtered position. Walk speed and direction come from filtered movement every frame. Shot events, network relay and safe respawn checks use current network data. The filter resets on teleports over one metre, downed-state changes, invalid poses and frame gaps over 150 ms.

Run tests/run.ps1 for repeated-packet, stop and teleport tests at 30, 60 and 120 Hz. For a live measurement enable BLACK_TEST_MOTION=1 with BLACK_TEST_PAD in each isolated game directory. Walk forward from spawn, stop, then turn in place. Each motion.txt row contains time in seconds, raw X/Z, displayed X/Z, filtered X/Z velocity, raw aim X/Z and displayed aim X/Z. Compare successive horizontal step distances during the straight part of the walk and verify that velocity returns to zero.

### Native enemy AI

The host runs the original AI. Every connected living guest is a potential target. At each native perception scan, the host tests each soldier with the game's own view cone, range and occlusion checks. The extra soldier can enter player-only lists. NPC-only lists exclude it. The game chooses priorities, threat memory, actions, cover, turns, aim and fire timing. Scripted guards can hold position or ignore a player. There is no additional turn controller, threat score, visibility veto on firing or forced shot timer.

For a two-instance check use the street setup without scripted combat fixtures. Expose P2 to the street squad near (-79,-2,37), then separately expose P1. Save the logs as out/native-host.log and out/native-guest.log. Run tests/threat.ps1 to check native selections of both seats, damage taken on each side and matching events for shots at P2. Check the gun grip visually on P2 during movement and firing. The older tests/street.ps1 parking scenario requires that specific guard to shoot back, which depends on native behavior.

The native class weighting helper uses the player branch for each guest during scoring. Each actor keeps its own position and damage state. Native perception owns the visibility bit and refreshes memory on sight.

Run tests/duo.ps1 for the simultaneous exposure check. With the street setup and combat tracing on, place P1 at (-26,-2,68.5) after the titles. About 700 ms later place P2 at (-24,-2,67). Save both logs as out/duo-host.log and out/duo-guest.log. The test requires a host shot at P2 while P1 is alive and the last recorded perception sample shows both targets visible, followed by matching guest replay and damage before spectating. Run tests/threat.ps1 -Prefix out/duo to check all P2 shots in that capture.

The host also includes the guest soldiers in the native first-contact scan at 0x1AD440. A temporary free slot is cleared when the scan returns. If the four slots fill, the game runs a second pass for the remaining guests and restores the original slots. This lets an enemy notice the guest before P1 has entered the encounter.

For a guest-first regression, start a fresh traced street session. Leave P1 in the starting room and move only P2 to (-26,-2,68.5) after the titles. Save the combat logs as out/first-host.log and out/first-guest.log before moving P1. Run tests/first.ps1 from the project root. It checks guard 5039c59a for P2 selection with P1 absent from memory, a matching guest shot and subsequent health loss. It rejects runs where P1 entered combat.


## Shared campaign progress

Use matching builds and start the same mission together. Both games send the objective table every 50 ms. The receiver checks the mission's ordered objective IDs, attempt number and table size before advancing its local objectives through BLACK's own routines. Completion of a final objective follows the game's normal mission-end path. Each player chooses whether to save locally.

Collectibles with one script action per item share an ID bitset. Repeatable actions such as the opening destruction goal share the furthest counter value. Concurrent distinct hits on that kind of counter can merge if the local simulations have not both observed the destruction. Film skip requests use the film name, expire after four seconds and exclude menu backgrounds.

The opening mission test uses two isolated game folders, BLACK_TEST_PAD, BLACK_COMBAT_TRACE, BLACK_TEST_GOALS and BLACK_TEST_FILM. The latter simulates a guest skip on film 02. Write a fresh command number and objective index separated by a space to goal.txt in the relevant folder. In order, trigger guest 8 twice, host 8, host 0, guest 9, guest 10 twice, then guest 5 to finish. Allow at least 800 ms between commands. Copy combat.log from each game to out/finalfirst-host.log and out/finalfirst-guest.log. Run tests/progress.ps1. This exercises native actions directly without requiring a full playthrough.

## Player stance and damage reactions

All players need the updated build. The pose carries the crouch flag and eye drop separately. The receiver smooths eye drop with the same filter as the camera position, leaving the feet grounded. Normal hits produce a short upper-body flinch. Only a single nonlethal hit dealing at least 120 damage can trigger the dramatic reaction. It has a two-second cooldown and cannot interrupt a reload.

For tests/stance.ps1 record the two combat logs as out/stance-host.log and out/stance-guest.log. In the opening room toggle crouch with test input C on each side, take nonlethal damage while crouched, walk P2 forward for two seconds, then stand up and take damage on each side. Use a controlled health decrease if the guard only targets one player. The test checks active lower-body clips and compares the feet before and after crouching.


## Continuing a co-op campaign

After Results and Unlocks, answer the save prompts on each machine. The post-save Mission Select screen stays on the next mission. Only the host can start everyone from Mission Select, both at the initial briefing and between levels. Once everyone is on the same map and the host sees HOST CONFIRM TO START, press Enter or A on the host. Guests advance automatically. Joining a mission already in progress does not require another host confirmation. Confirmations made while the other player is saving are discarded. Returning to a different screen revokes readiness. The game waits for the participants from the completed mission, including a disconnected player for ten seconds after their last contact.

The transition regression uses a fresh traced pair and the opening final-objective fixture. Leave P2 on the save prompt, advance P1 to Mission Select and press confirm once. Bring P2 to Mission Select and confirm on P2. Verify both players stay on the map, then confirm on P1. After loading, copy each front.log and combat.log to out/next-host-front.log, out/next-host-combat.log and the corresponding guest paths. Run tests/next.ps1.

For a direct Treneska test, set BLACK_TEST_TRENESKA=1 alongside BLACK_TEST_PAD and BLACK_COMBAT_TRACE on both copies before launching co-op. The override applies to the initial mission only. Run tests/treneska.ps1 after both players enter gameplay. Check the body and weapon visually from both perspectives because pose updates alone cannot verify rendering.

For tests/treneska-pose.ps1, put each player in view of the other in turn. Fire and reload the suppressed pistol, walk upright and crouched for at least one second each, and pause in each stance. The test checks both logs for walking and idle clips, crouched skeleton height, and wrist recovery during the reload.

## Treneska spread test

Run tests/spread.ps1 in a fresh PowerShell process with the release build and game assets installed. It uses four local 800 Ãƒâ€” 450 windows capped at 60 fps. Close any older test instances in out/p1 through out/p4 first. P1 stays at the opening. P2, P3 and P4 move to widely separated encounter points. All seats now use soldiers. The initial benchmark below predates the additional models. The test measures intervals between unique render-loop timestamps while peers are connected. It does not measure physical display presentation or internet latency.

With BLACK_TEST_SPREAD, BLACK_TEST_TRENESKA, BLACK_COMBAT_TRACE and BLACK_TEST_PAD enabled together, the host temporarily activates extra encounter slots 25 to 55 seconds after the partner appears. This synthetic load bypasses story order and retains native resource limits. Counts use distinct active IDs with animation data in each logged sample. A spawn event does not imply that the enemy stays active.

In the initial four-window run the host logged 53 spawns and P2 logged 51. Both peaked at 15 tracked enemies. The final host sample had 15 and the guest had 14, missing 3137e9d0. No enemy gunfire was recorded in the separated sample. The replication tables had 32 slots in that build. This test cannot establish capacity for 200 enemies.

## Four-player encounter verification

Use the same build on every PC because the pose packet now includes the equipped weapon. All three guests can request a native encounter by node, spawn and wave. Only the host authorizes the spawn. Each remote model has a separate actor, weapon and animation state. The host tracks cumulative damage independently for each guest. Other guests receive forwarded projectile, pickup, explosion and destruction events through the host.

With four fresh traced Treneska instances under out/p1 through out/p4 and BLACK_TEST_SPREAD disabled, keep three players at spawn. Walk P4 down the opening hill until the third enemy appears. Run python tests/guest_route.py 4 from the project root. Repeat from a fresh launch with P3 and argument 3. Check that each view shows three bodies when the other players line up in front of it.


## Four-seat combat and campaign regression

Use a fresh Treneska session with four traced test pads and BLACK_TEST_GOALS enabled. Walk P3 downhill to trigger the opening patrol. Write 1 13 to P3's goal.txt and 1 14 to P4's goal.txt. Place each guest in turn near the pickup at (-56.2, 20.2, 12.5), let guard 3137dda3 engage them and verify spectating and respawn. Have both guests hit that guard with their pistols and finish the kill. Write 3 10 to P4's goal.txt and wait for all four Results screens. Save combat.log and front.log for each seat as out/parity-pN.log and out/parity-front-pN.log, replacing N with the seat number. Run python tests/parity.py.

For tests/orbit.py enable BLACK_TEST_ORBIT with BLACK_TEST_PAD on four local instances. Let P3 die with all others alive, wait for the camera to switch to a teammate, look horizontally and vertically, then press D-pad Right three times and D-pad Left three times. Wait for the prompt and press A to confirm respawn. Repeat with P4. The test checks the camera position against the tracked shoulder, look vector and collision-adjusted orbit radius, and checks all spectator seat changes.

### Enemy RPGs

Use the same build on all seats. The host repeats up to four recent RPG launches for up to one second, including the muzzle transform and velocity. Each guest uses its own launcher resource and plays the native projectile. Only the host impact produces blast damage. Local collision can shorten a visual flight. A guest still loading the shooter can miss the flight and receive the blast.

When the native launcher stays in standing idle while tracking a guest, the host checks for five seconds of visibility, facing, a range of 18 to 85 metres and eight seconds without a launch before calling the native firing routine. This recovery does not drive a separate reload animation.

For the Treneska test use BLACK_TEST_RPG with BLACK_TEST_PAD and BLACK_TEST_NPC_ROUTE on all four seats. Use npc.txt containing 1 on the host to activate 3137ea1e. Put one guest at (-112, 6, 76) with P1 at spawn. Compare rocket sent and rocket replay vectors, then check for one kind 2 host blast on each guest. Repeat for the other seats.

### Treneska tunnel

The RPG bend can be reached without activating the preloaded second map unit. Each connected instance checks the living squad's positions every 100 ms and requests native activation within 42 metres horizontally and 16 metres vertically of (-155, 11, 67). This is specific to the first Treneska tunnel and leaves later unit swaps to the campaign.

For regression, leave P1 through P3 at spawn. Place P4 at (-149, 10.4, 64) facing northwest toward (-157, 11, 70). Check for one tunnel activation request from P4 per trace and walk P4 inside past x = -160. Verify the road, stairs and burning vehicle.

### Split streaming areas

All seats must use this build. P1 assigns one enemy simulator for each resident main unit using the mission number and the odd-numbered streaming slot. Only P1 issues grants. A guest with the necessary map data runs its own local AI for that area if P1 is elsewhere. P1 relays the results to other players there and still handles the campaign. When P1 catches up, the existing controller keeps its grant. If the controller leaves, a remaining player republishes its live encounters. A guest without a host connection cannot retain its grant indefinitely. An area can lose native state after every player leaves it.

For Treneska, the local player crossing the far end of the tunnel can request unit 3 and activate it through the native stream manager if the trigger was skipped. The initial tunnel activation still works for the entire squad. This recovery is specific to this transition. Other levels still rely on native loading. The two-slot engine limit remains. Spectating or reviving into an unloaded unit, shared tunnel encounters spanning different main units, and subsequent transitions have not been verified.

Regression setup uses four side-by-side local test directories named rpg1 through rpg4 in out, Level 2, BLACK_TEST_STREET and combat tracing. Move P4 to (-149,10.4,64), then (-411.56,11.45,87.59). Bring P3 and then P1 to (-410,11.45,88), waiting for spawning between each. Move P3 to (-370,12.5,-8) to take fire while P2 walks forward from spawn for seven seconds. Wait for fire to settle. Run python tests/streaming.py, close P4, wait five seconds and run python tests/streaming.py out --handoff. The test compares IDs and shot counts and checks the opening patrol and ownership change.

## Rejoin regression

Use the isolated four-window Treneska harness with combat tracing, test pads, street waypoints and the objective fixture. Begin with P1 and P2. Move P2 to (-59.6, 19.73, 9.58) with 400 health, advance objective 13 from P1 and close P2. Keep the host running. Restart P2 and join P3 and P4 from the co-op menu without the mission override. Verify that all guests arrive near P1. Interrupt P4 briefly and confirm that P1 loses and then recovers the seat. Move P1 through P3 to (-149, 10.4, 64) and then (-411.56, 11.45, 87.59). Restart P4 from the title lobby and wait for the far area and roster to settle. Run python tests/rejoin.py from the project root with the four recordings under out/rpg1 through out/rpg4.


### Campaign allies

P1 runs the native campaign ally brain. Guests keep the locally loaded actor for rendering and scripted references. They suppress its AI and independent gunfire, then use host positions, movement and evaluated bones. Ally updates are scoped to the mission and attempt, expire after 400 ms and stay separate from area-specific enemy ownership. A guest must have the corresponding actor loaded. The channel supports twelve campaign allies. The host keeps their skeletons active outside its view. The host repeats the last six ally discharges for up to 300 ms. Guests deduplicate by shot ID and draw the native flash and a tracer from the animated muzzle toward the host aim point. Only the host fires a damage ray.

For an isolated Naszran Town test, use BLACK_TEST_NASZRAN with BLACK_TEST_PAD and BLACK_COMBAT_TRACE. The first mission loads internal map 5. Leave BLACK_TEST_GOALS unset. Walk P4 ahead first, then move P1 while P2 and P3 stay at spawn. Compare the campaign ally key across seats. Check for ally brain skipped and ally sync records on guests only. After a wipe, restart and verify the attempt advances once and encounter waves start at zero.

## Host loss and migration

Every active guest holds an in-memory passive copy. Twice per second P1 sends the campaign goals, transition flags, scoreboard, player poses, equipped weapons, magazines, health, area IDs and ally positions and health. Each active simulator supplies up to 64 enemy positions and health values plus 24 recent death IDs via P1. Each guest retains up to 32 area snapshots and copies its own replicated pickup journal and destruction history. BLACK_TRACE enables standby.log in the working directory.

The copy never drives gameplay. Scope checks cover the host connection, session, mission and attempt. Lost or reordered UDP pages can leave older data until the next refresh. The cache lacks full AI state, physics, script execution, inventory reserves and a restorable checkpoint. It cannot independently resume a mission.

### Automatic handoff during play

Use the same build on every machine. On LAN, P1 shares the active guests' observed IPv4 addresses and UDP ports with the squad. Use a trusted LAN with direct peer reachability. After four seconds without host contact, the lowest active guest seat in the latest team snapshot becomes the candidate. Every other guest listed must send a matching vote to that candidate. A lone guest can continue alone. Voting stops after 30 seconds without a fresh snapshot. A shared failure screen or next-mission briefing can transfer if all voters agree on the attempt and page. A pending join, conflicting page, partial launch, missing vote or port conflict keeps LAN clients in recovery.

The LAN candidate opens the usual three host ports, becomes P1 and sends repeated confirmation to the remaining guests. Those guests keep their seat numbers. The old host must rejoin manually using a vacant seat. A six-second HUD message identifies the new host. The promotion runs in the live mission and keeps local actors, scripts, objectives, inventory, pickup records and destruction. Enemy controllers are reassigned. The promoted player's score moves to P1. The departed host's score is discarded. Recent changes since the last snapshot can be lost.

On Server, EOS chooses the next lobby owner. The game keeps the lobby and room code, rebuilds peer connections and moves the elected player to P1. A pause in gameplay packets alone cannot elect a second host. Wait for EOS to detect the departure. Clients already loading a different mission may need to rejoin. Copies sharing one Epic identity over a local pipe cannot inherit the lobby. Test Server migration with separate Epic device identities.

This is best-effort failover. A partition can leave the original host running separately, especially with two players. On LAN, a missing designated successor, mismatched rosters or NAT blocking guest-to-guest traffic can prevent migration. There is no automatic reconciliation of two divergent games. It does not serialize internal AI tasks, script stacks or restore a checkpoint after all instances close.

For a regression test, start four isolated games on the same mission with BLACK_TRACE. Check matching standby sequences. Close P1, confirm a single promotion of P2 and a new session on P3 and P4. Damage an enemy from P3 and kill it from P4. Compare the enemy death and drop IDs. Repeat by closing each successive host, checking the roster after each change.

## Encounter checks

Host target scans include living guests for scripted and tower soldiers. The host adds 12.5 points per metre inside 20 metres to the native score of each visible player, including the host. A four-metre difference balances the ordinary 50-point current-target bonus when other factors match. The game still chooses the target. This adjustment does not spawn soldiers. Check each encounter with P1 out of sight. For burning objects, turn away before ignition and turn back within 45 seconds and 120 metres. The client needs a matching loaded object and local effect resource to replay the attachment. These two cases still need live verification across missions.

### Four-player targeting check

Run four local seats with BLACK_TEST_PAD, BLACK_TEST_STREET and BLACK_COMBAT_TRACE. Use BLACK_TEST_INVINCIBLE for sustained exposure. For a stress test on the selected mission, BLACK_TEST_SPREAD offers extra encounters on the host. It bypasses story order, so repeat any apparent failure with normal triggers. Keep the other three players behind cover and rotate each seat through the same exposed location. For a moving patrol, reposition relative to its facing between passes.

Run `python tests/ai_targets.py path/to/host/combat.log` with one or more host logs. The table counts firearm discharges by native class and selected seat. A zero cell returns a nonzero exit code, including when a class never appeared. Rocket counts use the last recorded target at launch. Neither column measures damage. Compare individual enemy keys in the trace to distinguish a single soldier switching targets from several soldiers firing at different players. Test equal exposure with all four visible separately before drawing conclusions about preference.

### Diagnosing a co-op crash

If Windows writes a game dump, look in `CrashDumps` beside `BLACK.exe`. Run
`python tools/coop_crash.py path/to/Black.dmp` from the source tree. Compare
the output on each affected PC. Times are relative to the last recorded
event on that PC. Map numbers are internal level IDs, so Bridge is 7.

The host and clients each keep up to 256 recent records in memory. These
include mission attempts, player positions and health, ping, enemy count,
rocket launches, explosions and death body creation. The game adds no
network traffic for this. The history is available when the dump contains
module data. Older builds lack this history. Keep raw dumps private because
they can also contain unrelated process memory.
