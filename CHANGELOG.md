# Version 1.4.1

## Features

- **Mini Radar:** New Player Arrow Size slider.

## Fixes

- **Floor Slice:** Item, container and corpse icons from floors above you are now hidden too.
- **Loot Beams:** Lighter on FPS near many bodies, and at most 24 beams show on screen at once, nearest first.
- **Marker Pictures:** Saved in your Documents folder instead of MO2's Overwrite, or in any folder set with `PictureFolder` in `CustomMarkers.ini`.

# Version 1.4.0

## Features

- **Hold Regions:** Hover a hold on the world map to highlight its area and see its details in a banner. You can also show all holds in colour at once. The banner marks Imperial and Stormcloak holds.
- **Danger Level:** Hover a dungeon to see its enemy level. Skulls warn when it is above yours.
- **Custom Fonts:** New Roboto Condensed text and Cinzel headings. To use your own, replace `CustomMarkers_en.ttf` for text and `CustomMarkers_en_display.ttf` for headings.
- **Mini Radar:** Quest labels are easier to read and you can pick a Classic or Ring Radar Layout.
- **Gilded Frames:** The Mini Radar, its label and Inspect have a new gold look. Each can be turned off.
- **Mini Radar:** Set the View Distance separately for indoors and outdoors.
- **Inspect:** Look at a marker or door to see its name and set a route to it.
- **Inspect:** Step through containers, loot, corpses, ingredients and people, one category at a time.
- **Inspect:** The Radar view now turns with the camera. Set Orientation to Fixed North to keep the old view.
- **Legend:** Choose how the icons look on both map Legends: 3D, Shadow, Glow or Gloss.
- **Panel Style:** Style the List panel and both Legends together, and choose how they look when collapsed. The Gilded background matches the full stat card.
- **Hover Card:** The full card has a new look, with its own background, border, text and icon colors. Custom pins use it too.
- **Settings:** Both settings menus are easier to find your way around, with new Map Hover options.
- **Marker Pictures:** The full stat card shows a picture of each place you visit, taken in your own game. Bind Take Picture to retake one.
- **Dear ImGui:** Updated to 1.93.0.

## Fixes

- **Map Hover:** Hovering markers is much more responsive, and the stat card no longer blinks or stutters on the first hover of a city.
- **Controller:** The controller now works across all our map panels, Inspect and the settings window. Typing notes still needs a keyboard.
- **Mini Radar and Inspect:** Dragons stay visible while flying.
- **Compatibility:** Overlays hide while a Magelight UI or Prisma UI page is open.
- **Destination Route:** Routes to doors on raised steps, as in Riften, now follow the walkways.

# Version 1.3.9

## Features

- **Toggle HUD:** One key hides all overlays. Works on its own, and with Party Sheet it also hides Party Sheet's HUD, even on the same key.
- **Mini Radar:** Indoors, the radar label names the nearest chest, corpse, loot or NPC you face. Setting Name Nearby Things Indoors.

## Fixes

- **Stat Card:** Mistveil Keep shows its Castle service again.
- **Mini Radar and Inspect:** Emptied chests and corpses no longer show, searched ones with loot left show dimmed.
- **World Map:** Fort Dawnguard, Forgotten Vale, Giant's Grove and other markers from DLC or mod areas can be hovered and clicked again on the 3D map.
- **World Map:** A vanilla destination left from Map Takeover Off or an older save no longer stays on the map and compass or opens the "move your marker" box.
- **Mini Radar:** New Other Containers toggle hides crates and other unlisted containers, such as those from Dynamic Things Alternative.
- **Mini Radar:** Radar label shows names and objectives as the game writes them instead of all caps.

# Version 1.3.8

## Features

- **Destination Route:** A walking route to your destination on Inspect mode and the world map, with ground mist along the way.
- **Door Destination Icons:** Load doors on the Mini Radar and Inspect can show the PNG Icon Injector icon for where they lead. Off by default.
- **Mini Radar:** New Label Color setting, a banner-style label, and label icons in their PNG Icon Injector color.
- **Mini Radar:** Facing a nearby load door names where it leads on the radar label, with its door icon.
- **Local Map Look:** Sharp Framing (with strength slider) and Floor Slice for the Mini Radar and Inspect. Map look and full screen moved to Local Map Enhanced.
- **Mini Radar and stat card:** Long quest names wrap onto several lines instead of running across the screen.
- **Local Map Entities and Legend:** The game local map shows actors, loot, containers, corpses and ingredients with name cards on hover, plus a movable Legend to show or hide each type, with its own Show Local Map Legend setting.
- **Collapse Map Panels key:** C now collapses or expands the List panel and Legend together on the world map, and the Legend on the local map. Both Legends show the key on their chevron.
- **About page and install notice:** New About page in the mod menu, and a one-time message when a new version is installed.
- **Map Takeover:** New General setting for use with other map mods like Detailed MiniMap. Full, Shared (vanilla card and controls, Shift+Right-click for marker menus) or Off. Applies at once.

## Fixes

- **Inspect:** Radar view scrolls smoothly as you walk instead of jumping on each map refresh.
- **Mini Radar and Inspect:** Smooth map fade-in now also works alongside mods that change the local map's color format.
- **Destination:** No longer clears early when you pass right above or below the destination, such as on stairs.
- **Hotkeys:** Inspect, Mini Radar and Loot Beam keys no longer block the same key in menus or on the map.

# Version 1.3.7

## Features

- **Mini Radar:** Rim icons can use PNG Icon Injector's map marker colors.
- **Appearance:** New Highlight and Tab Color settings for hover and list panel tabs. Minor design tweaks.
- **Stat card:** Sweeping the cursor quickly across the map no longer flashes stats card.
- **Stat card:** New look: title on the image, services as named icons, long Player Home lists shortened.

## Fixes

- **Auto-Travel Integration:** Local Map Upgrade's move/remove box no longer pops up in the local map.
- **Legend:** Shops, inns and smiths added by mods like Atlas Map Markers now come under Shops (needs po3 Tweaks).
- **Mini Radar:** Hides during OStim and other scenes that take control of the player.
- **Loot Beams:** Dropped or disarmed weapons wait a moment before their beam shows.

# Version 1.3.6

## Features

- **Loot Beams:** Added ore veins, keys, ammo and spell tomes. Read books are hidden.

## Fixes

- **Active Quests:** Quests with several current objectives list each one.
- **Mini Radar:** Quest label shows the objective of the marker you face.

# Version 1.3.5

## Features

- **Loot Beam Blacklist:** Location keywords can be blacklisted by name, e.g. `LocTypePlayerHouse` hides beams in all player homes.
- **Mini Radar:** SVG player arrow icon.

## Fixes

- **Icons:** Small icons look sharper.
- **HUD Overlays:** HUD Stays visible while using furniture.
- **Crash logs:** The DLL now reports its exact version.

# Version 1.3.4

## Features

- **Auto-Travel Integration:** Optional setting lets AutoMove and AutoHorse travel to your Custom Markers destination.

## Fixes

- **Map hover:** Markers are clickable right after panning or opening the vanilla map.
- **Hover Range:** Default raised to 40 for smoother hovering on the vanilla map.
- **Right-click menu:** The marker icon stays zoomed while its right-click menu is open.
- **Translations:** Add Marker icon names, "No target", the Min Gold Value slider and the List panel fallback name can now be translated.
- **Mini Radar rim:** The square radar's rim corners now match the map's rounding instead of growing with the band.

# Version 1.3.3

## Features

- **Icon Tint:** Colour setting for door and loot icons on the Mini Radar and Inspect.
- **Radar icons:** Sharper SVG icons at large sizes; cleaner edges at small sizes.
- **Beacon Style:** Choose Wisp, Gold or Blue for destination beacons.

## Fixes

- **Cleared badges:** Now show on every clearable location, including Giant Camps and dungeons retyped by CoMAP.
- **Mini Radar label icon:** No longer breaks up at small label sizes.
- **Active Quests titles:** Titles show the real name instead of text like `<alias=questGiverAlias>`.


# Version 1.3.2

## Features

- **`tm` support:** Mini Radar, beacons, loot beams and Look & Pin now hide with the console `tm` command.

## Fixes

- **Companions crash:** Fixed a crash when opening the List panel with a broken NPC record in the load order.

# Version 1.3.1

## Features

- **Stat card rows:** Distance, Boss, Quests, Services and Player Home, each with its own toggle.
- **Stat card layout:** Long values wrap. Marker image width is now a minimum width in pixels.
- **Spouse and companions:** Shown on the stat card and in the List panel Overview; click to pan. Supports SFF, AFT and NFF.
- **SVG icons:** A `.svg` is used when the `.png` of the same name is missing.
- **Icons:** Cleaner edges at small sizes. Entity Icon Size goes up to 48 (radar) and 80 (Inspect); defaults 22 and 26.

## Fixes

- **SmoothCam:** Fixed a hook conflict causing slow loads and occasional combat lockups.
- **AE marker count:** Overview stats and Cleared badges no longer read past the end of the marker list.
- **Icon sampling:** Mip bias -1 in `Renderer.cpp`; ease to -0.5 if icons shimmer.

# Version 1.3.0

## Features
- **Book loot beams:** Added Books to Loot Types, disabled by default, using the existing book icon and loot-beam filters.
- **Loot beam appearance:** Added separate Bottom width, Top width, and Ground glow settings for Modern and Wisp in both settings menus, with original defaults preserved.
- **Legacy of the Dragonborn loot beams:** With The Curator's Companion, loose museum items show dedicated New, Found, or Displayed icons in their original colors, with blue, amber, or green beams respectively. Other loot keeps its usual icon.
- **Track Dropped Weapons:** Weapons that leave your inventory into the world, such as from a disarm or a drop script, get a violet loot beam so they can be found in grass. The beam shows during combat and ignores Min Gold Value, range, Floor Band, and discovery. On by default. Confirmed in-game for inventory and console drops, including mid-combat.
- **Mini Radar compass directions:** N, E, S, and W letters sit just outside the radar rim and rotate with Follow Camera. Their size follows Body Scale. Toggle with Show Compass Directions, on by default.
- **Mini Radar location name:** The current location name shows under the radar in the same style as the Inspect title, sized by Title Scale. Toggle with Show Location Name, on by default.

## Fixes

- **Loose-item loot beam anchors:** Beams follow the settled model position, fixing gaps above dropped armor when its reference position remains higher. Confirmed in-game on armor, boots, weapons, and a necklace on steps.
- **Dialogue History compatibility:** Fixed Custom Markers overlays remaining visible over Dialogue History's full-history window. Overlays hide while history is open and return when it closes. Confirmed in-game.
- **Ash Spawn loot beams:** Fixed missing beams on lootable ash piles by reading the linked dead actor's inventory and anchoring the beam to the pile. Confirmed in-game, including hide-after-looting and hide-after-inspecting.
- **Active Quests click-to-pan:** Position fallbacks now respect the engine's eligible quest targets, fixing The Blessings of Nature selecting the wrong destination from inside Whiterun. Confirmed on several regular and miscellaneous objectives in Tamriel and Barrow of the Wyrm in Wyrmstooth. Quest collection now runs through a coalesced game task, with cached rows invalidated on map closure and save-session changes.
- **Off-screen destination arrow:** Fixed the arrow jumping between opposite screen edges as the destination passes behind the camera.
- **Mini Radar position range:** Position X and Y sliders now end exactly where the radar meets the screen edge, in both the standalone settings and SKSE Menu Framework. Fixes ultrawide displays (5120x1440 report) where the radar could not be moved to the right edge. Confirmed at 1080p with 100% and 150% interface scale.
- **MapMenu Extension compatibility:** While the extension's world picker is open, all Custom Markers map elements hide (pins, badges, hover panel, List panel, Legend) and right-click no longer opens our menus. They return when it closes. The List panel follows worldspace switches made through the extension. Confirmed in-game.
- **Active Quests across worldspaces:** Quests whose target is inside an interior now resolve to that interior's exterior entrance even when the player is in a different worldspace. Barrow of the Wyrm is clickable on the Wyrmstooth map while standing in Tamriel, where vanilla's Show on Map is unavailable. Confirmed in-game with no regressions across the tracked quests.

# Version 1.2.9

## Features
- **Mini Radar loot icons:** Added 150 ms fade-in, 200 ms fade-out, and softer visibility near the radar edge.
- **Mini Radar and Inspect - Transition fog of war:** Added a short dissolve between map snapshots to soften terrain and fog-of-war reveals.
- **Mini Radar view cone:** Shortened the cone and softened its far edge so more of the map stays visible.
- **Mini Radar and Inspect entity icons:** Added configurable background, border, padding, 3D shading, and shadow for loot, containers, corpses, and ingredients. Door icons keep their plain style. The controls appear in both settings menus under Entity Icon Style, alongside a collapsible General section.
- **Icon Design:** Split Shadow from 3D Icons in HUD Settings and SKSE Menu Framework. Tint, raised shading, and icon shadow can be adjusted independently; existing choices carry over.
- **Show Meta:** Added a toggle to hide Type, Hold, Bounty, and Cleared on map-marker hover cards.
- **Loot Beam Designs:** Added Modern and Wisp styles in standalone HUD Settings and SKSE Menu Framework. Modern keeps the 1.2.8 beam and remains the default; Wisp uses a shorter, softer plume and a quieter icon.
- **Hide After Inspecting:** Loot beams stay hidden for the session after opening a chest or corpse's full search menu, even when no item is taken. On by default; QuickLoot previews do not count. Confirmed in-game.
- **List Panel design:** Minor design tweaks
- **List Panel hint:** When the panel is hidden on the world map, a top-right reminder shows its current hotkey.

## Fixes

- **Quest markers in Mini Radar and Inspect:** Nearby visible targets now take priority within the existing marker limit, so distant quests do not hide a local objective. Confirmed in-game.
- **Look & Pin beacons in elevated cities:** Keep the placement's surface height instead of anchoring the beacon below raised streets. Confirmed on several Solitude building placements.

# Version 1.2.8
## Features
- **Mini Radar Orientation:** Added Fixed North and Follow Camera modes in HUD Settings and SKSE Menu Framework. Follow Camera rotates the map and markers with the camera in both Circle and Square shapes; Inspect remains North-Up.
- **Controller support:** Added configurable Inspect controls in standalone HUD Settings and SKSE Menu Framework. On the map, A/Cross activates List tabs and Legend controls, RB/R1 opens context menus for markers, local doors, and terrain, and A/Cross selects menu and note-dialog controls. B/Circle dismisses context menus or standalone HUD Settings. Marker names and notes still use keyboard text entry. Basic controls confirmed in-game.
- **Quest marker icons:** Mini Radar and Inspect show `activemarker.png` for direct quest targets and `active.png` for targets behind a load door. Confirmed in-game.

## Fixes
- **Square Mini Radar:** Fixed diagonal gaps in the rotating map backdrop.
- **Skyrim 1.6.640 Compass Navigation Overhaul markers:** Resolve the compass locations-type and marker-count globals through the matching Address Library database so custom markers reach CNO on 1.6.640 while preserving the existing runtime paths.
- **Better Carriage Destinations:** Undiscovered locations can be selected from the carriage map and show BCD's fare confirmation, while ordinary map clicks still suppress the vanilla "Place marker?" prompt.

## Diagnostics
- **Skyrim 1.5.97 AddMarker crash (2026-09-24):** Extended opt-in `HUDMarkerLog` crash capture with entry/jump-chain bytes, relay destinations, and allocation/image ownership. Hook behavior is unchanged; build and affected-user validation remain pending.

# Version 1.2.7
## Features
- **Master Interface Scale:** Added an `Interface Scale` slider (50% to 200%, default 100%) in HUD Settings and SKSE Menu Framework that scales Mini Radar, Inspect Overlay, World Beacon, Loot Beam, Look & Pin, and core world/local-map marker geometry and text.
- **Master Interface Scale (World Beacons):** Extended interface scaling to in-world destination beacons and edge indicators. Scales pillar widths, bottom fade, diamond badge radius, destination icon, edge arrow, border, offsets, and label/distance text while preserving world-space height, ground anchors, fade distances, arrival clearing, and occlusion.
- **Master Interface Scale (Loot Beams):** Extended interface scaling to in-world loot beams. Scales feathered beam widths, ground-contact stroked ring radii and line thicknesses, diamond badge frame radius, and item icons while preserving world-space length, range, reveal, floor band, and occlusion culling.
- **Master Interface Scale (Look & Pin):** Extended interface scaling to the Look & Pin reticle and placement preview. Scales reticle ring radius, ticks, line thicknesses, drop-shadow offsets, ghost-pin geometry, message offsets, and distance/prompt text while preserving raycasting, collision checks, terrain march, hold timing, and placed marker positions.
- **Master Interface Scale (Map Markers):** Extended interface scaling to world/local-map custom pins, hover bounds, destination rings, favorite/note/cleared badges, pan-to pulse rings, and the local-map exit indicator. Keeps `Marker Icon Scale` as a separate visual-size control so custom pins retain their normal base size at `100%`; confirmed on native 4K and a 4K client with a 1080p Display Tweaks target.
- **Master Interface Scale (List Panel):** Extended interface scaling to the world-map List panel, including its frame, tabs, rows, scrolling layout, icons, destination badges, text, hover bands, delete controls, hit targets, and drag footprint. Saved position and percentage-based height settings remain logical inputs. Confirmed on native 4K and a 4K client with a 1080p Display Tweaks target.
- **Master Interface Scale (Map Filters):** Extended interface scaling to the Map Filters panel, including its frame, expanded and collapsed layouts, icons, text, hover bands, tooltips, and hit targets while preserving its saved position, collapse animation, and filtering behavior. Confirmed on native 4K and a 4K client with a 1080p Display Tweaks target.
- **Master Interface Scale (Marker Dialogs):** Extended interface scaling to custom-marker placement and editing, vanilla-marker notes, and world/local-map category pickers. Dialog geometry, text, controls, icon cells, waypoint glyphs, and hit targets scale together while preserving normalized placement and input behavior. Confirmed on native 4K and a 4K client with a 1080p Display Tweaks target, including numbered and colored local-map glyphs.
- **Master Interface Scale (Context Menus):** Extended interface scaling to the empty-terrain, custom-marker, vanilla-marker, and local-door context menus. Popup padding, spacing, borders, text, rows, and hit targets scale together while preserving cursor anchoring and menu actions. Confirmed on native 4K and a 4K client with a 1080p Display Tweaks target.
- **Master Interface Scale (Map Hover Surfaces):** Extended interface scaling to world/local custom-pin hover panels, the vanilla-marker stat card and optional image, map-owned tooltips, and local-map exit labels. Confirmed on native 4K at `200%` and a 4K client with a 1080p Display Tweaks target at `100%`.
- **Fresh Kill Loot Beam Delay:** Added a 5-second hold before loot beams appear on newly killed enemies, preventing beams from popping up prematurely during death or killmove animations.
- **Versioned Startup Log:** The first `CustomMarkers.log` line now records both the plugin version and detected Skyrim runtime.

## Fixes
- **Missing UI translations:** Added English translation keys for Interface Scale, Clear On Arrival, Hide After Looting, Brightness, and the note-dialog title, and localized the corresponding standalone HUD Settings and SMF labels.
- **SSE Display Tweaks 4K-to-1080p UI scaling:** Preserved the `3840x2160` to `1920x1080` submission transform for Inspect, cursor, map-hover, and click alignment while compensating fixed-pixel master-scale geometry. Confirmed at `100%` interface scale with Glance and Inspect correctly sized.
- **Scaled map UI polish:** Normalized List-panel category PNG, waypoint, and fallback icons to the requested row footprint, and vertically centered collapsed Map Filters tooltips at higher interface scales.
- **HUD hidden during scripted cutscenes:** Gated gameplay HUD overlays (Mini Radar, Inspect Overlay, World Beacons, Look & Pin reticle, and Loot Beams) behind `MenuUtils::AreFightingControlsDisabled()` to ensure they stay hidden during cutscenes, intro scenes, and scripted events where player combat controls are locked.
- **Skyrim 1.6.640 Mini Radar crash:** Select the TES loaded-area bounds layout at the actual 1.6.1130 structure boundary, preventing snapshot refresh from passing an invalid bounds pointer to the local-map camera. Confirmed fixed by the affected 1.6.640 user; Skyrim 1.5.97, 1.6.1170, and 1.7.104 retain their existing offsets.

# Version 1.2.5

## Features
- **Mini Radar Size:** Increased maximum radar size from 300px to 500px.
- **Coin Purse Loot Beams:** Added dedicated coin-purse detection, icon support, and an independent toggle in standalone HUD Settings and SKSE Menu Framework.
- **Loot Beam Blacklist:** Added additive INI-based exclusions under `Data/SKSE/Plugins/CMMBlacklist/` to suppress beams for specific container bases (such as wardrobes), placed references, cells, and location hierarchies.

## Fixes
- **Skyrim 1.5.97 HUD Marker Diagnostics:** Corrected the `AddMarker` hook's Boolean return contract and added `[Logging] HUDMarkerLog=1` to capture the selected detour scheme, trampoline, resume address, and post-load hook integrity. The developer's 1.5.97 baseline selected `VALLOC2`, copied the complete 14-byte prologue, resumed at `target+0xE`, and remained unchanged through `kDataLoaded`; 1.6.1170 and 1.7.104 also passed load/save-load/gameplay smoke tests. Affected-user confirmation and the final 1.5.97 crash fix are pending.
- **Falmer Chest Loot Beams:** Added exact model recognition for regular and boss Falmer chests whose mesh names do not contain `chest`. Runtime confirmation remains pending.
- **Mini Radar Tree Flickering:** Preserve and restore each loaded tree's exact switch-node index after every offscreen snapshot while retaining the existing render-mode and accumulator restoration. Confirmed working in-game with zero flicker by affected users across SE 1.5.97, AE 1.6.1170, and AE 1.7.104.
- **Creature Corpse Loot Beams:** Fixed beams remaining over fully looted Frost Giants and other creatures with hidden weapons.
- **Quest Marker Target Resolution:** Fixed distant exterior targets panning to the player's nearby city or hold exit when clicked from an interior. True interior targets still prefer their precise exterior entrance. Confirmed with The Staff of Magnus and Bleak Falls Barrow.

# Version 1.2.4
## Features
- I’ve added a test build for the **tree-flickering issue**. Please keep Mini Radar enabled and test somewhere the flickering normally occurs. Let me know whether it still happens, and send your latest CustomMarkers.log after testing. The fix keeps the radar working normally and corrects render state after it refreshes.
- **Inspect Activation:** Added Hold or Toggle activation for the Inspect Overlay in both standalone HUD Settings and SKSE Menu Framework. Escape closes Inspect when Toggle is selected.
- **HUD Visibility Hotkeys:** Added unbound-by-default toggle keys for Mini Radar and Loot Beams in standalone HUD Settings and SKSE Menu Framework.
- **Persistent List Panel:** The world-map List panel now remembers its C-key show/hide state across map sessions and game restarts.

## Fixes
- **Undiscovered Map Marker Stat Cards:** Restored stat cards for undiscovered (black icon) markers on the world map, matching vanilla behavior where location names remain visible on hover.

# Version 1.2.3
## Features

- **SKSE Menu Framework:** Added complete HUD Settings support in the Mod Control Panel. Custom Markers map overlays hide while SMF is open and return when it closes.
- **Optional Settings Hotkey:** The standalone HUD Settings hotkey can be unbound when settings are accessed through SMF.
- **Radar and Inspect Opacity:** Matched both backfills at 230/255 beneath the engine's partially transparent local-map snapshot. Transition fading remains unchanged.

## Fixes

- **Skyrim 1.5.97 Local-Map Placement:** Fixed `Add Marker Here` failing to open the note dialog because `NiCamera::WindowPointToRay` used the AE Address Library ID on SE. Confirmed in-game on Skyrim 1.5.97.
- **Dwarven Large Chest Loot Beams:** Fixed large Dwarven chests using `DweContainer01.nif` not being recognized as loot-beam chests.

# Version 1.2.2
## Features

- **Hide After Looting:** Added an optional loot-beam setting that hides a chest or corpse beam after the first item is taken. Opening the loot menu without taking anything keeps the beam. Confirmed in-game on chests and corpses.
- **Clear on Arrival:** Added an optional destination setting that clears the active destination upon entering the configured `Fade Near` radius. Vanilla and manual custom markers remain, while temporary Look & Pin and Inspect markers are removed. Confirmed in-game across all destination types.

## Fixes

- **Dwarven Small Chest Loot Beams:** Fixed small and jewelry Dwarven chests using `DweContainter02.nif` not being recognized as loot-beam chests. Confirmed in-game in Mzinchaleft.
- **Fully Looted Creature Corpse Beams:** Fixed beams remaining on fully looted creatures when hidden non-playable equipment, such as `ArmorChaurusSpitSkin`, remained in engine inventory. Confirmed in-game on a Chaurus in Mzinchaleft.
- **PrivateProfileRedirector** Fixed settings resets and lost panel positions when PrivateProfileRedirector is installed by migrating `CustomMarkers.ini` persistence to SimpleIni.

# Version 1.2.1
## Features
- **Active Miscellaneous Objectives:** Added miscellaneous objectives to the map List panel. Dynamically resolve alias tokens as the vanilla.

## Fixes
- Fix Scaleform cursor visibility persistence

# Version 1.2

## Features
- **Cursor diagnostics** so that we can find what's causing double cursor issues. set `[Logging] Level=info` and `CursorVerboseLog=1`

## Fixes

- **SSE Display Tweaks Upscaling:** Fixed blank Radar and Inspect backgrounds by preserving the existing local-map render targets. Corrected overlay scaling so custom map pins, badges, and animated rings stay aligned during map tilt and movement, with accurate cursor clicks. Confirmed in-game at 0.75 resolution scale.

# Version 1.1

## Features
- **General Settings Tab:** Restored the General tab in the settings menu (`X`) as a central hub for all major feature and visibility toggles (Beacons, Loot Beams, Look & Pin, Radar, Inspect, Path Tracking, and Map options).
- **Master Feature Toggles:** Added toggles for Path Tracking (`[PathTracking] Enabled`) to turn off recording entirely, and Map Badges (`[Markers] EnableBadges`) to show or hide favorite stars and note dots on vanilla markers.
- **Inspect Overlay Path Toggle:** Pressing the path tracking key (default `T`) while holding the Inspect Overlay (`N`) in interior cells now pauses or resumes path tracking without opening the vanilla Wait menu. Adds on-screen status feedback under the quick-mark hint.
- **Glance Radar Shape:** Added a Circle or Square shape option for the mini radar (`[NavigationOverlay] GlanceShape`). Circle remains the default; Square uses fixed rounded corners. Custom markers, destinations, and active quest markers retain their directional 8 px border alignment in both shapes.
- **Path Trail Performance:** Disabling path tracking now skips all trail processing and point projection behind the scenes instead of just hiding the drawn line.
- **Minimap Snapshot Diagnostic Telemetry:** Added `[Logging] MinimapSnapshotLog` INI setting for detailed diagnostics on snapshot generation, camera frustums, viewports, UV crop bounds, and throttled GPU readback pixel statistics.
- **Loot Beam Min Gold Value Range:** Expanded the in-game settings slider for minimum loose loot gold value from 500 up to 5,000 gold to match the INI upper bound.
- **Input diagnostics**: set `[Logging] Level=info` and `InputVerboseLog=1`
