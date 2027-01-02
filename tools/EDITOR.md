# BLACK Map Editor

Run tools/Editor.cmd. This local desktop tool uses Python 3.12, NumPy, PySide6 Essentials, PyOpenGL, Pillow and SciPy. Install embreex for shadow tracing. It reads extracted map data from assets/levels. Neither Blender nor BLACK.exe needs to be running.

Choose a mission and streamed area. Click a mesh to select it. Shift-click to select multiple objects. Some scenery is joined into a single mesh, and some props use approximate shapes.

- Orbit with middle mouse, pan with Shift + middle mouse and zoom with the wheel. Press F to frame selection.
- Press Shift + backtick to fly. Look with the mouse, move with WASD, descend with Q and rise with E. Shift accelerates. Scroll to change speed. Enter accepts and Esc restores the starting view.
- Drag an axis handle or use G to move, R to rotate or S to scale. X, Y and Z constrain the operation. Hold Ctrl to snap or Shift for fine adjustment. Confirm with left click or Enter. Esc cancels.
- Ctrl + Z undoes and Ctrl + Shift + Z redoes.
- Save As creates a .blackscene project for the current area under out/maps by default. Keep the original level files for reopening. OBJ exports visible layers.

Projects are editor files. Experimental Unit copy writes a separate binary for offline inspection only. It can move render geometry and prop placements but does not rebuild static collision, culling or lighting. It rejects hidden objects, scaled props and collision edits. Do not install experimental copies over the original game files.

Shift+D duplicates in place and selects the copies. Press G to move them. Ctrl+C copies the current selection and Ctrl+V places copies ahead of the camera. The clipboard stays within this editor window. X or Delete removes objects. Ctrl+Z undoes deletion. H hides and Alt+H reveals hidden objects only.

Select one wall mesh, prop or glass pane and click **Edit triangles**. Click a triangle to select it. Shift-click toggles additional faces. Press X or Delete to remove the orange faces. Esc or Enter returns to object mode. Keep at least one triangle, or exit triangle mode to delete the entire object.

Cuts affect only that placement, even with **Apply to matching props** checked. Ctrl+Z and Ctrl+Shift+Z undo and redo cuts on that mesh while editing. **Restore all** restores the selected mesh’s original triangles, including after reopening the project. Projects and Versus layouts store the removed triangle IDs. OBJ exports omit those faces. This changes visual geometry only. Collision stays intact and Unit copy rejects triangle edits.

Open Object library to browse placed props from all missions. Double-click a thumbnail to add it ahead of the camera. Added and deleted objects are supported by projects and OBJ exports only.

Textures displays decoded static materials. Original lighting multiplies those textures by the original baked lightmaps. Props use mesh UVs. Unresolved textures are left unassigned. Enable Apply to matching props in area to update every placement of the same resource. Select an object and use the Texture dropdown to override the match in your project. Cross-area copies match textures by name when available. The Glass layer shows breakable panes individually. Turn it off to select through windows. Edited glass requires a project or OBJ export.

Choose **Rebaked lighting** or click **Rebake scene** to preview changed shadows. After the first bake, edits refresh in the background. Wait for “Updating shadows...” to disappear before comparing with **Original lighting**. Saving a baked project requests a fresh preview when reopened. No lightmaps are written to game files.

## Gameplay layers

Campaign reads StUnit script records. Click labels or double-click the scene list to frame a marker. Select Trigger to see oriented bounds. AI records include potential and inactive spawns. Wave and objective links are inferred from script references, not runtime activation or verified sequencing. Pickup labels are preliminary.

Versus excludes campaign markers and scripts from the exported layout. Switch back to review them. Choose a placement, aim at a surface and click Add at centre. Rotate with R then Z. Scale volumes with S. Use Save As for an editable project. Export Versus layout writes area-relative scenery edits plus placement data in editor coordinates, with supported modes based on required markers. The game does not yet import these layouts or enforce the volumes. Original game files remain unchanged.
In Campaign, open Script links and select a marker. References lists outbound links in record order. Referenced by traces incoming links. Double-click coloured rows to frame the linked point. Dashed lines connect spatial references through intermediate nodes. These links do not predict runtime execution order, conditions or navigation paths.

Wireframe controls are viewport-only. Shift+Z toggles the selected meshes and lets you click through them. Select them again in the scene list to restore their fill. Z toggles the whole scene and preserves individual settings. Click near an edge to select in scene wireframe. Alt+Z restores all fills. During a transform Z still locks the vertical axis.

## How the lighting preview works

Veblensk Unit 01 has 21 grayscale lightmaps ranging from 64 to 256 pixels per side. Its 296 type-1 mesh batches use a 28-byte vertex with position, diffuse UV and lightmap UV. The atlas is an 8-bit Xbox swizzled texture stored 128 bytes after its header. The editor decodes it and multiplies the material colour by the lightmap using the second UV set. The baked brightness alone does not identify the individual lamps, exposure or bounce settings.

For edits, the preview maps atlas pixels and filter borders back to the original triangles. It compares visibility of moved, copied or removed geometry against the remaining scene using 64 directions. Where a shadow lifts, it estimates the exposed brightness from nearby surfaces with matching orientation, plane and similar remaining occlusion. Walls, slopes and floors can receive shadows. The local search extends six metres around each edit. Unloaded units and unmapped surfaces cannot contribute full lighting.

Veblensk additionally tests direct visibility toward the yellow ring at 142° azimuth from +X toward +Y and 11° elevation. The fitted brightness model uses 55 ambient, minus 21 times local occlusion, plus 202 times sky exposure and 139 times direct exposure. The model was fit on 25,700 original texels and had a root mean square error of 44 out of 255 on 10,300 held-out texels. These coefficients are estimates. The preview preserves the shipped bake outside changed shadows and uses face-corner estimates for moved textured meshes. Moved textured meshes use 128 directions per face corner to measure how much ambient light reaches the surface. Nearby walls and lids attenuate the sampled ambient light. Direct light uses a separate shadow ray. Veblensk blends the ambient estimate toward 86 for upward-facing surfaces before occlusion. Other missions use local shadows and sampled lighting without the Veblensk sun.
