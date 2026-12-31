// In-game ImGui settings configuration window.
#include "SettingsMenu.h"
#include "PNGIIBridge.h"
#include "Settings.h"
#include "SettingsWidgets.h"
#include "MapDrawHelpers.h"  // MapDraw::ColorEdit4Hex (also pulls in MapTheme.h)
#include "MapTheme.h"
#include "MapMarkerRenderer.h"  // IsMapFading()
#include "InputHandler.h"       // bind-row key names + the capture globals
#include "LocalizationManager.h"
#include "BackgroundManager.h"
#include "MenuUtils.h"
#include "PartySheetState.h"
#include "InputHook.h"
#include "GlanceBounds.h"
#include "MarkerFilterHook.h"
#include "RadarEntityRows.h"
#include <imgui.h>
#include <SKSE/SKSE.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>

namespace SettingsMenu {
    static std::atomic<bool> g_isVisible{ false };
    static std::atomic<Host> g_host{ Host::None };
    static float g_toastTimer = 0.0f;
    static bool g_wasDraggingMenu = false; // edge-detect drag-release for auto-persist
    static bool g_wasVisible = false; // edge-detect open to reset the active tab

    bool IsVisible() { return g_isVisible.load(); }
    bool IsGameplayHosted() { return g_isVisible.load() && g_host.load() == Host::Gameplay; }

    static bool MapOpen(RE::UI* ui) {
        return ui && ui->IsMenuOpen(RE::MapMenu::MENU_NAME);
    }

    void Hide(const char* reason) {
        if (!g_isVisible.load() && g_host.load() == Host::None) {
            return;
        }
        logger::debug("SettingsMenu closed (reason: {})", reason ? reason : "unknown");
        g_isVisible.store(false);
        g_host.store(Host::None);
        g_wasVisible = false;
        g_hkCaptureCb = nullptr;
        InputHook::ClearSettingsHotkeyLatch();
        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().ClearInputKeys();
        }
    }

    bool Show() {
        if (g_isVisible.load()) {
            return true;
        }

        auto* ui = RE::UI::GetSingleton();
        if (!ui) {
            logger::debug("SettingsMenu open rejected: UI singleton missing");
            return false;
        }
        if (IsMapFading()) {
            logger::debug("SettingsMenu open rejected: map fading");
            return false;
        }

        const Host host = MapOpen(ui) ? Host::Map : Host::Gameplay;

        if (host == Host::Map) {
            // Block opening while SkyUI's Find Location finder is up
            if (auto mapMenu = ui->GetMenu<RE::MapMenu>()) {
                auto& root = mapMenu->GetRuntimeData2()->mapMovie;
                if (root.IsObject() || root.IsDisplayObject()) {
                    RE::GFxValue lf, shown;
                    if (root.GetMember("_locationFinder", &lf) &&
                        lf.GetMember("_bShown", &shown) &&
                        shown.GetBool()) {
                        logger::debug("SettingsMenu open rejected: SkyUI location finder active");
                        return false;
                    }
                }
            }
            if (ui->IsMenuOpen(RE::JournalMenu::MENU_NAME) ||
                ui->IsMenuOpen(RE::Console::MENU_NAME) ||
                ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
                logger::debug("SettingsMenu open rejected: modal menu open over map");
                return false;
            }
        } else if (host == Host::Gameplay) {
            if (MenuUtils::ShouldBlockOverlay()) {
                logger::debug("SettingsMenu open rejected: overlay blocked by active menu");
                return false;
            }
            if (PartySheetState::IsFullscreenPanelOpen()) {
                logger::debug("SettingsMenu open rejected: Party Sheet fullscreen panel open");
                return false;
            }
        }

        g_host.store(host);
        g_isVisible.store(true);
        logger::debug("SettingsMenu opened (host: {})", host == Host::Map ? "Map" : "Gameplay");
        return true;
    }

    bool Toggle() {
        if (g_isVisible.load()) {
            Hide("toggle");
            return true;
        }
        return Show();
    }

    static char g_toastMessage[256] = "";

    enum class Tab { General, Hotkeys, Appearance, Map, PathTracking, RadarInspect, Beacons, Count };
    static Tab g_activeTab = Tab::General;

    // Gold sub-section label inside a panel. Matches the note dialog / filter
    // panel title color so the whole family reads as one UI.
    static void SectionLabel(const char* text) {
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, MapTheme::kDlgTitleText());
        ImGui::SeparatorText(text);
        ImGui::PopStyleColor();
    }

    struct FlowItem { std::string label; bool* value; bool disabled = false; };
    static void CheckboxFlow(const FlowItem* items, int count) {
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float right   = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (int i = 0; i < count; ++i) {
            ImGui::BeginDisabled(items[i].disabled);
            ImGui::Checkbox(items[i].label.c_str(), items[i].value);
            ImGui::EndDisabled();
            if (i + 1 < count) {
                const float glyph = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
                const float nextW = glyph + ImGui::CalcTextSize(items[i + 1].label.c_str(), nullptr, true).x;
                if (ImGui::GetItemRectMax().x + spacing + nextW < right) {
                    ImGui::SameLine();
                }
            }
        }
    }

    static void DrawTabs(Settings* settings) {
        struct TileDef { Tab tab; std::string label; };
        const std::string genLabel = LocalizationManager::Get("Settings.TabGeneral");
        const TileDef tiles[] = {
            { Tab::General,      genLabel == "Settings.TabGeneral" ? "General" : genLabel },
            { Tab::Hotkeys,      LocalizationManager::Get("Settings.TabHotkeys")      },
            { Tab::Appearance,   LocalizationManager::Get("Settings.TabAppearance")   },
            { Tab::Map,          LocalizationManager::Get("Settings.TabMap")          },
            { Tab::PathTracking, LocalizationManager::Get("Settings.TabRouteTracking") },
            { Tab::RadarInspect, LocalizationManager::Get("Settings.TabRadarInspect") },
            { Tab::Beacons,      LocalizationManager::Get("Settings.TabBeamsBeacons") },
        };

        const float gap   = UIScale::Px(4.0f);
        const float padX  = ImGui::GetStyle().FramePadding.x;
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

        bool first = true;
        for (const auto& t : tiles) {
            const float width = ImGui::CalcTextSize(t.label.c_str()).x + padX * 2.0f;
            if (!first && ImGui::GetItemRectMax().x + gap + width <= right) ImGui::SameLine();
            first = false;
            const bool active = (g_activeTab == t.tab);
            ImGui::PushStyleColor(ImGuiCol_Button,        active ? MapTheme::kDlgHeaderActive() : MapTheme::kDlgHeaderBg());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? MapTheme::kDlgHeaderActive() : MapTheme::kDlgHeaderHover());
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,  MapTheme::kDlgHeaderActive());
            if (ImGui::Button(t.label.c_str(), ImVec2(width, 0.0f))) {
                g_activeTab = t.tab;
                // Auto-persist the tile choice (like window pos) so it survives a
                // reopen without needing the Save button.
                settings->menuActiveTab = static_cast<std::int32_t>(t.tab);
                settings->SavePositions();
            }
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar(2);
    }

    // ---- Per-tab content panels ----

    // Which bind row is capturing, by row id. Only one binds at a time.
    static std::string g_bindingId;

    static void RenderBindRow(Settings* settings, const char* label, const char* id,
                              std::int32_t* keyField, std::int32_t* modField,
                              bool allowUnbound = true) {
        if (!g_bindingId.empty() && !g_hkCaptureCb) {
            g_bindingId.clear();
        }

        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        ImGui::SameLine(190.0f);

        const std::string btnId = std::string("##bind_") + id;

        if (g_bindingId == id) {
            ImGui::TextColored(MapTheme::kDlgTitleText(), "%s",
                               LocalizationManager::Get("Settings.PressAnyKey").c_str());
            ImGui::SameLine();
            if (ImGui::Button((LocalizationManager::Get("Settings.Cancel") + btnId).c_str())) {
                g_bindingId.clear();
                g_hkCaptureCb = nullptr;
            }
            return;
        }

        std::string lbl = (allowUnbound && *keyField < 1)
            ? LocalizationManager::Get("Settings.Unbound")
            : InputHandler::FormatHotkeyWithModifier(*keyField, *modField);
        lbl += btnId;

        if (ImGui::Button(lbl.c_str())) {
            g_bindingId = id;
            g_hkCaptureArmedAt = std::chrono::steady_clock::now();
            g_hkCaptureCb = [settings, keyField, modField, idCopy = std::string(id)](std::uint32_t code) {
                *keyField = static_cast<std::int32_t>(code);
                *modField = static_cast<std::int32_t>(InputHandler::GetHeldModifier());
                settings->Save();
                if (g_bindingId == idCopy) g_bindingId.clear();
            };
        }
        // Right-click clears just the modifier (back to a plain key), not the bind.
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            *modField = 0;
            settings->Save();
        }
        if (allowUnbound && *keyField >= 1) {
            ImGui::SameLine();
            if (ImGui::SmallButton((LocalizationManager::Get("Settings.Unbind") + btnId).c_str())) {
                *keyField = -1;
                *modField = 0;
                settings->Save();
            }
        }
    }

    static void RenderControllerButtonRow(Settings* settings, const char* label,
                                          const char* id, std::int32_t* field) {
        const std::string unbound = LocalizationManager::Get("Settings.Unbound");
        const char* names[] = {
            unbound == "Settings.Unbound" ? "Unbound" : unbound.c_str(),
            InputHandler::DIKToKeyName(266), InputHandler::DIKToKeyName(267),
            InputHandler::DIKToKeyName(268), InputHandler::DIKToKeyName(269),
            InputHandler::DIKToKeyName(270), InputHandler::DIKToKeyName(271),
            InputHandler::DIKToKeyName(272), InputHandler::DIKToKeyName(273),
            InputHandler::DIKToKeyName(274), InputHandler::DIKToKeyName(275),
            InputHandler::DIKToKeyName(276), InputHandler::DIKToKeyName(277),
            InputHandler::DIKToKeyName(278), InputHandler::DIKToKeyName(279),
            InputHandler::DIKToKeyName(280), InputHandler::DIKToKeyName(281)
        };
        int current = (*field >= 266 && *field <= 281) ? *field - 265 : 0;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        ImGui::SameLine(190.0f);
        ImGui::SetNextItemWidth(140.0f);
        const std::string comboId = std::string("##controller_") + id;
        if (ImGui::Combo(comboId.c_str(), &current, names, IM_ARRAYSIZE(names))) {
            *field = current == 0 ? -1 : current + 265;
            settings->Save();
        }
    }

    static void RenderControllerGestureRow(Settings* settings, const char* id, std::int32_t* field) {
        const std::string single = LocalizationManager::Get("Settings.ControllerSinglePress");
        const std::string doublePress = LocalizationManager::Get("Settings.ControllerDoublePress");
        const std::string longPress = LocalizationManager::Get("Settings.ControllerLongPress");
        const char* gestures[] = { single.c_str(), doublePress.c_str(), longPress.c_str() };
        int current = std::clamp(*field, 0, 2);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", LocalizationManager::Get("Settings.ControllerOpenGesture").c_str());
        ImGui::SameLine(190.0f);
        if (SettingsWidgets::SegmentedPicker(id, &current, gestures, IM_ARRAYSIZE(gestures))) {
            *field = current;
            settings->Save();
        }
    }

    static void RenderControllerInspectSettings(Settings* settings) {
        SectionLabel(LocalizationManager::Get("Settings.InspectHold").c_str());
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerOpenInspect").c_str(), "inspect_open",
                                  &settings->controllerInspectOpenButton);
        RenderControllerGestureRow(settings, "##controller_inspect_gesture", &settings->controllerInspectOpenGesture);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerAddMarker").c_str(), "inspect_add_marker",
                                  &settings->controllerInspectAddMarkerButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerSwitchView").c_str(), "inspect_switch_view",
                                  &settings->controllerInspectSwitchViewButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.PathTrackingKey").c_str(), "inspect_path_tracking",
                                  &settings->controllerInspectPathTrackingButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.SetRoute").c_str(), "inspect_route",
                                  &settings->controllerInspectRouteButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.PreviousCategory").c_str(), "inspect_previous_category",
                                  &settings->controllerInspectPreviousCategoryButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.NextCategory").c_str(), "inspect_next_category",
                                  &settings->controllerInspectNextCategoryButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.InspectZoomIn").c_str(), "inspect_zoom_in",
                                  &settings->controllerInspectZoomInButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.InspectZoomOut").c_str(), "inspect_zoom_out",
                                  &settings->controllerInspectZoomOutButton);
        ImGui::TextDisabled("%s", LocalizationManager::Get("Settings.ControllerBackClose").c_str());

        SectionLabel(LocalizationManager::Get("Settings.TakePicture").c_str());
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.TakePicture").c_str(), "take_picture",
                                  &settings->controllerTakePictureButton);
        RenderControllerGestureRow(settings, "##controller_picture_gesture", &settings->controllerTakePictureGesture);
    }

    static void PanelGeneral(Settings* settings) {
        if (!settings) return;

        {
            const std::string modeFull   = LocalizationManager::Get("Settings.MapModeFull");
            const std::string modeShared = LocalizationManager::Get("Settings.MapModeShared");
            const std::string modeOff    = LocalizationManager::Get("Settings.MapModeOff");
            const char* mapModes[] = { modeFull.c_str(), modeShared.c_str(), modeOff.c_str() };
            SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.MapMode").c_str(), &settings->mapMode, mapModes, IM_ARRAYSIZE(mapModes));
            static const char* const kModeDescKeys[] = {
                "Settings.MapModeFullDesc", "Settings.MapModeSharedDesc", "Settings.MapModeOffDesc" };
            const int descIndex = std::clamp(settings->mapMode, 0, 2);
            ImGui::BeginDisabled(true);
            ImGui::TextWrapped("%s", LocalizationManager::Get(kModeDescKeys[descIndex]).c_str());
            ImGui::EndDisabled();
        }
        const bool mapOff = settings->mapMode == 2;

        SectionLabel(LocalizationManager::Get("Settings.TabBeacons").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.ShowLootBeams"), &settings->lootBeamVisible },
                { LocalizationManager::Get("Settings.ShowBeacons"),   &settings->navBeaconVisible },
                { LocalizationManager::Get("Settings.EnableLookPin"), &settings->lookPinEnabled },
            };
            CheckboxFlow(items, 3);
        }

        SectionLabel(LocalizationManager::Get("Settings.GlanceRadarHeader").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.ShowIndoors") + "##glance_gen",  &settings->navGlanceInteriorVisible },
                { LocalizationManager::Get("Settings.ShowOutdoors") + "##glance_gen", &settings->navGlanceExteriorVisible },
            };
            CheckboxFlow(items, 2);
        }

        SectionLabel(LocalizationManager::Get("Settings.InspectModeHeader").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.ShowIndoors") + "##inspect_gen",  &settings->navInspectInteriorVisible },
                { LocalizationManager::Get("Settings.ShowOutdoors") + "##inspect_gen", &settings->navInspectExteriorVisible },
            };
            CheckboxFlow(items, 2);
        }

        SectionLabel(LocalizationManager::Get("Settings.TabPathTracking").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.EnablePathTracking"),             &settings->enablePathTracking },
                { LocalizationManager::Get("Settings.ShowOnLocalMap") + "##gen",       &settings->pathTrailVisible, mapOff || !settings->enablePathTracking },
                { LocalizationManager::Get("Settings.ShowOnGlanceRadar") + "##gen",    &settings->navGlanceShowTrail, !settings->enablePathTracking },
                { LocalizationManager::Get("Settings.ShowOnInspectOverlay") + "##gen", &settings->navInspectShowTrail, !settings->enablePathTracking },
            };
            CheckboxFlow(items, 4);
        }

        SectionLabel(LocalizationManager::Get("Settings.DestinationRouteHeader").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.EnableDestinationRoute"),           &settings->navRouteEnabled },
                { LocalizationManager::Get("Settings.ShowOnInspectOverlay") + "##route", &settings->navRouteShowInspect },
                { LocalizationManager::Get("Settings.ShowOnGlanceRadar") + "##route",    &settings->navRouteShowRadar },
                { LocalizationManager::Get("Settings.ShowOnWorldMap") + "##route",       &settings->navRouteShowWorldMap, mapOff },
                { LocalizationManager::Get("Settings.ShowOnLocalMap") + "##route",       &settings->navRouteShowLocalMap, mapOff },
            };
            CheckboxFlow(items, 5);
        }

        SectionLabel(LocalizationManager::Get("Settings.TabMap").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.EnableBadges"),     &settings->enableBadges,       mapOff },
                { LocalizationManager::Get("Settings.ShowLegend"),       &settings->showFilterPanel,    mapOff },
                { LocalizationManager::Get("Settings.ShowMarkerImages"), &settings->markerImageEnabled, mapOff },
                { LocalizationManager::Get("Settings.ShowListPanel"),    &settings->listPanelEnabled,   mapOff },
                { LocalizationManager::Get("Settings.ShowLocalMapLegend"), &settings->localLegendShown, mapOff },
                { LocalizationManager::Get("Settings.EnableHoldRegions"), &settings->holdRegionsEnabled, mapOff },
            };
            CheckboxFlow(items, 6);
        }
        SectionLabel(LocalizationManager::Get("Settings.SectionOverlays").c_str());
        ImGui::Checkbox(LocalizationManager::Get("Settings.HideInBeastForm").c_str(), &settings->hideInBeastForm);
    }

    static void PanelHotkeys(Settings* settings) {
        if (!settings) return;

        SectionLabel(LocalizationManager::Get("Settings.SectionMap").c_str());
        // SMF remains available if the standalone settings hotkey is unbound.
        RenderBindRow(settings, LocalizationManager::Get("Settings.HudSettings").c_str(), "settings",
                      &settings->menuSettingsKey, &settings->menuSettingsModifier, true);
        RenderBindRow(settings, LocalizationManager::Get("Settings.MarkerListPanel").c_str(), "listpanel",
                      &settings->listPanelKey, &settings->listPanelModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.PathTrackingKey").c_str(), "pathtrack",
                      &settings->pathTrackKey, &settings->pathTrackModifier);
        SectionLabel(LocalizationManager::Get("Settings.SectionNavigationOverlay").c_str());
        RenderBindRow(settings, LocalizationManager::Get("Settings.InspectHold").c_str(), "inspect",
                      &settings->navInspectKey, &settings->navInspectModifier);
        {
            const std::string holdStr = LocalizationManager::Get("Settings.ActivationHold");
            const std::string toggleStr = LocalizationManager::Get("Settings.ActivationToggle");
            const char* modes[] = {
                holdStr == "Settings.ActivationHold" ? "Hold" : holdStr.c_str(),
                toggleStr == "Settings.ActivationToggle" ? "Toggle" : toggleStr.c_str()
            };
            const std::string modeLabel = LocalizationManager::Get("Settings.InspectActivation");
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s:", modeLabel == "Settings.InspectActivation" ? "Activation" : modeLabel.c_str());
            ImGui::SameLine(190.0f);
            if (SettingsWidgets::SegmentedPicker("##inspect_activation", &settings->navInspectActivation, modes, IM_ARRAYSIZE(modes))) {
                settings->Save();
            }
        }
        RenderBindRow(settings, LocalizationManager::Get("Settings.InspectModeToggle").c_str(), "inspectmode",
                      &settings->navInspectModeToggleKey, &settings->navInspectModeToggleModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.QuickMark").c_str(), "quickmark",
                      &settings->navQuickMarkKey, &settings->navQuickMarkModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.SetRoute").c_str(), "inspectroute",
                      &settings->navInspectRouteKey, &settings->navInspectRouteModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.PreviousCategory").c_str(), "inspectpreviouscategory",
                      &settings->navInspectPreviousCategoryKey, &settings->navInspectPreviousCategoryModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.NextCategory").c_str(), "inspectnextcategory",
                      &settings->navInspectNextCategoryKey, &settings->navInspectNextCategoryModifier);

        SectionLabel(LocalizationManager::Get("Settings.SectionShowHide").c_str());
        RenderBindRow(settings, LocalizationManager::Get("Settings.MiniRadarToggleKey").c_str(), "glancetoggle",
                      &settings->navGlanceToggleKey, &settings->navGlanceToggleModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.LootBeamToggleKey").c_str(), "lootbeamtoggle",
                      &settings->lootBeamToggleKey, &settings->lootBeamToggleModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.ToggleHUD").c_str(), "togglehud",
                      &settings->toggleHUDKey, &settings->toggleHUDModifier);
        SectionLabel(LocalizationManager::Get("Settings.SectionLookPin").c_str());
        RenderBindRow(settings, LocalizationManager::Get("Settings.LookPinKey").c_str(), "lookpin",
                      &settings->lookPinKey, &settings->lookPinModifier);
        RenderBindRow(settings, LocalizationManager::Get("Settings.TakePicture").c_str(), "takepicture",
                      &settings->takePictureKey, &settings->takePictureModifier);

        ImGui::Spacing();
        ImGui::Separator();
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.Controller").c_str())) {
            RenderControllerInspectSettings(settings);
        }
    }

    static void PanelAppearance(Settings* settings) {
        SectionLabel(LocalizationManager::Get("Settings.SectionGlobalStyles").c_str());
        // Color edits use NoInputs, so each control is a swatch and label.
        // Keep the next one on this line only when its full label fits.
        auto flowNext = [](const std::string& label) {
            const auto& style = ImGui::GetStyle();
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            const float nextW = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                                ImGui::CalcTextSize(label.c_str()).x;
            if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + nextW < right) {
                ImGui::SameLine();
            }
        };
        MapDraw::ColorEdit3Hex(LocalizationManager::Get("Settings.TitleColor").c_str(), settings->titleColorR, settings->titleColorG,
                               settings->titleColorB);
        flowNext(LocalizationManager::Get("Settings.BodyColor"));
        MapDraw::ColorEdit3Hex(LocalizationManager::Get("Settings.BodyColor").c_str(), settings->bodyColorR, settings->bodyColorG,
                               settings->bodyColorB);
        flowNext(LocalizationManager::Get("Settings.Background"));
        // One background for every map-drawn panel (list panel, Map Filters).
        MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.Background").c_str(), settings->bgColorR, settings->bgColorG,
                               settings->bgColorB, settings->bgColorA);
        flowNext(LocalizationManager::Get("Settings.Border"));
        MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.Border").c_str(), settings->borderColorR, settings->borderColorG,
                               settings->borderColorB, settings->borderColorA);
        static int s_pendingInterfaceScale = -1;
        if (s_pendingInterfaceScale < 0) {
            s_pendingInterfaceScale = settings->interfaceScale;
        }
        if (ImGui::SliderInt(LocalizationManager::Get("Settings.InterfaceScale").c_str(), &s_pendingInterfaceScale, 50, 200, "%d%%")) {
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            settings->interfaceScale = s_pendingInterfaceScale;
            settings->Save();
        } else if (!ImGui::IsItemActive()) {
            s_pendingInterfaceScale = settings->interfaceScale;
        }

        ImGui::SliderFloat(LocalizationManager::Get("Settings.TitleScale").c_str(), &settings->titleScale, 0.5f, 1.35f, "%.2f");
        ImGui::SliderFloat(LocalizationManager::Get("Settings.BodyScale").c_str(),  &settings->bodyScale,  0.5f, 1.35f, "%.2f");
        SectionLabel(LocalizationManager::Get("Settings.SectionBackgroundDesign").c_str());
        const FlowItem backgroundItems[] = {
            { LocalizationManager::Get("Settings.BgShadow"),    &settings->bgShadow },
            { LocalizationManager::Get("Settings.BgGradient"),  &settings->bgGradient },
            { LocalizationManager::Get("Settings.BgVignette"),  &settings->bgVignette },
            { LocalizationManager::Get("Settings.BgHighlight"), &settings->bgHighlight },
            { LocalizationManager::Get("Settings.BgBorder"),    &settings->bgBorder },
        };
        CheckboxFlow(backgroundItems, 5);
    }

    static void PanelMapHover(Settings* settings);
    static void PanelMarkers(Settings* settings);
    static void PanelMarkerImages(Settings* settings);

    static void RenderBackgroundPicker(const char* popupId, std::int32_t& currentIndex,
                                       BackgroundManager::Type type) {
        const int count = BackgroundManager::GetBackgroundCount(type);

        std::string label = (count > 0 && currentIndex >= 1 && currentIndex <= count)
                                ? BackgroundManager::GetBackgroundName(type, currentIndex)
                                : LocalizationManager::Get("Settings.BgNone");

        if (ImGui::Button((label + "##btn" + popupId).c_str())) {
            ImGui::OpenPopup(popupId);
        }

        if (ImGui::BeginPopup(popupId)) {
            ImGui::TextUnformatted(LocalizationManager::Get("Settings.SelectBackground").c_str());
            ImGui::Separator();

            auto entries = BackgroundManager::GetBackgroundEntries(type);
            if (entries.empty()) {
                ImGui::TextDisabled("%s", LocalizationManager::Get("Settings.BgNoneFound").c_str());
            } else {
                const ImGuiWindowFlags childFlags = (static_cast<int>(entries.size()) > 8)
                                                        ? ImGuiWindowFlags_AlwaysVerticalScrollbar
                                                        : 0;
                ImGui::BeginChild("BgGrid", ImVec2(430.0f, 350.0f), false, childFlags);
                constexpr int kCols = 4;
                const auto&   style = ImGui::GetStyle();
                const float   availWidth   = ImGui::GetContentRegionAvail().x;
                const float   totalSpacing = static_cast<float>(kCols - 1) * style.ItemSpacing.x;
                const float   buttonWidth  = std::floor((availWidth - totalSpacing) / static_cast<float>(kCols));
                const float   kW           = std::max(1.0f, buttonWidth - (style.FramePadding.x * 2.0f));
                const float   kH           = std::floor(kW * (160.0f / 90.0f));

                for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
                    if (i % kCols != 0) ImGui::SameLine();
                    ImGui::PushID(i);
                    if (ImGui::ImageButton("##bg", reinterpret_cast<ImTextureID>(entries[i].texture),
                                           ImVec2(kW, kH))) {
                        currentIndex = i + 1;
                        ImGui::CloseCurrentPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", entries[i].filename.c_str());
                    }
                    ImGui::PopID();
                }
                // EndChild is unconditional: BeginChild pushes state even when
                // it returns false, so guarding it leaks the child window.
                ImGui::EndChild();
            }
            ImGui::EndPopup();
        }
    }

    static void PanelMap(Settings* settings) {
        ImGui::Checkbox(LocalizationManager::Get("Settings.ShareDestination").c_str(), &settings->navShareDestination);
        ImGui::SliderFloat(LocalizationManager::Get("Settings.PanelOpenDelay").c_str(), &settings->panelOpenDelay, 0.0f, 3.0f, "%.1f s");
        const std::string onOpenDisc     = LocalizationManager::Get("Settings.PanelOnOpenDisc");
        const std::string onOpenStrip    = LocalizationManager::Get("Settings.PanelOnOpenStrip");
        const std::string onOpenExpanded = LocalizationManager::Get("Settings.PanelOnOpenExpanded");
        const std::string onOpenMinimal  = LocalizationManager::Get("Settings.PanelOnOpenMinimal");
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.PanelStyleHeader").c_str())) {
            ImGui::Indent();
            const std::string bgColor = LocalizationManager::Get("Settings.PanelBgColor");
            const std::string bgImage = LocalizationManager::Get("Settings.PanelBgImage");
            const std::string bgGilded = LocalizationManager::Get("Settings.PanelBgGilded");
            const char* bgModes[] = { bgColor.c_str(), bgImage.c_str(), bgGilded.c_str() };
            SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.PanelBackground").c_str(), &settings->panelBgMode, bgModes, 3);
            if (settings->panelBgMode == static_cast<int>(Settings::PanelBg::Image)) {
                RenderBackgroundPicker("##panelStyleBgPicker", settings->panelBgIndex, BackgroundManager::Type::ListPanel);
            } else {
                ImGui::Checkbox(LocalizationManager::Get("Settings.CustomPanelColors").c_str(), &settings->panelCustomColors);
                if (settings->panelCustomColors) {
                    ImGui::Indent();
                    MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Background") + "##panelStyle").c_str(),
                        settings->panelBgR, settings->panelBgG, settings->panelBgB, settings->panelBgA);
                    MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Border") + "##panelStyle").c_str(),
                        settings->panelBorderR, settings->panelBorderG, settings->panelBorderB, settings->panelBorderA);
                    MapDraw::ColorEdit3Hex((LocalizationManager::Get("Settings.TitleColor") + "##panelStyle").c_str(),
                        settings->panelTitleR, settings->panelTitleG, settings->panelTitleB);
                    MapDraw::ColorEdit3Hex((LocalizationManager::Get("Settings.BodyColor") + "##panelStyle").c_str(),
                        settings->panelBodyR, settings->panelBodyG, settings->panelBodyB);
                    MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.IconTint") + "##panelStyle").c_str(),
                        settings->panelIconTintR, settings->panelIconTintG, settings->panelIconTintB, settings->panelIconTintA);
                    ImGui::Unindent();
                }
            }
            MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.HighlightColor") + "##panelStyle").c_str(),
                settings->highlightColorR, settings->highlightColorG, settings->highlightColorB, settings->highlightColorA);
            ImGui::SameLine();
            MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.TabColor") + "##panelStyle").c_str(),
                settings->tabColorR, settings->tabColorG, settings->tabColorB, settings->tabColorA);
            const std::string foldDefault = LocalizationManager::Get("Settings.CollapsedDefault");
            const std::string foldBanner = LocalizationManager::Get("Settings.CollapsedBanner");
            const char* foldStyles[] = { foldDefault.c_str(), foldBanner.c_str() };
            SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.CollapsedStyle").c_str(), &settings->panelCollapsedStyle, foldStyles, 2);

            SectionLabel(LocalizationManager::Get("Settings.SectionIconDesign").c_str());
            const FlowItem iconEffects[] = {
                { LocalizationManager::Get("Settings.Icons3D") + "##panelStyle",  &settings->legendIcon3D },
                { LocalizationManager::Get("Settings.BgShadow") + "##panelStyle", &settings->legendIconShadow },
                { LocalizationManager::Get("Settings.IconGlow") + "##panelStyle", &settings->legendIconGlow },
                { LocalizationManager::Get("Settings.IconGloss") + "##panelStyle", &settings->legendIconGloss },
            };
            CheckboxFlow(iconEffects, 4);
            ImGui::SliderInt((LocalizationManager::Get("Settings.LegendIconSize") + "##panelStyle").c_str(), &settings->legendIconSizePct, 50, 400, "%d%%");
            ImGui::Checkbox(LocalizationManager::Get("Settings.LegendIconDiscs").c_str(), &settings->legendIconDiscs);
            if (settings->legendIconDiscs) {
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.LegendDiscColor") + "##panelStyle").c_str(),
                                       settings->legendDiscR, settings->legendDiscG, settings->legendDiscB, settings->legendDiscA);
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.LegendRingColor") + "##panelStyle").c_str(),
                                       settings->legendRingR, settings->legendRingG, settings->legendRingB, settings->legendRingA);
            }
            ImGui::Unindent();
        }
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.LegendHeader").c_str())) {
            ImGui::Indent();
            const char* legendOnOpen[] = { onOpenDisc.c_str(), onOpenStrip.c_str(), onOpenExpanded.c_str() };
            SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.PanelOnOpen") + "##legend").c_str(),
                                             &settings->legendOnOpen, legendOnOpen, IM_ARRAYSIZE(legendOnOpen));
            ImGui::Unindent();
        }
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.ListPanelHeader").c_str())) {
            ImGui::Indent();
            const char* listOnOpen[] = { onOpenDisc.c_str(), onOpenMinimal.c_str(), onOpenExpanded.c_str() };
            SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.PanelOnOpen") + "##list").c_str(),
                                             &settings->listPanelOnOpen, listOnOpen, IM_ARRAYSIZE(listOnOpen));
            ImGui::SliderInt(LocalizationManager::Get("Settings.Width").c_str(), &settings->listPanelWidth, 200, 600);
            ImGui::SliderInt(LocalizationManager::Get("Settings.MinHeightPct").c_str(), &settings->listPanelMinHeightPct, 0, 95, "%d%%");
            ImGui::SliderInt(LocalizationManager::Get("Settings.MaxHeightPct").c_str(), &settings->listPanelMaxHeightPct, 30, 95, "%d%%");
            // Overview-tab sub-block toggles. All three live on the Overview tab; off
            // also skips that block's per-frame Refresh(), not just its draw.
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowOverview").c_str(), &settings->listShowOverview);
            if (settings->listShowOverview) {
                ImGui::SameLine();
                ImGui::Checkbox(LocalizationManager::Get("Settings.ShowCompanions").c_str(), &settings->listShowCompanions);
            }
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowActiveQuests").c_str(), &settings->listShowActiveQuests);
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowHolds").c_str(), &settings->listShowHolds);
            ImGui::Unindent();
        }
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.MapHoverHeader").c_str())) {
            ImGui::Indent();
            PanelMapHover(settings);
            ImGui::Unindent();
        }
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.HoldMapHeader").c_str())) {
            ImGui::Indent();
            ImGui::BeginDisabled(!settings->holdRegionsEnabled);
            const std::string optOff     = LocalizationManager::Get("Settings.HoldOptOff");
            const std::string optHovered = LocalizationManager::Get("Settings.HoldOptHovered");
            const std::string optAll     = LocalizationManager::Get("Settings.HoldOptAll");
            const char* holdOptions[] = { optOff.c_str(), optHovered.c_str(), optAll.c_str() };

            ImGui::Checkbox((LocalizationManager::Get("Settings.HoldShowOnFlatMaps") + "##hold").c_str(), &settings->holdShowOnFlatMaps);
            SectionLabel(LocalizationManager::Get("Settings.HoldSectionAreas").c_str());
            const std::string colourPastel   = LocalizationManager::Get("Settings.HoldColourPastel");
            const std::string colourHeraldic = LocalizationManager::Get("Settings.HoldColourHeraldic");
            const std::string colourSingle   = LocalizationManager::Get("Settings.HoldColourSingle");
            const char* colourStyles[] = { colourPastel.c_str(), colourHeraldic.c_str(), colourSingle.c_str() };
            SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.HoldColourStyle") + "##hold").c_str(), &settings->holdColourStyle, colourStyles, IM_ARRAYSIZE(colourStyles));
            ImGui::SliderInt((LocalizationManager::Get("Settings.HoldTintStrength") + "##hold").c_str(), &settings->holdTintStrength, 0, 100);
            ImGui::SliderInt((LocalizationManager::Get("Settings.HoldAreaStrength") + "##hold").c_str(), &settings->holdAreaStrength, 0, 100);

            SectionLabel(LocalizationManager::Get("Settings.HoldSectionBorders").c_str());
            SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.HoldBorders") + "##hold").c_str(), &settings->holdBorders, holdOptions, IM_ARRAYSIZE(holdOptions));
            if (settings->holdBorders != 0) {
                ImGui::SliderInt((LocalizationManager::Get("Settings.HoldBorderWidth") + "##hold").c_str(), &settings->holdBorderWidth, 1, 5);
                const std::string borderSolid = LocalizationManager::Get("Settings.HoldBorderSolid");
                const std::string borderGlow  = LocalizationManager::Get("Settings.HoldBorderGlow");
                const char* borderStyles[] = { borderSolid.c_str(), borderGlow.c_str() };
                SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.HoldBorderStyle") + "##hold").c_str(), &settings->holdBorderStyle, borderStyles, IM_ARRAYSIZE(borderStyles));
            }

            SectionLabel(LocalizationManager::Get("Settings.HoldSectionNames").c_str());
            SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.HoldShowNames") + "##hold").c_str(), &settings->holdShowNames, holdOptions, IM_ARRAYSIZE(holdOptions));
            ImGui::EndDisabled();
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.CustomPinsHeader").c_str())) {
            ImGui::Indent();
            // navInspectPinSize, under Radar & Inspect).
            ImGui::SliderFloat(LocalizationManager::Get("Settings.IconScale").c_str(), &settings->markerIconScale, 0.5f, 2.0f, "%.2f");
            // Unlike scale, the look below follows custom pins onto every surface.
            // Tint alpha is strength: A=0 shows the icon art true, A=255 recolors.
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.PinTint").c_str(), settings->pinTintR, settings->pinTintG,
                                   settings->pinTintB, settings->pinTintA);
            ImGui::Checkbox(LocalizationManager::Get("Settings.Icons3D").c_str(), &settings->iconFx3D);
            ImGui::SameLine();
            ImGui::Checkbox((LocalizationManager::Get("Settings.BgShadow") + "##IconShadow").c_str(), &settings->iconShadow);
            SectionLabel(LocalizationManager::Get("Settings.SectionCustomCardPlacement").c_str());
            ImGui::SliderInt((LocalizationManager::Get("Settings.OffsetX") + "##hover").c_str(), &settings->markerHoverOffsetX, -300, 300);
            ImGui::SliderInt((LocalizationManager::Get("Settings.OffsetY") + "##hover").c_str(), &settings->markerHoverOffsetY, -300, 300);
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.BadgesHeader").c_str())) {
            ImGui::Indent();
            PanelMarkers(settings);
            ImGui::Unindent();
        }
    }

    static void PanelMapHover(Settings* settings) {
        ImGui::SliderInt(LocalizationManager::Get("Settings.HoverRange").c_str(), &settings->markerHoverRange, 0, 150);

        SectionLabel(LocalizationManager::Get("Settings.SectionVanillaCardPlacement").c_str());
        const std::string cardName = LocalizationManager::Get("Settings.HoverCardName");
        const std::string cardFull = LocalizationManager::Get("Settings.HoverCardFull");
        const char* cardModes[] = { cardName.c_str(), cardFull.c_str() };
        int cardChoice = settings->statCardMode - 1;
        SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.HoverCard").c_str(), &cardChoice, cardModes, 2);
        settings->statCardMode = cardChoice + 1;
        const std::string anchorTop    = LocalizationManager::Get("Settings.AnchorTop");
        const std::string anchorBottom = LocalizationManager::Get("Settings.AnchorBottom");
        const std::string anchorLeft   = LocalizationManager::Get("Settings.AnchorLeft");
        const std::string anchorRight  = LocalizationManager::Get("Settings.AnchorRight");
        const char* anchors[] = { anchorTop.c_str(), anchorBottom.c_str(), anchorLeft.c_str(), anchorRight.c_str() };
        SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.Anchor").c_str(), &settings->statCardAnchor, anchors, IM_ARRAYSIZE(anchors));
        ImGui::SliderInt(LocalizationManager::Get("Settings.OffsetX").c_str(), &settings->statCardOffsetX, -300, 300);
        ImGui::SliderInt(LocalizationManager::Get("Settings.OffsetY").c_str(), &settings->statCardOffsetY, -300, 300);
        if (settings->HoverMinimalAtPin()) {
            MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Background") + "##minimalCard").c_str(),
                 settings->minimalBgR, settings->minimalBgG, settings->minimalBgB, settings->minimalBgA);
            ImGui::SameLine();
            MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Border") + "##minimalCard").c_str(),
                 settings->minimalBorderR, settings->minimalBorderG, settings->minimalBorderB, settings->minimalBorderA);
            ImGui::SameLine();
            MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.TextColor") + "##minimalCard").c_str(),
                 settings->minimalTextR, settings->minimalTextG, settings->minimalTextB, settings->minimalTextA);
        }
        if (settings->statCardMode == 2) {
            ImGui::Checkbox(LocalizationManager::Get("Settings.CustomCardColors").c_str(), &settings->cardCustomColors);
            if (settings->cardCustomColors) {
            ImGui::Indent();
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Background") + "##fullCard").c_str(),
                    settings->cardBgR, settings->cardBgG, settings->cardBgB, settings->cardBgA);
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.BorderTint") + "##fullCard").c_str(),
                    settings->cardBorderR, settings->cardBorderG, settings->cardBorderB, settings->cardBorderA);
                MapDraw::ColorEdit3Hex((LocalizationManager::Get("Settings.TitleColor") + "##fullCard").c_str(),
                    settings->cardTitleR, settings->cardTitleG, settings->cardTitleB);
                MapDraw::ColorEdit3Hex((LocalizationManager::Get("Settings.BodyColor") + "##fullCard").c_str(),
                    settings->cardBodyR, settings->cardBodyG, settings->cardBodyB);
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.IconTint") + "##fullCard").c_str(),
                    settings->cardIconTintR, settings->cardIconTintG, settings->cardIconTintB, settings->cardIconTintA);
            ImGui::Unindent();
        }
    }
        if (settings->statCardMode == 2) {
            PanelMarkerImages(settings);
        }

        const bool fullCard = settings->statCardMode == 2;
        const FlowItem rowItems[] = {
            { LocalizationManager::Get("Settings.StatCardRowType"),       &settings->statCardShowType },
            { LocalizationManager::Get("Settings.StatCardRowHold"),       &settings->statCardShowHold },
            { LocalizationManager::Get("Settings.StatCardRowDistance"),   &settings->statCardShowDistance },
            { LocalizationManager::Get("Settings.StatCardRowBounty"),     &settings->statCardShowBounty },
            { LocalizationManager::Get("Settings.StatCardRowCleared"),    &settings->statCardShowCleared },
            { LocalizationManager::Get("Settings.StatCardRowBoss"),       &settings->statCardShowBoss },
            { LocalizationManager::Get("Settings.StatCardRowQuests"),     &settings->statCardShowQuests },
            { LocalizationManager::Get("Settings.StatCardRowServices"),   &settings->statCardShowServices },
            { LocalizationManager::Get("Settings.StatCardRowPlayerHome"), &settings->statCardShowPlayerHome },
            { LocalizationManager::Get("Settings.StatCardRowSpouse"),     &settings->statCardShowSpouse },
            { LocalizationManager::Get("Settings.StatCardRowCompanions"), &settings->statCardShowCompanions },
        };
        if (fullCard) CheckboxFlow(rowItems, 11);
        const std::string unitMetric   = LocalizationManager::Get("Settings.DistanceUnitsMetric");
        const std::string unitImperial = LocalizationManager::Get("Settings.DistanceUnitsImperial");
        const char* distanceUnits[] = { unitMetric.c_str(), unitImperial.c_str() };
        SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.DistanceUnits").c_str(), &settings->statCardDistanceUnits, distanceUnits, IM_ARRAYSIZE(distanceUnits));
        if (fullCard) ImGui::SliderFloat(LocalizationManager::Get("Settings.NotesScale").c_str(), &settings->noteTextScale, 0.5f, 3.0f, "%.2f");

        SectionLabel(LocalizationManager::Get("Settings.HoldSectionBanner").c_str());
        ImGui::Checkbox(LocalizationManager::Get("Settings.ShowHoldBanner").c_str(), &settings->holdBannerEnabled);
        if (settings->holdBannerEnabled) {
            ImGui::SameLine();
            ImGui::Checkbox(LocalizationManager::Get("Settings.HoldHeaderIcons").c_str(), &settings->holdHeaderIcons);
            if (settings->holdHeaderIcons) {
                ImGui::SliderInt((LocalizationManager::Get("Settings.HoldHeaderIconSize") + "##holdHeader").c_str(), &settings->holdHeaderIconPct, 50, 200, "%d%%");
                MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.IconTint") + "##holdHeader").c_str(),
                    settings->holdHeaderIconR, settings->holdHeaderIconG, settings->holdHeaderIconB, settings->holdHeaderIconA);
                const FlowItem bannerIconEffects[] = {
                    { LocalizationManager::Get("Settings.Icons3D") + "##holdHeader",   &settings->holdHeaderIcon3D },
                    { LocalizationManager::Get("Settings.BgShadow") + "##holdHeader",  &settings->holdHeaderIconShadow },
                    { LocalizationManager::Get("Settings.IconGlow") + "##holdHeader",  &settings->holdHeaderIconGlow },
                    { LocalizationManager::Get("Settings.IconGloss") + "##holdHeader", &settings->holdHeaderIconGloss },
                };
                CheckboxFlow(bannerIconEffects, 4);
            }
        }
        if (settings->holdBannerEnabled) {
            ImGui::SliderInt((LocalizationManager::Get("Settings.OffsetX") + "##holdBanner").c_str(), &settings->holdBannerOffsetX, -1000, 1000);
            ImGui::SliderInt((LocalizationManager::Get("Settings.OffsetY") + "##holdBanner").c_str(), &settings->holdBannerOffsetY, 0, 1000);
            ImGui::Checkbox(LocalizationManager::Get("Settings.CustomBannerColor").c_str(), &settings->holdBannerCustomColor);
            if (settings->holdBannerCustomColor) {
                MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.HoldBannerBgColor").c_str(), settings->holdBannerBgR, settings->holdBannerBgG,
                    settings->holdBannerBgB, settings->holdBannerBgA);
            }
        }

    }

    static void PanelPathTracking(Settings* settings) {
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.TabPathTracking").c_str())) {
            ImGui::Indent();
        SectionLabel(LocalizationManager::Get("Settings.SectionTrail").c_str());
        // RGBA: alpha lives in the color itself (picker's alpha bar) rather
        // than a separate slider.
        MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.Color").c_str(), settings->pathTrailColorR, settings->pathTrailColorG,
                               settings->pathTrailColorB, settings->pathTrailColorA);
        ImGui::SliderFloat(LocalizationManager::Get("Settings.Thickness").c_str(), &settings->pathTrailThickness, 1.0f, 8.0f, "%.1f");
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.FadeOlderSegments"), &settings->pathTrailFadeByAge },
                { LocalizationManager::Get("Settings.SmartSpacing"),      &settings->pathTrailSmartSpacing },
            };
            CheckboxFlow(items, 2);
        }
        SectionLabel(LocalizationManager::Get("Settings.SectionCurrentPositionPulse").c_str());
        ImGui::Checkbox(LocalizationManager::Get("Settings.EnablePulse").c_str(), &settings->pathPulseEnabled);
        MapDraw::ColorEdit3Hex(LocalizationManager::Get("Settings.PulseColor").c_str(), settings->pathPulseColorR, settings->pathPulseColorG,
                               settings->pathPulseColorB);
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.DestinationRouteHeader").c_str())) {
            ImGui::Indent();
            ImGui::BeginDisabled(!settings->navRouteEnabled);
            ImGui::Checkbox(LocalizationManager::Get("Settings.AvoidSwimming").c_str(), &settings->navRouteAvoidSwimming);
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowGroundMist").c_str(), &settings->navRouteShowMist);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.RouteColor").c_str(), settings->navRouteColorR,
                                   settings->navRouteColorG, settings->navRouteColorB, settings->navRouteColorA);
            ImGui::SliderFloat(LocalizationManager::Get("Settings.RouteThickness").c_str(), &settings->navRouteThickness, 1.0f, 8.0f, "%.1f");
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.RouteGlowColor").c_str(), settings->navRouteGlowR,
                                   settings->navRouteGlowG, settings->navRouteGlowB, settings->navRouteGlowA);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.RouteChevronColor").c_str(), settings->navRouteChevronR,
                                   settings->navRouteChevronG, settings->navRouteChevronB, settings->navRouteChevronA);
            ImGui::SliderInt(LocalizationManager::Get("Settings.MistPieces").c_str(), &settings->navRouteHazardCount, 1, 40);
            ImGui::SliderFloat(LocalizationManager::Get("Settings.MistSpacing").c_str(), &settings->navRouteHazardSpacing, 100.0f, 1000.0f, "%.0f");
            ImGui::EndDisabled();
            ImGui::Unindent();
        }
    }

    static void EntityColumns(Settings* settings) {
        const std::string radarLabel   = LocalizationManager::Get("Settings.ColumnRadar");
        const std::string inspectLabel = LocalizationManager::Get("Settings.ColumnInspect");
        const float spacing  = ImGui::GetStyle().ItemSpacing.x;
        const float box      = ImGui::GetFrameHeight();
        const float radarW   = std::max(box, ImGui::CalcTextSize(radarLabel.c_str()).x) + spacing;
        const float inspectW = std::max(box, ImGui::CalcTextSize(inspectLabel.c_str()).x) + spacing;
        const float startX   = ImGui::GetCursorPosX();

        ImGui::TextDisabled("%s", radarLabel.c_str());
        ImGui::SameLine(startX + radarW);
        ImGui::TextDisabled("%s", inspectLabel.c_str());

        for (const auto& group : RadarEntityRows::kGroups) {
            SectionLabel(LocalizationManager::Get(group.labelKey).c_str());
            for (int i = 0; i < group.count; ++i) {
                const auto& row = group.rows[i];
                ImGui::PushID(row.labelKey);
                ImGui::Checkbox("##radar", &(settings->*row.radar));
                ImGui::SameLine(startX + radarW);
                ImGui::Checkbox("##inspect", &(settings->*row.inspect));
                ImGui::SameLine(startX + radarW + inspectW);
                ImGui::TextUnformatted(LocalizationManager::Get(row.labelKey).c_str());
                ImGui::PopID();
            }
        }
    }

    static void PanelRadarInspect(Settings* settings) {
        constexpr float kLabelShare = 0.42f;
        ImGui::PushItemWidth(-ImGui::GetContentRegionAvail().x * kLabelShare);

        SectionLabel(LocalizationManager::Get("Settings.SectionHUD").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.HideCompass"),      &settings->navHideCompass },
                { LocalizationManager::Get("Settings.HideCNOQuestList"), &settings->navHideCNOQuestList },
            };
            CheckboxFlow(items, 2);
        }
        ImGui::Spacing();

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.BothViewsHeader").c_str())) {
            ImGui::Indent();
            SectionLabel(LocalizationManager::Get("Settings.SectionVisibility").c_str());
            {
                float rangeMeters = settings->navMarkerRange / Settings::kUnitsPerMeter;
                // Label reads with its value: "Show Markers Within  1000 m".
                if (ImGui::SliderFloat(LocalizationManager::Get("Settings.ShowMarkersWithin").c_str(), &rangeMeters, 100.0f, 5000.0f, "%.0f m")) {
                    settings->navMarkerRange = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            // Count cap on active quest markers (both views). 0 = none. Visible
            // and nearby targets get the slots first; this is not a distance gate.
            ImGui::SliderInt(LocalizationManager::Get("Settings.MaxQuestMarkers").c_str(), &settings->navMaxQuestMarkers, 0, 10);

            SectionLabel(LocalizationManager::Get("Settings.ActorsHeader").c_str());
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ShowAllies"),      &settings->navActorShowAlly },
                    { LocalizationManager::Get("Settings.ShowHostiles"),    &settings->navActorShowHostile },
                    { LocalizationManager::Get("Settings.ShowNeutralNPCs"), &settings->navActorShowNeutral },
                    { LocalizationManager::Get("Settings.ShowWildlife"),    &settings->navActorShowAnimal },
                };
                CheckboxFlow(items, 4);
            }
            ImGui::SliderFloat(LocalizationManager::Get("Settings.DetectionRange").c_str(), &settings->navActorProximityUnits, 200.0f, 4000.0f, "%.0f");

            SectionLabel(LocalizationManager::Get("Settings.EntityIconStyle").c_str());
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.Background").c_str(),
                                   settings->navEntityIconBgR, settings->navEntityIconBgG,
                                   settings->navEntityIconBgB, settings->navEntityIconBgA);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.Border").c_str(),
                                   settings->navEntityIconBorderR, settings->navEntityIconBorderG,
                                   settings->navEntityIconBorderB, settings->navEntityIconBorderA);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.IconTint").c_str(),
                                   settings->navEntityIconTintR, settings->navEntityIconTintG,
                                   settings->navEntityIconTintB, settings->navEntityIconTintA);
            ImGui::Checkbox(LocalizationManager::Get("Settings.Icons3D").c_str(), &settings->navEntityIcon3D);
            ImGui::Checkbox(LocalizationManager::Get("Settings.BgShadow").c_str(), &settings->navEntityIconShadow);
            ImGui::BeginDisabled(!PNGIIBridge::HasDoorDestinations());
            ImGui::Checkbox(LocalizationManager::Get("Settings.DoorDestinationIcons").c_str(), &settings->navDoorDestinationIcons);
            ImGui::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.RadarMapImageHeader").c_str());
            ImGui::TextDisabled("%s", LocalizationManager::Get("Settings.RadarMapImageDesc").c_str());
            ImGui::Checkbox((LocalizationManager::Get("Settings.LookFloorSlice") + "##look").c_str(), &settings->navFloorSlice);
            ImGui::TextDisabled("%s", LocalizationManager::Get("Settings.LookFloorSliceDesc").c_str());
            ImGui::BeginDisabled(!settings->navFloorSlice);
            ImGui::SliderFloat((LocalizationManager::Get("Settings.LookFloorSliceHeight") + "##look").c_str(), &settings->navFloorSliceAboveUnits, 100.0f, 2000.0f, "%.0f");
            ImGui::EndDisabled();
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.GlanceRadarHeader").c_str())) {
            ImGui::Indent();
            int radarLayout = settings->MatchingGlanceLayout();
            {
                const std::string classic = LocalizationManager::Get("Settings.GlanceLayoutClassic");
                const std::string ring = LocalizationManager::Get("Settings.GlanceLayoutRing");
                const char* layouts[] = { classic.c_str(), ring.c_str() };
                if (SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.GlanceLayout").c_str(), &radarLayout, layouts, Settings::kLayoutCount)) {
                    settings->ApplyGlanceLayout(radarLayout);
                }
            }
            ImGui::Spacing();

            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ShowIndoors") + "##glance",  &settings->navGlanceInteriorVisible },
                    { LocalizationManager::Get("Settings.ShowOutdoors") + "##glance", &settings->navGlanceExteriorVisible },
                    { LocalizationManager::Get("Settings.ShowTrail") + "##glance",    &settings->navGlanceShowTrail, !settings->enablePathTracking },
                    { LocalizationManager::Get("Settings.ShowRoute") + "##glance",    &settings->navRouteShowRadar, !settings->navRouteEnabled },
                };
                CheckboxFlow(items, 4);
            }
            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionDisplay").c_str());
            ImGui::SliderInt((LocalizationManager::Get("Settings.Size") + "##glance").c_str(), &settings->navGlanceSize, 100, 500);
            {
                const std::string circle = LocalizationManager::Get("Settings.Circle");
                const std::string square = LocalizationManager::Get("Settings.Square");
                const char* shapes[] = { circle.c_str(), square.c_str() };
                SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.GlanceShape").c_str(),
                             &settings->navGlanceShape, shapes, IM_ARRAYSIZE(shapes));
            }
            {
                const std::string fixedNorth = LocalizationManager::Get("Settings.GlanceFixedNorth");
                const std::string followCamera = LocalizationManager::Get("Settings.GlanceFollowCamera");
                const char* orientations[] = { fixedNorth.c_str(), followCamera.c_str() };
                SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.GlanceOrientation").c_str(),
                             &settings->navGlanceOrientation, orientations, IM_ARRAYSIZE(orientations));
            }
            // World units from disc center to rim. Smaller = zoomed in; also
            // tightens the snapshot frustum pad so the backdrop sharpens.
            ImGui::SliderFloat((LocalizationManager::Get("Settings.ZoomMap") + "##glance").c_str(), &settings->navGlanceRangeUnits, 400.0f, 3000.0f, "%.0f");
            ImGui::SliderFloat((LocalizationManager::Get("Settings.ZoomMapIndoors") + "##glance").c_str(), &settings->navGlanceRangeIndoorUnits, 400.0f, 3000.0f, "%.0f");

            {
                const ImVec2 disp = ImGui::GetIO().DisplaySize;
                const int drawnMaxX = GlanceBounds::maxPosX.load();
                const int drawnMaxY = GlanceBounds::maxPosY.load();
                const int maxX = drawnMaxX >= 0 ? drawnMaxX : std::max(0, static_cast<int>(disp.x) - settings->navGlanceSize);
                const int maxY = drawnMaxY >= 0 ? drawnMaxY : std::max(0, static_cast<int>(disp.y) - settings->navGlanceSize);
                ImGui::SliderInt((LocalizationManager::Get("Settings.PositionX") + "##glance").c_str(), &settings->navGlancePosX, 0, maxX);
                ImGui::SliderInt((LocalizationManager::Get("Settings.PositionY") + "##glance").c_str(), &settings->navGlancePosY, 0, maxY);
                if (ImGui::Button((LocalizationManager::Get("Settings.ResetPosition") + "##glance").c_str())) {
                    settings->navGlancePosX = maxX - 22;
                    settings->navGlancePosY = 22;
                }
            }

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionRim").c_str());
            ImGui::Checkbox((LocalizationManager::Get("Settings.GildedFrame") + "##glance").c_str(), &settings->navGlanceGilded);
            ImGui::BeginDisabled(settings->navGlanceGilded);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.GlanceBorderColor").c_str(),
                                   settings->navGlanceBorderR, settings->navGlanceBorderG,
                                   settings->navGlanceBorderB, settings->navGlanceBorderA);
            ImGui::EndDisabled();
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceRimBand").c_str(), &settings->navGlanceRimBand);
            ImGui::BeginDisabled(!settings->navGlanceRimBand);
            MapDraw::ColorEdit4Hex(LocalizationManager::Get("Settings.GlanceRimBandColor").c_str(),
                                   settings->navGlanceRimBandR, settings->navGlanceRimBandG,
                                   settings->navGlanceRimBandB, settings->navGlanceRimBandA);
            ImGui::EndDisabled();
            ImGui::SliderInt(LocalizationManager::Get("Settings.GlanceRimIconOffset").c_str(), &settings->navGlanceRimIconOffset, -40, 40);
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceShowCardinals").c_str(), &settings->navGlanceShowCardinals);
            ImGui::BeginDisabled(!settings->navGlanceShowCardinals);
            ImGui::SliderInt(LocalizationManager::Get("Settings.GlanceCardinalOffset").c_str(), &settings->navGlanceCardinalOffset, -40, 40);
            ImGui::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.SectionEnemies").c_str());
            ImGui::BeginDisabled(!settings->navActorShowHostile);
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowEnemiesOnRim").c_str(), &settings->navActorHostilesOnRim);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!settings->navActorShowHostile || !settings->navActorHostilesOnRim);
            ImGui::SliderFloat(LocalizationManager::Get("Settings.EnemyRange").c_str(), &settings->navActorHostileRangeUnits, 200.0f, 8000.0f, "%.0f");
            ImGui::SliderInt(LocalizationManager::Get("Settings.EnemyTrackOffset").c_str(), &settings->navGlanceHostileTrackOffset, -40, 40);
            ImGui::Checkbox(LocalizationManager::Get("Settings.EnemyThreatArcs").c_str(), &settings->navActorHostileArcs);
            ImGui::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.SectionRimMarkers").c_str());
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowRimMarkers").c_str(), &settings->navRimMarkersEnabled);
            ImGui::BeginDisabled(!settings->navRimMarkersEnabled);
            ImGui::Checkbox(LocalizationManager::Get("Settings.HideMapMarkersInCombat").c_str(), &settings->navRimMarkersHideInCombat);
            ImGui::Checkbox(LocalizationManager::Get("Settings.RimShowUndiscovered").c_str(), &settings->navRimShowUndiscovered);
            {
                float rangeMeters = settings->navRimMarkerRange / Settings::kUnitsPerMeter;
                if (ImGui::SliderFloat((LocalizationManager::Get("Settings.ShowMarkersWithin") + "##rim").c_str(), &rangeMeters, 50.0f, 2000.0f, "%.0f m")) {
                    settings->navRimMarkerRange = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            ImGui::SliderInt(LocalizationManager::Get("Settings.MaxRimMarkers").c_str(), &settings->navMaxRimMarkers, 1, 30);
            ImGui::TextUnformatted(LocalizationManager::Get("Settings.RimCategories").c_str());
            {
                std::vector<FlowItem> items;
                items.reserve(std::size(settings->navRimMode));
                for (std::size_t i = 0; i < std::size(settings->navRimMode); ++i) {
                    const auto* name = MarkerFilterHook::GetModeName(static_cast<MarkerFilterHook::FocusMode>(i));
                    items.push_back({ LocalizationManager::Get(std::string("FilterMode.") + name) + "##Rim" + name,
                                      &settings->navRimMode[i] });
                }
                CheckboxFlow(items.data(), static_cast<int>(items.size()));
            }
            ImGui::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionIcons").c_str());
            const bool pinSizeChanged = ImGui::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##glance").c_str(), &settings->navGlancePinSize, 6, 24);
            ImGui::SliderInt((LocalizationManager::Get("Settings.ActorDotSize") + "##glance").c_str(), &settings->navGlanceActorDotSize, 2, 16);
            ImGui::SliderInt(LocalizationManager::Get("Settings.PlayerArrowSize").c_str(), &settings->navGlancePlayerArrowSize, 10, 48);
            if (pinSizeChanged && radarLayout >= 0) settings->ApplyGlanceLayout(radarLayout);
            ImGui::SliderInt((LocalizationManager::Get("Settings.EntityIconSize") + "##glance").c_str(), &settings->navGlanceEntityIconSize, 12, 48);
            ImGui::BeginDisabled(!settings->navDoorDestinationIcons);
            ImGui::SliderInt((LocalizationManager::Get("Settings.DoorIconSize") + "##glance").c_str(), &settings->navGlanceDoorIconSize, 6, 48);
            ImGui::EndDisabled();
            {
                const std::string unlimitedLabel = LocalizationManager::Get("Settings.Unlimited");
                ImGui::SliderInt(LocalizationManager::Get("Settings.MaxCustomMarkers").c_str(), &settings->navMaxCustomMarkers, 0, 30,
                                 settings->navMaxCustomMarkers == 0 ? unlimitedLabel.c_str() : "%d");
            }

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionLabel").c_str());
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceShowLabel").c_str(), &settings->navGlanceShowLabel);
            // The label gates on GlanceShowLabel in MinimapRenderer, so these follow it.
            ImGui::BeginDisabled(!settings->navGlanceShowLabel);
            ImGui::SliderFloat(LocalizationManager::Get("Settings.GlanceLabelScale").c_str(), &settings->navGlanceLabelScale, 0.5f, 3.0f, "%.2f");
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceLabelGilded").c_str(), &settings->navGlanceLabelGilded);
            MapDraw::ColorEdit3Hex(LocalizationManager::Get("Settings.GlanceLabelColor").c_str(), settings->navGlanceLabelColorR,
                                   settings->navGlanceLabelColorG, settings->navGlanceLabelColorB);
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceLabelShowDistance").c_str(), &settings->navGlanceLabelShowDistance);
            ImGui::SameLine();
            ImGui::Checkbox(LocalizationManager::Get("Settings.GlanceLabelShowIcon").c_str(), &settings->navGlanceLabelShowIcon);
            ImGui::Checkbox(LocalizationManager::Get("Settings.ShowEnemyInCombat").c_str(), &settings->navGlanceLabelCombatEnemy);
            ImGui::Checkbox(LocalizationManager::Get("Settings.NameNearbyIndoors").c_str(), &settings->navGlanceLabelNearbyIndoors);
            {
                const std::string unitMetric   = LocalizationManager::Get("Settings.DistanceUnitsMetric");
                const std::string unitImperial = LocalizationManager::Get("Settings.DistanceUnitsImperial");
                const char* labelUnits[] = { unitMetric.c_str(), unitImperial.c_str() };
                SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.DistanceUnits") + "##glancelabel").c_str(),
                             &settings->navGlanceLabelDistanceUnits, labelUnits, IM_ARRAYSIZE(labelUnits));
            }
            ImGui::EndDisabled();
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.InspectModeHeader").c_str())) {
            ImGui::Indent();
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ShowIndoors") + "##inspect",  &settings->navInspectInteriorVisible },
                    { LocalizationManager::Get("Settings.ShowOutdoors") + "##inspect", &settings->navInspectExteriorVisible },
                    { LocalizationManager::Get("Settings.ShowTrail") + "##inspect",    &settings->navInspectShowTrail, !settings->enablePathTracking },
                    { LocalizationManager::Get("Settings.ShowRoute") + "##inspect",    &settings->navRouteShowInspect, !settings->navRouteEnabled },
                };
                CheckboxFlow(items, 4);
            }

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionDisplay").c_str());
            ImGui::SliderInt((LocalizationManager::Get("Settings.SizePercent") + "##inspect").c_str(), &settings->navInspectSizePct, 50, 100);
            ImGui::Checkbox((LocalizationManager::Get("Settings.GildedFrame") + "##inspect").c_str(), &settings->navInspectGilded);
            ImGui::SliderFloat((LocalizationManager::Get("Settings.InspectOpacity") + "##inspect").c_str(), &settings->navInspectOpacity, 0.2f, 1.0f, "%.2f");
            {
                const std::string fixedNorth = LocalizationManager::Get("Settings.GlanceFixedNorth");
                const std::string followCamera = LocalizationManager::Get("Settings.GlanceFollowCamera");
                const char* orientations[] = { fixedNorth.c_str(), followCamera.c_str() };
                SettingsWidgets::SegmentedPicker((LocalizationManager::Get("Settings.GlanceOrientation") + "##inspect").c_str(),
                             &settings->navInspectOrientation, orientations, IM_ARRAYSIZE(orientations));
            }
            ImGui::SliderFloat((LocalizationManager::Get("Settings.ZoomMapRadarMode") + "##inspect").c_str(), &settings->navInspectRadarRangeUnits, 1000.0f, 8000.0f, "%.0f");

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionIcons").c_str());
            ImGui::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##inspect").c_str(), &settings->navInspectPinSize, 12, 48);
            ImGui::SliderInt((LocalizationManager::Get("Settings.ActorDotSize") + "##inspect").c_str(), &settings->navInspectActorDotSize, 3, 24);
            ImGui::SliderInt((LocalizationManager::Get("Settings.EntityIconSize") + "##inspect").c_str(), &settings->navInspectEntityIconSize, 10, 80);
            ImGui::BeginDisabled(!settings->navDoorDestinationIcons);
            ImGui::SliderInt((LocalizationManager::Get("Settings.DoorIconSize") + "##inspect").c_str(), &settings->navInspectDoorIconSize, 12, 80);
            ImGui::EndDisabled();
            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.WhatToShowHeader").c_str())) {
            ImGui::Indent();
            EntityColumns(settings);
            ImGui::Unindent();
        }
        ImGui::PopItemWidth();
    }

    static void PanelBeacons(Settings* settings) {
        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.WorldBeaconsHeader").c_str())) {
            ImGui::Indent();
            ImGui::TextUnformatted(LocalizationManager::Get("Settings.BeaconStyle").c_str());
            ImGui::SameLine();
            ImGui::RadioButton((LocalizationManager::Get("Settings.BeaconStyleWisp") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 0);
            ImGui::SameLine();
            ImGui::RadioButton((LocalizationManager::Get("Settings.BeaconStyleGold") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 1);
            ImGui::SameLine();
            ImGui::RadioButton((LocalizationManager::Get("Settings.BeaconStyleBlue") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 2);
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ShowTitle") + "##beacon", &settings->navBeaconShowTitle },
                    { LocalizationManager::Get("Settings.ShowIcon") + "##beacon", &settings->navBeaconShowIcon },
                };
                CheckboxFlow(items, 2);
            }
            ImGui::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##beacon").c_str(), &settings->navBeaconPinSize, 12, 48);
            // World units, not pixels: the beam is projected, so a taller pillar
            // stays visible from further away.
            ImGui::SliderFloat((LocalizationManager::Get("Settings.PillarHeight") + "##beacon").c_str(), &settings->navBeaconPillarHeight,
                               50.0f, 2000.0f, "%.0f");
            ImGui::SliderFloat((LocalizationManager::Get("Settings.NearHeight") + "##beacon").c_str(), &settings->navBeaconNearScale,
                               0.05f, 1.0f, "%.2f");
            {
                float fadeMeters = settings->navBeaconFadeNearUnits / Settings::kUnitsPerMeter;
                if (ImGui::SliderFloat((LocalizationManager::Get("Settings.FadeNear") + "##beacon").c_str(), &fadeMeters, 1.0f, 30.0f, "%.0f m")) {
                    settings->navBeaconFadeNearUnits = fadeMeters * Settings::kUnitsPerMeter;
                }
            }
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ClearOnArrival") + "##beacon", &settings->navBeaconClearOnArrival },
                    { LocalizationManager::Get("Settings.OffScreenArrow"), &settings->navBeaconEdgeIndicator },
                };
                CheckboxFlow(items, 2);
            }
            ImGui::Spacing();

            ImGui::Unindent();
        }

        if (ImGui::CollapsingHeader(LocalizationManager::Get("Settings.LootBeamsHeader").c_str())) {
            ImGui::Indent();
            {
                const std::string modern = LocalizationManager::Get("Settings.LootBeamModern");
                const std::string wisp = LocalizationManager::Get("Settings.LootBeamWisp");
                const char* designs[] = { modern.c_str(), wisp.c_str() };
                SettingsWidgets::SegmentedPicker(LocalizationManager::Get("Settings.LootBeamDesign").c_str(),
                             &settings->lootBeamDesign, designs, IM_ARRAYSIZE(designs));
            }
            {
                const bool modern = settings->lootBeamDesign == 0;
                ImGui::SliderFloat((LocalizationManager::Get("Settings.LootBeamBottomWidth") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernBottomWidth : &settings->lootBeamWispBottomWidth,
                    0.0f, modern ? 36.0f : 20.0f, "%.2f px", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat((LocalizationManager::Get("Settings.LootBeamTopWidth") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernTopWidth : &settings->lootBeamWispTopWidth,
                    0.0f, modern ? 36.0f : 20.0f, "%.2f px", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat((LocalizationManager::Get("Settings.LootBeamGroundGlow") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernGroundGlow : &settings->lootBeamWispGroundGlow,
                    0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            }
            ImGui::Spacing();
            {
                const FlowItem items[] = {
                    // Default on to keep fights readable.
                    { LocalizationManager::Get("Settings.HideInCombat") + "##lootbeam", &settings->lootBeamHideInCombat },
                    { LocalizationManager::Get("Settings.HideAfterLooting") + "##lootbeam", &settings->lootBeamHideAfterLooting },
                    { LocalizationManager::Get("Settings.HideAfterInspecting") + "##lootbeam", &settings->lootBeamHideAfterInspecting },
                    // First reveal only; discovered beams can still show through walls.
                    { LocalizationManager::Get("Settings.DiscoverOnSight") + "##lootbeam", &settings->lootBeamRequireLOS },
                    // Live geometry occlusion dims and culls blocked beams.
                    { LocalizationManager::Get("Settings.HideBehindWalls") + "##lootbeam", &settings->lootBeamOcclusion },
                    // Use the engine theft test so legally accessible loot keeps its beam.
                    { LocalizationManager::Get("Settings.HideOwnedLoot") + "##lootbeam", &settings->lootBeamHideOwned },
                    // Disarm shouts and drop scripts lose weapons mid-fight, in grass.
                    { LocalizationManager::Get("Settings.TrackDroppedWeapons") + "##lootbeam", &settings->lootBeamTrackDroppedWeapons },
                };
                CheckboxFlow(items, 7);
            }
            ImGui::Spacing();

            {
                float rangeMeters = settings->lootBeamRangeUnits / Settings::kUnitsPerMeter;
                if (ImGui::SliderFloat((LocalizationManager::Get("Settings.Range") + "##lootbeam").c_str(), &rangeMeters, 3.0f, 85.0f, "%.0f m")) {
                    settings->lootBeamRangeUnits = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            {
                float bandMeters = settings->lootBeamZBandUnits / Settings::kUnitsPerMeter;
                if (ImGui::SliderFloat((LocalizationManager::Get("Settings.FloorBand") + "##lootbeam").c_str(), &bandMeters, 1.0f, 28.0f, "%.0f m")) {
                    settings->lootBeamZBandUnits = bandMeters * Settings::kUnitsPerMeter;
                }
            }
            ImGui::Spacing();

            // World units like the pillar height, not pixels: the beam is
            // projected, so it shrinks with distance on its own.
            ImGui::SliderFloat((LocalizationManager::Get("Settings.BeamLength") + "##lootbeam").c_str(), &settings->lootBeamLengthUnits,
                               20.0f, 600.0f, "%.0f");
            {
                float brightnessPct = settings->lootBeamBrightness * 100.0f;
                if (ImGui::SliderFloat((LocalizationManager::Get("Settings.Brightness") + "##lootbeam").c_str(), &brightnessPct, 10.0f, 100.0f, "%.0f%%")) {
                    settings->lootBeamBrightness = brightnessPct / 100.0f;
                }
            }
            ImGui::SliderInt((LocalizationManager::Get("Settings.IconSize") + "##lootbeam").c_str(), &settings->lootBeamIconSize, 10, 48);
            ImGui::Spacing();

            // Min Gold Value threshold slider (0 = Off)
            ImGui::SliderInt((LocalizationManager::Get("Settings.MinGoldValue") + "##lootbeam").c_str(),
                             &settings->lootBeamMinGoldValue, 0, 5000,
                             (settings->lootBeamMinGoldValue == 0 ? LocalizationManager::Get("Settings.GoldOff")
                                                                  : LocalizationManager::Get("Settings.GoldValueFormat")).c_str());
            ImGui::Spacing();

            if (ImGui::TreeNode((LocalizationManager::Get("Settings.LootTypesTree") + "##lootbeam").c_str())) {
                SectionLabel(LocalizationManager::Get("Settings.Corpses").c_str());
                {
                    const FlowItem items[] = {
                        { LocalizationManager::Get("Settings.Humanoids") + "##lootbeam", &settings->lootBeamShowCorpseHumanoid },
                        { LocalizationManager::Get("Settings.Creatures") + "##lootbeam", &settings->lootBeamShowCorpseCreature },
                    };
                    CheckboxFlow(items, 2);
                }
                SectionLabel(LocalizationManager::Get("Settings.Containers").c_str());
                {
                    const FlowItem items[] = {
                        { LocalizationManager::Get("Settings.Chests") + "##lootbeam",      &settings->lootBeamShowContChest },
                        { LocalizationManager::Get("Settings.Strongboxes") + "##lootbeam", &settings->lootBeamShowContStrongbox },
                        { LocalizationManager::Get("Settings.Satchels") + "##lootbeam",   &settings->lootBeamShowContSatchel },
                    };
                    CheckboxFlow(items, 3);
                }
                SectionLabel(LocalizationManager::Get("Settings.LooseLoot").c_str());
                {
                    const FlowItem items[] = {
                        { LocalizationManager::Get("Settings.Weapons") + "##lootbeam",  &settings->lootBeamShowLootWeapon },
                        { LocalizationManager::Get("Settings.Armor") + "##lootbeam",    &settings->lootBeamShowLootArmor },
                        { LocalizationManager::Get("Settings.Gold") + "##lootbeam",     &settings->lootBeamShowLootGold },
                        { LocalizationManager::Get("Settings.CoinPurses") + "##lootbeam", &settings->lootBeamShowLootCoinPurse },
                        { LocalizationManager::Get("Settings.Potions") + "##lootbeam",  &settings->lootBeamShowLootPotion },
                        { LocalizationManager::Get("Settings.SoulGems") + "##lootbeam", &settings->lootBeamShowLootSoulGem },
                        { LocalizationManager::Get("Settings.Scrolls") + "##lootbeam",  &settings->lootBeamShowLootScroll },
                        { LocalizationManager::Get("Settings.Books") + "##lootbeam",    &settings->lootBeamShowLootBook },
                        { LocalizationManager::Get("Settings.Keys") + "##lootbeam",     &settings->lootBeamShowLootKey },
                        { LocalizationManager::Get("Settings.Ammo") + "##lootbeam",     &settings->lootBeamShowLootAmmo },
                        { LocalizationManager::Get("Settings.OreVeins") + "##lootbeam", &settings->lootBeamShowOreVein },
                    };
                    CheckboxFlow(items, IM_ARRAYSIZE(items));
                }
                ImGui::TreePop();
            }
            ImGui::Unindent();
        }
    }

    static void PanelMarkers(Settings* settings) {
        SectionLabel(LocalizationManager::Get("Settings.SectionFavoriteBadge").c_str());
        ImGui::SliderFloat((LocalizationManager::Get("Settings.Size") + "##fav").c_str(), &settings->favBadgeSize, 1.0f, 12.0f, "%.1f");
        MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Color") + "##fav").c_str(), settings->favBadgeColorR, settings->favBadgeColorG,
                               settings->favBadgeColorB, settings->favBadgeColorA);
        SectionLabel(LocalizationManager::Get("Settings.SectionNoteBadge").c_str());
        ImGui::SliderFloat((LocalizationManager::Get("Settings.Size") + "##note").c_str(), &settings->noteBadgeSize, 1.0f, 12.0f, "%.1f");
        MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Color") + "##note").c_str(), settings->noteBadgeColorR, settings->noteBadgeColorG,
                               settings->noteBadgeColorB, settings->noteBadgeColorA);
        SectionLabel(LocalizationManager::Get("Settings.SectionClearedBadge").c_str());
        ImGui::SliderFloat((LocalizationManager::Get("Settings.Size") + "##cleared").c_str(), &settings->clearedBadgeSize, 1.0f, 12.0f, "%.1f");
        MapDraw::ColorEdit4Hex((LocalizationManager::Get("Settings.Color") + "##cleared").c_str(), settings->clearedBadgeColorR, settings->clearedBadgeColorG,
                               settings->clearedBadgeColorB, settings->clearedBadgeColorA);
    }

    static void PanelMarkerImages(Settings* settings) {
        ImGui::Checkbox(LocalizationManager::Get("Settings.AutoPictures").c_str(), &settings->autoPictures);
        ImGui::SliderInt((LocalizationManager::Get("Settings.ImageMinWidth") + "##markerimg").c_str(), &settings->markerImageMinWidth, 0, 800, "%d px");
        ImGui::SliderFloat((LocalizationManager::Get("Settings.Opacity") + "##markerimg").c_str(), &settings->markerImageAlpha,
                           0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat((LocalizationManager::Get("Settings.ImageFadeHeight") + "##markerimg").c_str(), &settings->markerImageFadeHeight,
                           0.1f, 1.0f, "%.2f");
        ImGui::SliderFloat((LocalizationManager::Get("Settings.ImageFadeStrength") + "##markerimg").c_str(), &settings->markerImageFadeStrength,
                           0.0f, 1.0f, "%.2f");
    }

    static void ShowToast(const char* message) {
        strncpy_s(g_toastMessage, message, sizeof(g_toastMessage));
        g_toastMessage[sizeof(g_toastMessage) - 1] = '\0';
        g_toastTimer = 3.0f;
    }

    void Draw() {
        if (!g_isVisible.load()) { g_wasVisible = false; return; }

        auto* ui = RE::UI::GetSingleton();
        const Host host = g_host.load();

        const char* closeReason = nullptr;
        if (!ui) {
            closeReason = "ui_missing";
        } else if (IsMapFading()) {
            closeReason = "map_fading";
        } else if (host == Host::Map) {
            if (!MapOpen(ui)) {
                closeReason = "map_closed";
            } else if (ui->IsMenuOpen(RE::JournalMenu::MENU_NAME) ||
                       ui->IsMenuOpen(RE::Console::MENU_NAME) ||
                       ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
                closeReason = "map_modal_opened";
            }
        } else if (host == Host::Gameplay) {
            if (MenuUtils::ShouldBlockOverlay()) {
                closeReason = "blocking_overlay";
            } else if (PartySheetState::IsFullscreenPanelOpen()) {
                closeReason = "partysheet_panel";
            }
        }

        if (closeReason) {
            Hide(closeReason);
            return;
        }

        auto* settings = Settings::GetSingleton();

        if (!g_wasVisible) {
            const int t = settings->menuActiveTab;
            g_activeTab = (t >= 0 && t < static_cast<int>(Tab::Count))
                              ? static_cast<Tab>(t) : Tab::General;
        }
        g_wasVisible = true;

        // Set initial window position and size from settings
        ImGui::SetNextWindowPos(ImVec2(static_cast<float>(settings->menuPosX), static_cast<float>(settings->menuPosY)), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(settings->menuWidth), static_cast<float>(settings->menuHeight)), ImGuiCond_FirstUseEver);

        ImGui::SetNextWindowBgAlpha(1.0f);

        ImGui::PushStyleColor(ImGuiCol_WindowBg,          MapTheme::kDlgBg());
        ImGui::PushStyleColor(ImGuiCol_TitleBg,           MapTheme::kDlgHeaderBg());
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive,     MapTheme::kDlgHeaderActive());
        ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed,  MapTheme::kDlgHeaderBg());
        ImGui::PushStyleColor(ImGuiCol_Border,            MapTheme::kDlgBorder());
        ImGui::PushStyleColor(ImGuiCol_Text,              MapTheme::kDlgText());
        ImGui::PushStyleColor(ImGuiCol_TextDisabled,      MapTheme::kMutedTextV());
        ImGui::PushStyleColor(ImGuiCol_PopupBg,           MapTheme::kDlgBg());     // combo dropdown
        ImGui::PushStyleColor(ImGuiCol_FrameBg,           MapTheme::kDlgFrameBg());
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,    MapTheme::kDlgHeaderHover());
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive,     MapTheme::kDlgHeaderActive());
        ImGui::PushStyleColor(ImGuiCol_CheckMark,         MapTheme::kDlgCheckMark());
        ImGui::PushStyleColor(ImGuiCol_SliderGrab,        MapTheme::kDlgGrab());
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,  MapTheme::kDlgGrabActive());
        ImGui::PushStyleColor(ImGuiCol_Header,            MapTheme::kDlgHeaderBg());
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,     MapTheme::kDlgHeaderHover());
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,      MapTheme::kDlgHeaderActive());
        ImGui::PushStyleColor(ImGuiCol_Button,            MapTheme::kDlgBtnBg());
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,     MapTheme::kDlgBtnHover());
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,      MapTheme::kDlgBtnActive());
        ImGui::PushStyleColor(ImGuiCol_Separator,         MapTheme::kDlgBorder());
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,       MapTheme::kDlgScrollBg());
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab,     MapTheme::kDlgScrollGrab());
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, MapTheme::kDlgBtnHover());
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,  MapTheme::kDlgGrabActive());
        const int kSettingsStyleColors = 25;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,   MapTheme::kPanelRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,    MapTheme::kBtnRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding,     MapTheme::kBtnRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,  1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,    ImVec2(12.0f, 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,      ImVec2(8.0f,  8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,     ImVec2(8.0f,  5.0f));
        const int kSettingsStyleVars = 8;

        bool keepOpen = true;
        if (ImGui::Begin(LocalizationManager::Get("Settings.WindowTitle").c_str(), &keepOpen,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse)) {
            DrawTabs(settings);
            ImGui::Separator();

            const float footerH = ImGui::GetFrameHeight() + ImGui::GetTextLineHeight() +
                                  ImGui::GetStyle().ItemSpacing.y * 3.0f + 2.0f;
            if (ImGui::BeginChild("SettingsContent", ImVec2(0, -footerH), false)) {

                // Borderless frames inside the scroll region only; the footer
                // Save button sits after EndChild, so it keeps its border.
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

                switch (g_activeTab) {
                    case Tab::General:      PanelGeneral(settings);      break;
                    case Tab::Hotkeys:      PanelHotkeys(settings);      break;
                    case Tab::Appearance:   PanelAppearance(settings);   break;
                    case Tab::Map:          PanelMap(settings);          break;
                    case Tab::PathTracking: PanelPathTracking(settings); break;
                    case Tab::RadarInspect: PanelRadarInspect(settings); break;
                    case Tab::Beacons:      PanelBeacons(settings);      break;
                    default: break;
                }

                ImGui::PopStyleVar();  // FrameBorderSize
                ImGui::EndChild();
            }

            // Fixed Footer
            ImGui::Separator();

            if (ImGui::Button(LocalizationManager::Get("Settings.SaveSettingsButton").c_str(), ImVec2(-1, 0))) {
                settings->Save();
                ShowToast(LocalizationManager::Get("Settings.ToastSaved").c_str());
            }

            ImGui::TextColored(MapTheme::kMutedTextV(), "%s",
                               LocalizationManager::Get("Settings.FooterHint").c_str());

            // Toast Notification Overlay
            if (g_toastTimer > 0.0f) {
                g_toastTimer -= ImGui::GetIO().DeltaTime;

                ImVec2 windowPos = ImGui::GetWindowPos();
                ImVec2 windowSize = ImGui::GetWindowSize();

                // Draw a simple overlay for the toast
                ImGui::SetNextWindowPos(ImVec2(windowPos.x + windowSize.x / 2.0f, windowPos.y + windowSize.y - 100.0f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
                ImGui::SetNextWindowBgAlpha(0.8f);
                ImGuiWindowFlags toastFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

                if (ImGui::Begin("ToastOverlay", nullptr, toastFlags)) {
                    ImGui::Text("%s", g_toastMessage);
                }
                ImGui::End();
            }

            // Persist window state
            ImVec2 pos = ImGui::GetWindowPos();
            ImVec2 size = ImGui::GetWindowSize();
            settings->menuPosX = static_cast<std::int32_t>(pos.x);
            settings->menuPosY = static_cast<std::int32_t>(pos.y);
            settings->menuWidth = static_cast<std::int32_t>(size.x);
            settings->menuHeight = static_cast<std::int32_t>(size.y);

            const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
            if (g_wasDraggingMenu && !down) {
                settings->SavePositions();
            }
            g_wasDraggingMenu = down && ImGui::IsWindowFocused();
        }
        ImGui::End();

        if (!keepOpen) {
            Hide("imgui_close_btn");
        }

        ImGui::PopStyleVar(kSettingsStyleVars);
        ImGui::PopStyleColor(kSettingsStyleColors);
    }
}
