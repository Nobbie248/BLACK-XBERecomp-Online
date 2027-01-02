# BLACK Map Editor

Run tools/Editor.cmd. This local desktop tool uses Python 3.12, NumPy, PySide6 Essentials, PyOpenGL, Pillow and SciPy. Install embreex for shadow tracing and Test play. It reads extracted map data from assets/levels. Neither Blender nor BLACK.exe needs to be running.

Choose a mission and streamed area. Click a mesh to select it. Shift-click to select multiple objects. Some scenery is joined into a single mesh, and some props use approximate shapes.

- Orbit with middle mouse, pan with Shift + middle mouse and zoom with the wheel. Press F to frame selection.
- Press Shift + backtick to fly. Look with the mouse, move with WASD, descend with Q and rise with E. Shift accelerates. Scroll to change speed. Enter accepts and Esc restores the starting view.
- Drag an axis handle or use G to move, R to rotate or S to scale. X, Y and Z constrain the operation. Hold Ctrl to snap or Shift for fine adjustment. Confirm with left click or Enter. Esc cancels.
- Ctrl + Z undoes and Ctrl + Shift + Z redoes.
- Save As creates a .blackscene project for the current area under %LOCALAPPDATA%\BlackCoopBuild\Maps by default. Older files can still be opened from out/maps. If a save fails, the editor tries a separate recovery file in the default folder and shows the path. Hover over the status bar to see the active project path. Keep the original level files for reopening. OBJ exports visible layers.

Projects are editor files. Experimental Unit copy writes a separate binary for offline inspection only. It can move render geometry and prop placements but does not rebuild static collision, culling or lighting. It rejects hidden objects, scaled props and collision edits. Do not install experimental copies over the original game files.

Shift+D duplicates in place and selects the copies. Press G to move them. Ctrl+C copies the current selection and Ctrl+V places copies ahead of the camera. The clipboard stays within this editor window. X or Delete removes objects. Ctrl+Z undoes deletion. H hides and Alt+H reveals hidden objects only.

Select one wall mesh, prop or glass pane and click **Edit triangles**. Click a triangle to select it. Shift-click toggles additional faces. Press A to select all faces on the object. Press X or Delete to remove selected faces. Esc or Enter returns to object mode. Keep at least one triangle, or exit triangle mode to delete the entire object.

Use **Flip faces** (N) to reverse the selected triangles. Cyan shows faces pointing toward the camera and pink shows their backs. **Mirror U** (U) and **Mirror V** (V) reflect the texture horizontally or vertically across the selected region. Select both triangles of a panel together to keep the image continuous. The original lighting coordinates stay attached to their corners.

Cuts and flips affect only that placement, even with **Apply to matching props** checked. Ctrl+Z and Ctrl+Shift+Z undo and redo cuts on that mesh while editing. **Restore all** restores the selected mesh’s original triangles, including after reopening the project. Projects and Versus layouts store the removed triangle IDs. OBJ exports omit those faces. Visual cuts affect the edited geometry preview. The separate map collision stays intact. Unit copy rejects triangle edits.

Open Object library to browse placed props from all missions. Double-click a thumbnail to add it ahead of the camera. Added and deleted objects are supported by projects and OBJ exports only.

Textures displays decoded static materials. Original lighting multiplies those textures by the original baked lightmaps. Props use mesh UVs. Unresolved textures are left unassigned. Enable Apply to matching props in area to update every placement of the same resource. Select an object and use the Texture dropdown to override the match in your project. Cross-area copies match textures by name when available. The Glass layer shows breakable panes individually. Turn it off to select through windows. Edited glass requires a project or OBJ export.

Choose **Rebaked lighting** or click **Rebake scene** to preview changed shadows. After the first bake, edits refresh in the background. Wait for “Updating shadows...” to disappear before comparing with **Original lighting**. Saving a baked project requests a fresh preview when reopened. Build PVP1 writes the rebake into the local test map. Original game assets stay unchanged.

## Edit collision

Select one or more surfaces, props or panes and click **To collision**. Each becomes an independent map collider at its current position, using its remaining triangles. Leave **Keep mesh** checked to retain the visual object or clear it for an invisible barrier. The editor selects the new shapes in Map collision. Press Ctrl+Z to undo the whole conversion. Existing map collision stays in place.

Click **Edit collision** beside **Test play**. **All collision** shows map triangles, prop and glass shapes, and any Versus blockers and kill volumes. Use the dropdown to isolate a type. **Edited walls / preview** shows the alternative walls used in the visible mesh test. The map flag filters show raw triangle values from this unit. Their gameplay meanings are unknown.

- Click **Vertices** or press **1** in the collision viewport. Click the white dots in order around a gap, then press **F** to create a separate map collider. You can combine corners from different shapes. Three corners make one triangle. Larger outlines are split into triangles facing the camera, so view a floor from above. A map flag filter applies that flag to new faces. Other views use flag 0.
- Click a numbered corner again to deselect it. **Backspace** removes the last pick, right-click clears the outline and **Esc** returns to shape selection. **Ctrl+Z** undoes a completed fill. **F** still frames your selection outside vertex mode.
- **Ctrl+C** copies selected shapes or selected faces in triangle mode. **Ctrl+V** pastes ahead of the camera. **Shift+D** duplicates in place. The copies stay selected. Use **G** to position them. Pasted collision meshes are independent of the visible models and solid in both Test play modes. Blockers and kill volumes keep their Versus behavior. Copying from **Show removed only** creates active collision and leaves the source removed.
- Click a shape and use **G**, **R** or **S** to move, rotate or scale it. **Reset offset** realigns linked collision with its visible mesh. Moving a map shape or a Versus volume edits the shape itself.
- Choose **Edit triangles**, click faces and Shift-click to add more. **X** removes the selected collision faces for this placement. Removing the last face disables that collider. Outside triangle mode, **X** removes the selected collision shapes. Kill volumes are closed boxes and can only be edited as whole volumes.
- **Show removed only** displays removed collision in red. Select a shape or individual faces and press **X** to restore them. **Ctrl+Z** also undoes the last change.
- **F5** starts Test play on the map collision layer when available. The filter only changes what you edit. The full collision layer remains active in the test. Choose **Done collision** to return to the textured scene.

Save these edits in the .blackscene project. They apply to local Test play. The editor does not rebuild the game's native collision tree.

## Test play

Press **F5** or click **Test play** to walk the current unit, including unsaved edits. This solo preview uses the editor and embreex. It leaves the project, current camera and game files alone. Select a Versus spawn before starting to try it first. Without a spawn the test searches for clear ground near the centre of the view.

- Use WASD and mouse look. Hold Shift to run or Ctrl to crouch. Tab releases the mouse. Click to resume and press Esc to return to editing.
- Press E near a marked pickup. The preview checks reach and line of sight, then removes the pickup for this run and updates the inventory. In Versus, P toggles the original campaign pickups for comparison.
- Press R to reset all pickups and return to the spawn. N cycles through valid spawns and the editor view. Blockers stop movement and kill volumes reset the run.
- Press C to compare edited meshes with the separate Collision layer. Both include placed props, glass and Versus blockers. V draws nearby collision edges in green. F1 toggles help.

The test uses a 0.31 m radius, 1.8 m standing height, 0.34 m step and 1.35 m pickup reach. These are preview settings. The game runtime, NPC scripts, combat and native inventory do not run here. Triangle cuts affect the edited mesh. If a gap is still blocked in Collision layer mode, inspect the separate collision faces in the editor.

## Gameplay layers

Campaign reads StUnit script records. Click labels or double-click the scene list to frame a marker. Select Trigger to see oriented bounds. AI records include potential and inactive spawns. Wave and objective links are inferred from script references, not runtime activation or verified sequencing. Pickup labels are preliminary.

Versus excludes campaign markers and scripts from the exported layout. Switch back to review them. Choose a placement, aim at a surface and click Add at centre. Rotate with R then Z. Scale volumes with S. Use Save As for an editable project. Export Versus layout writes area-relative scenery edits plus placement data in editor coordinates, with supported modes based on required markers. The game does not yet import these layouts or enforce the volumes. Original game files remain unchanged.
In Campaign, open Script links and select a marker. References lists outbound links in record order. Referenced by traces incoming links. Double-click coloured rows to frame the linked point. Dashed lines connect spatial references through intermediate nodes. These links do not predict runtime execution order, conditions or navigation paths.

Wireframe controls are viewport-only. Shift+Z toggles the selected meshes and lets you click through them. Select them again in the scene list to restore their fill. Z toggles the whole scene and preserves individual settings. Click near an edge to select in scene wireframe. Alt+Z restores all fills. During a transform Z still locks the vertical axis.

## Test PVP1 in BLACK

Open Veblensk Unit 01 in Versus mode and click **Build PVP1**. This replaces the local test slot with the current edits, including unsaved changes. Save your editable project separately. To rebuild the saved project from the repository root, run `python -B tools/map_editor/arena.py` with the editor dependencies installed.

Choose **Versus → Test PVP1** at the title screen. This solo test uses the first DM spawn or the normal Veblensk start if none is placed. Quit to the main menu before rebuilding. BLACK reads the local unit from `out/build/release/hdd/X/Versus` and returns to the original disc files when you leave.

The build supports static mesh edits, prop placement and map collision. New triangles reuse slots freed by cuts. The compiler can also use space freed by welding identical positions, subject to the unit’s size and collision tree limits. Face flips and texture mirrors compile on static surfaces. Props and glass retain their native rendering in BLACK. Their face edits are available in the editor and OBJ export. Copied props use removed prop slots. PVP1 skips campaign weapons, ammo, health and collectibles. The original mission briefing, audio and objective text can still run. Multiplayer rules, custom pickup markers and other missions are outside this test.

Weapon traces use a separate packed mesh. Building PVP1 updates bullet impacts and close-wall checks from static surfaces, including their collision offsets and cuts. Map collision and invisible movement blockers remain separate. To move a solid wall, move both its visible surface and its movement collider.

Enable **Rebaked lighting** before building to recompute the changed lightmaps from the current scene. Moved and copied lightmapped surfaces get new lighting coordinates. Unmapped geometry and dynamic props retain their native game lighting. Building can take several seconds.

## How the lighting preview works

Veblensk Unit 01 has 21 grayscale lightmaps ranging from 64 to 256 pixels per side. Its 296 type-1 mesh batches use a 28-byte vertex with position, diffuse UV and lightmap UV. The atlas is an 8-bit Xbox swizzled texture stored 128 bytes after its header. The editor decodes it and multiplies the material colour by the lightmap using the second UV set. The baked brightness alone does not identify the individual lamps, exposure or bounce settings.

For edits, the preview maps atlas pixels and filter borders back to the original triangles. It compares visibility of moved, copied or removed geometry against the remaining scene using 64 directions. Where a shadow lifts, it estimates the exposed brightness from nearby surfaces with matching orientation, plane and similar remaining occlusion. Walls, slopes and floors can receive shadows. The local search extends six metres around each edit. Unloaded units and unmapped surfaces cannot contribute full lighting.

Veblensk additionally tests direct visibility toward the yellow ring at 142° azimuth from +X toward +Y and 11° elevation. The fitted brightness model uses 55 ambient, minus 21 times local occlusion, plus 202 times sky exposure and 139 times direct exposure. The model was fit on 25,700 original texels and had a root mean square error of 44 out of 255 on 10,300 held-out texels. These coefficients are estimates. The preview preserves the shipped bake outside changed shadows and uses face-corner estimates for moved textured meshes. Moved textured meshes use 128 directions per face corner to measure how much ambient light reaches the surface. Nearby walls and lids attenuate the sampled ambient light. Direct light uses a separate shadow ray. Veblensk blends the ambient estimate toward 86 for upward-facing surfaces before occlusion. Other missions use local shadows and sampled lighting without the Veblensk sun.
