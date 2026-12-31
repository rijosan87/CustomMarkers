// SKSE Menu Framework Mod Control Panel integration.

#include "SettingsMenu.h"

#include <filesystem>
#pragma warning(push)
#pragma warning(disable: 4099 5054)
#include "PNGIIBridge.h"
#include "SKSEMenuFramework.h"
#pragma warning(pop)

#include "BackgroundManager.h"
#include "InputHandler.h"
#include "LocalizationManager.h"
#include "Settings.h"
#include "VersionNotice.h"
#include "GlanceBounds.h"
#include "MarkerFilterHook.h"
#include "RadarEntityRows.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace SettingsMenuFramework {
    enum class Tab : std::uint8_t {
        General,
        Hotkeys,
        Appearance,
        Map,
        PathTracking,
        RadarInspect,
        Beacons,
        Count
    };

    static bool g_registered = false;
    static bool g_tabInitialized = false;
    static Tab  g_activeTab = Tab::General;
    static bool g_restoreTab = true;

    static void SectionLabel(const char* text) {
        ImGuiMCP::Spacing();
        ImGuiMCP::Spacing();
        ImGuiMCP::SeparatorText(text);
    }

    struct FlowItem { std::string label; bool* value; bool disabled = false; };
    static void CheckboxFlow(const FlowItem* items, int count) {
        auto* style = ImGuiMCP::GetStyle();
        const float spacing = style ? style->ItemSpacing.x : 8.0f;
        const float innerSpacing = style ? style->ItemInnerSpacing.x : 4.0f;
        const float right = ImGuiMCP::GetCursorScreenPos().x + ImGuiMCP::GetContentRegionAvail().x;
        for (int i = 0; i < count; ++i) {
            ImGuiMCP::BeginDisabled(items[i].disabled);
            ImGuiMCP::Checkbox(items[i].label.c_str(), items[i].value);
            ImGuiMCP::EndDisabled();
            if (i + 1 < count) {
                const float glyph = ImGuiMCP::GetFrameHeight() + innerSpacing;
                const float nextW = glyph + ImGuiMCP::CalcTextSize(items[i + 1].label.c_str(), nullptr, true).x;
                if (ImGuiMCP::GetItemRectMax().x + spacing + nextW < right) {
                    ImGuiMCP::SameLine();
                }
            }
        }
    }

    static bool ColorEdit3(const char* label,
                           std::int32_t& r, std::int32_t& g, std::int32_t& b) {
        float c[3] = { r / 255.0f, g / 255.0f, b / 255.0f };
        const ImGuiMCP::ImGuiColorEditFlags flags =
            ImGuiMCP::ImGuiColorEditFlags_DisplayHex | ImGuiMCP::ImGuiColorEditFlags_NoInputs;
        if (ImGuiMCP::ColorEdit3(label, c, flags)) {
            r = static_cast<std::int32_t>(c[0] * 255.0f + 0.5f);
            g = static_cast<std::int32_t>(c[1] * 255.0f + 0.5f);
            b = static_cast<std::int32_t>(c[2] * 255.0f + 0.5f);
            return true;
        }
        return false;
    }

    static bool ColorEdit4(const char* label,
                           std::int32_t& r, std::int32_t& g,
                           std::int32_t& b, std::int32_t& a) {
        float c[4] = { r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f };
        const ImGuiMCP::ImGuiColorEditFlags flags =
            ImGuiMCP::ImGuiColorEditFlags_AlphaBar | ImGuiMCP::ImGuiColorEditFlags_DisplayHex |
            ImGuiMCP::ImGuiColorEditFlags_NoInputs;
        if (ImGuiMCP::ColorEdit4(label, c, flags)) {
            r = static_cast<std::int32_t>(c[0] * 255.0f + 0.5f);
            g = static_cast<std::int32_t>(c[1] * 255.0f + 0.5f);
            b = static_cast<std::int32_t>(c[2] * 255.0f + 0.5f);
            a = static_cast<std::int32_t>(c[3] * 255.0f + 0.5f);
            return true;
        }
        return false;
    }

    struct KeyOption {
        int code;
        std::string name;
    };

    static const std::vector<KeyOption>& GetKeyOptions(bool allowUnbound) {
        static std::vector<KeyOption> withUnbound;
        static std::vector<KeyOption> withoutUnbound;
        static bool initialized = false;
        if (!initialized) {
            withUnbound.push_back({ -1, LocalizationManager::Get("Settings.Unbound") });
            for (int code = 1; code <= 255; ++code) {
                if (InputHandler::IsModifierScancode(static_cast<std::uint32_t>(code))) {
                    continue;
                }
                if (!InputHandler::IsValidKeyCode(code)) {
                    continue;
                }
                withUnbound.push_back({ code, InputHandler::DIKToKeyName(code) });
            }
            for (int code = 256; code <= 263; ++code) {
                withUnbound.push_back({ code, InputHandler::DIKToKeyName(code) });
            }
            for (int code = 266; code <= 281; ++code) {
                withUnbound.push_back({ code, InputHandler::DIKToKeyName(code) });
            }

            for (size_t i = 1; i < withUnbound.size(); ++i) {
                withoutUnbound.push_back(withUnbound[i]);
            }
            initialized = true;
        }
        return allowUnbound ? withUnbound : withoutUnbound;
    }

    static bool SegmentedPicker(const char* label, int* current, const char* const items[], int count) {
        bool changed = false;
        const ImGuiMCP::ImGuiStyle& style = *ImGuiMCP::GetStyle();

        const char* end = std::strstr(label, "##");
        if (!end) {
            end = label + std::strlen(label);
        }
        if (end != label) {
            ImGuiMCP::Spacing();
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, style.Colors[ImGuiMCP::ImGuiCol_TextDisabled]);
            ImGuiMCP::TextUnformatted(label, end);
            ImGuiMCP::PopStyleColor();
        }

        ImGuiMCP::PushID(label);
        const ImGuiMCP::ImVec4 selCol = style.Colors[ImGuiMCP::ImGuiCol_ButtonActive];
        const ImGuiMCP::ImVec4 offCol = style.Colors[ImGuiMCP::ImGuiCol_FrameBg];
        const ImGuiMCP::ImVec4 offHov = style.Colors[ImGuiMCP::ImGuiCol_FrameBgHovered];
        const float gap = 2.0f;

        ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_ItemSpacing, ImGuiMCP::ImVec2(gap, gap));
        const float rowStartX = ImGuiMCP::GetCursorPosX();
        const float rowRight  = ImGuiMCP::GetContentRegionAvail().x + rowStartX;

        for (int i = 0; i < count; ++i) {
            const ImGuiMCP::ImVec2 size(ImGuiMCP::CalcTextSize(items[i]).x + style.FramePadding.x * 2.0f, 0.0f);
            if (i > 0) {
                ImGuiMCP::SameLine();
                if (ImGuiMCP::GetCursorPosX() + size.x > rowRight) {
                    ImGuiMCP::NewLine();
                }
            }

            const bool selected = (*current == i);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Button, selected ? selCol : offCol);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonHovered, selected ? selCol : offHov);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonActive, selCol);
            ImGuiMCP::PushID(i);
            if (ImGuiMCP::Button(items[i], size)) {
                *current = i;
                changed  = true;
            }
            ImGuiMCP::PopID();
            ImGuiMCP::PopStyleColor(3);
        }
        ImGuiMCP::PopStyleVar();

        ImGuiMCP::PopID();
        return changed;
    }

    static void DrawKeyCombo(const char* label, std::int32_t& key, bool allowUnbound) {
        const auto& options = GetKeyOptions(allowUnbound);
        int current = -1;
        for (int i = 0; i < static_cast<int>(options.size()); ++i) {
            if (options[i].code == key) {
                current = i;
                break;
            }
        }
        if (current == -1) {
            current = 0;
        }
        auto getter = [](void* data, int idx) -> const char* {
            const auto* opts = static_cast<const std::vector<KeyOption>*>(data);
            if (idx >= 0 && idx < static_cast<int>(opts->size())) {
                return (*opts)[idx].name.c_str();
            }
            return "";
        };
        if (ImGuiMCP::Combo(label, &current, getter, const_cast<void*>(static_cast<const void*>(&options)), static_cast<int>(options.size()), 15)) {
            key = options[current].code;
        }
    }

    static void DrawModifierCombo(const char* label, std::int32_t& modifier) {
        static const char* modifierNames[] = {
            "None",
            "Alt",
            "Ctrl",
            "Shift",
            "LAlt",
            "RAlt",
            "LCtrl",
            "RCtrl",
            "LShift",
            "RShift"
        };
        int current = (modifier >= 0 && modifier <= 9) ? modifier : 0;
        if (ImGuiMCP::Combo(label, &current, modifierNames, 10)) {
            modifier = current;
        }
    }

    static void RenderHotkeyRow(const char* label, const char* id,
                                std::int32_t& key, std::int32_t& mod,
                                bool allowUnbound = true) {
        ImGuiMCP::Text("%s:", label);
        std::string keyLabel = std::string("Key##") + id;
        std::string modLabel = std::string("Modifier##") + id;
        DrawKeyCombo(keyLabel.c_str(), key, allowUnbound);
        DrawModifierCombo(modLabel.c_str(), mod);
        ImGuiMCP::Spacing();
    }

    static void RenderControllerButtonRow(Settings* settings, const char* label,
                                          const char* id, std::int32_t& field) {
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
        int current = (field >= 266 && field <= 281) ? field - 265 : 0;
        ImGuiMCP::Text("%s:", label);
        ImGuiMCP::SetNextItemWidth(180.0f);
        const std::string comboId = std::string("##controller_") + id;
        if (ImGuiMCP::Combo(comboId.c_str(), &current, names, 17)) {
            field = current == 0 ? -1 : current + 265;
            settings->Save();
        }
        ImGuiMCP::Spacing();
    }

    static void RenderControllerGestureRow(Settings* settings, const char* id, std::int32_t& field) {
        const std::string single = LocalizationManager::Get("Settings.ControllerSinglePress");
        const std::string doublePress = LocalizationManager::Get("Settings.ControllerDoublePress");
        const std::string longPress = LocalizationManager::Get("Settings.ControllerLongPress");
        const char* gestures[] = { single.c_str(), doublePress.c_str(), longPress.c_str() };
        int current = std::clamp(field, 0, 2);
        ImGuiMCP::Text("%s:", LocalizationManager::Get("Settings.ControllerOpenGesture").c_str());
        if (SegmentedPicker(id, &current, gestures, 3)) {
            field = current;
            settings->Save();
        }
        ImGuiMCP::Spacing();
    }

    static void RenderControllerInspectSettings(Settings* settings) {
        SectionLabel(LocalizationManager::Get("Settings.InspectHold").c_str());
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerOpenInspect").c_str(), "inspect_open",
                                  settings->controllerInspectOpenButton);
        RenderControllerGestureRow(settings, "##controller_inspect_gesture", settings->controllerInspectOpenGesture);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerAddMarker").c_str(), "inspect_add_marker",
                                  settings->controllerInspectAddMarkerButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.ControllerSwitchView").c_str(), "inspect_switch_view",
                                  settings->controllerInspectSwitchViewButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.PathTrackingKey").c_str(), "inspect_path_tracking",
                                  settings->controllerInspectPathTrackingButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.SetRoute").c_str(), "inspect_route",
                                  settings->controllerInspectRouteButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.PreviousCategory").c_str(), "inspect_previous_category",
                                  settings->controllerInspectPreviousCategoryButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.NextCategory").c_str(), "inspect_next_category",
                                  settings->controllerInspectNextCategoryButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.InspectZoomIn").c_str(), "inspect_zoom_in",
                                  settings->controllerInspectZoomInButton);
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.InspectZoomOut").c_str(), "inspect_zoom_out",
                                  settings->controllerInspectZoomOutButton);
        ImGuiMCP::TextDisabled("%s", LocalizationManager::Get("Settings.ControllerBackClose").c_str());

        SectionLabel(LocalizationManager::Get("Settings.TakePicture").c_str());
        RenderControllerButtonRow(settings, LocalizationManager::Get("Settings.TakePicture").c_str(), "take_picture",
                                  settings->controllerTakePictureButton);
        RenderControllerGestureRow(settings, "##controller_picture_gesture", settings->controllerTakePictureGesture);
    }

    static void DrawActivationCombo(const char* label, const char* id, std::int32_t& activation) {
        const std::string holdStr = LocalizationManager::Get("Settings.ActivationHold");
        const std::string toggleStr = LocalizationManager::Get("Settings.ActivationToggle");
        const char* modes[] = {
            holdStr == "Settings.ActivationHold" ? "Hold" : holdStr.c_str(),
            toggleStr == "Settings.ActivationToggle" ? "Toggle" : toggleStr.c_str()
        };
        int current = (activation >= 0 && activation <= 1) ? activation : 0;
        std::string comboLabel = std::string("##activation_") + id;
        ImGuiMCP::Text("%s:", label);
        if (SegmentedPicker(comboLabel.c_str(), &current, modes, 2)) {
            activation = current;
            Settings::GetSingleton()->Save();
        }
        ImGuiMCP::Spacing();
    }

    static void RenderBackgroundPickerCombo(const char* label, std::int32_t& currentIndex,
                                            BackgroundManager::Type type) {
        const int count = BackgroundManager::GetBackgroundCount(type);
        std::vector<std::string> names;
        names.push_back(LocalizationManager::Get("Settings.BgNone"));
        for (int i = 1; i <= count; ++i) {
            names.push_back(BackgroundManager::GetBackgroundName(type, i));
        }

        int current = (currentIndex >= 0 && currentIndex <= count) ? currentIndex : 0;
        auto getter = [](void* data, int idx) -> const char* {
            const auto* list = static_cast<const std::vector<std::string>*>(data);
            if (idx >= 0 && idx < static_cast<int>(list->size())) {
                return (*list)[idx].c_str();
            }
            return "";
        };

        if (ImGuiMCP::Combo(label, &current, getter, &names, static_cast<int>(names.size()))) {
            currentIndex = current;
        }
    }

    constexpr auto kBannerPath = "Data/Interface/CustomMarkers/Backgrounds/Banner.png";
    constexpr float kBannerAspect = 5.0f;

    static void DrawBanner() {
        static ImGuiMCP::ImTextureID texture = nullptr;
        static bool tried = false;
        if (!tried) {
            tried = true;
            std::error_code ec;
            if (std::filesystem::exists(kBannerPath, ec))
                texture = SKSEMenuFramework::LoadTexture(kBannerPath);
            logger::info("SettingsMenu: banner {}", texture ? "loaded" : "not found");
        }
        if (texture) {
            const float width = ImGuiMCP::GetContentRegionAvail().x;
            ImGuiMCP::Image(texture, ImGuiMCP::ImVec2(width, width / kBannerAspect));
            ImGuiMCP::Spacing();
        }
    }

    static void DrawTabs(Settings* settings) {
        struct TabDef { Tab tab; const char* key; };
        constexpr TabDef tabs[] = {
            { Tab::General,      "Settings.TabGeneral" },
            { Tab::Hotkeys,      "Settings.TabHotkeys" },
            { Tab::Appearance,   "Settings.TabAppearance" },
            { Tab::Map,          "Settings.TabMap" },
            { Tab::PathTracking, "Settings.TabRouteTracking" },
            { Tab::RadarInspect, "Settings.TabRadarInspect" },
            { Tab::Beacons,      "Settings.TabBeamsBeacons" },
        };

        if (!ImGuiMCP::BeginTabBar("CMMSettingsTabs")) return;
        for (const auto& t : tabs) {
            const bool restore = g_restoreTab && t.tab == g_activeTab;
            const auto flags = restore ? ImGuiMCP::ImGuiTabItemFlags_SetSelected : ImGuiMCP::ImGuiTabItemFlags_None;
            const std::string label = LocalizationManager::Get(t.key) + "###" + t.key;
            if (!ImGuiMCP::BeginTabItem(label.c_str(), nullptr, flags)) continue;
            ImGuiMCP::EndTabItem();
            if (restore) {
                g_restoreTab = false;
            } else if (!g_restoreTab && t.tab != g_activeTab) {
                g_activeTab = t.tab;
                settings->menuActiveTab = static_cast<std::int32_t>(t.tab);
                settings->SavePositions();
            }
        }
        ImGuiMCP::EndTabBar();
    }

    static void PanelGeneral(Settings* settings) {
        if (!settings) return;

        {
            const std::string modeFull   = LocalizationManager::Get("Settings.MapModeFull");
            const std::string modeShared = LocalizationManager::Get("Settings.MapModeShared");
            const std::string modeOff    = LocalizationManager::Get("Settings.MapModeOff");
            const char* mapModes[] = { modeFull.c_str(), modeShared.c_str(), modeOff.c_str() };
            SegmentedPicker(LocalizationManager::Get("Settings.MapMode").c_str(), &settings->mapMode, mapModes, 3);
            static const char* const kModeDescKeys[] = {
                "Settings.MapModeFullDesc", "Settings.MapModeSharedDesc", "Settings.MapModeOffDesc" };
            const int descIndex = std::clamp(settings->mapMode, 0, 2);
            ImGuiMCP::BeginDisabled(true);
            ImGuiMCP::TextWrapped("%s", LocalizationManager::Get(kModeDescKeys[descIndex]).c_str());
            ImGuiMCP::EndDisabled();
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
        ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.HideInBeastForm").c_str(), &settings->hideInBeastForm);
    }

    static void PanelHotkeys(Settings* settings) {
        if (!settings) return;

        SectionLabel(LocalizationManager::Get("Settings.SectionMap").c_str());
        RenderHotkeyRow(LocalizationManager::Get("Settings.HudSettings").c_str(), "settings",
                        settings->menuSettingsKey, settings->menuSettingsModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.MarkerListPanel").c_str(), "listpanel",
                        settings->listPanelKey, settings->listPanelModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.PathTrackingKey").c_str(), "pathtrack",
                        settings->pathTrackKey, settings->pathTrackModifier, true);
        SectionLabel(LocalizationManager::Get("Settings.SectionNavigationOverlay").c_str());
        RenderHotkeyRow(LocalizationManager::Get("Settings.InspectHold").c_str(), "inspect",
                        settings->navInspectKey, settings->navInspectModifier, true);
        const std::string inspectActivation = LocalizationManager::Get("Settings.InspectActivation");
        DrawActivationCombo(inspectActivation == "Settings.InspectActivation" ? "Activation" : inspectActivation.c_str(),
                            "inspect", settings->navInspectActivation);
        RenderHotkeyRow(LocalizationManager::Get("Settings.InspectModeToggle").c_str(), "inspectmode",
                        settings->navInspectModeToggleKey, settings->navInspectModeToggleModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.QuickMark").c_str(), "quickmark",
                        settings->navQuickMarkKey, settings->navQuickMarkModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.SetRoute").c_str(), "inspectroute",
                        settings->navInspectRouteKey, settings->navInspectRouteModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.PreviousCategory").c_str(), "inspectpreviouscategory",
                        settings->navInspectPreviousCategoryKey, settings->navInspectPreviousCategoryModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.NextCategory").c_str(), "inspectnextcategory",
                        settings->navInspectNextCategoryKey, settings->navInspectNextCategoryModifier, true);

        SectionLabel(LocalizationManager::Get("Settings.SectionShowHide").c_str());
        RenderHotkeyRow(LocalizationManager::Get("Settings.MiniRadarToggleKey").c_str(), "glancetoggle",
                        settings->navGlanceToggleKey, settings->navGlanceToggleModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.LootBeamToggleKey").c_str(), "lootbeamtoggle",
                        settings->lootBeamToggleKey, settings->lootBeamToggleModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.ToggleHUD").c_str(), "togglehud",
                        settings->toggleHUDKey, settings->toggleHUDModifier, true);
        SectionLabel(LocalizationManager::Get("Settings.SectionLookPin").c_str());
        RenderHotkeyRow(LocalizationManager::Get("Settings.LookPinKey").c_str(), "lookpin",
                        settings->lookPinKey, settings->lookPinModifier, true);
        RenderHotkeyRow(LocalizationManager::Get("Settings.TakePicture").c_str(), "takepicture",
                        settings->takePictureKey, settings->takePictureModifier, true);

        ImGuiMCP::Spacing();
        ImGuiMCP::Separator();
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.Controller").c_str())) {
            RenderControllerInspectSettings(settings);
        }
    }

    static void PanelAppearance(Settings* settings) {
        if (!settings) return;

        SectionLabel(LocalizationManager::Get("Settings.SectionGlobalStyles").c_str());
        auto flowNext = [](const std::string& label) {
            const auto* style = ImGuiMCP::GetStyle();
            const float spacing = style ? style->ItemSpacing.x : 8.0f;
            const float innerSpacing = style ? style->ItemInnerSpacing.x : 4.0f;
            const float right = ImGuiMCP::GetCursorScreenPos().x + ImGuiMCP::GetContentRegionAvail().x;
            const float nextW = ImGuiMCP::GetFrameHeight() + innerSpacing +
                                ImGuiMCP::CalcTextSize(label.c_str(), nullptr, true).x;
            if (ImGuiMCP::GetItemRectMax().x + spacing + nextW < right) {
                ImGuiMCP::SameLine();
            }
        };
        ColorEdit3(LocalizationManager::Get("Settings.TitleColor").c_str(), settings->titleColorR, settings->titleColorG,
                   settings->titleColorB);
        flowNext(LocalizationManager::Get("Settings.BodyColor"));
        ColorEdit3(LocalizationManager::Get("Settings.BodyColor").c_str(), settings->bodyColorR, settings->bodyColorG,
                   settings->bodyColorB);
        flowNext(LocalizationManager::Get("Settings.Background"));
        ColorEdit4(LocalizationManager::Get("Settings.Background").c_str(), settings->bgColorR, settings->bgColorG,
                   settings->bgColorB, settings->bgColorA);
        flowNext(LocalizationManager::Get("Settings.Border"));
        ColorEdit4(LocalizationManager::Get("Settings.Border").c_str(), settings->borderColorR, settings->borderColorG,
                   settings->borderColorB, settings->borderColorA);
        if (ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.InterfaceScale").c_str(), &settings->interfaceScale, 50, 200, "%d%%")) {
        }
        if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
            settings->Save();
        }
        ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.TitleScale").c_str(), &settings->titleScale, 0.5f, 1.35f, "%.2f");
        ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.BodyScale").c_str(),  &settings->bodyScale,  0.5f, 1.35f, "%.2f");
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

    static void PanelMarkers(Settings* settings) {
        SectionLabel(LocalizationManager::Get("Settings.SectionFavoriteBadge").c_str());
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Size") + "##fav").c_str(), &settings->favBadgeSize, 1.0f, 12.0f, "%.1f");
        ColorEdit4((LocalizationManager::Get("Settings.Color") + "##fav").c_str(), settings->favBadgeColorR, settings->favBadgeColorG,
                   settings->favBadgeColorB, settings->favBadgeColorA);
        SectionLabel(LocalizationManager::Get("Settings.SectionNoteBadge").c_str());
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Size") + "##note").c_str(), &settings->noteBadgeSize, 1.0f, 12.0f, "%.1f");
        ColorEdit4((LocalizationManager::Get("Settings.Color") + "##note").c_str(), settings->noteBadgeColorR, settings->noteBadgeColorG,
                   settings->noteBadgeColorB, settings->noteBadgeColorA);
        SectionLabel(LocalizationManager::Get("Settings.SectionClearedBadge").c_str());
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Size") + "##cleared").c_str(), &settings->clearedBadgeSize, 1.0f, 12.0f, "%.1f");
        ColorEdit4((LocalizationManager::Get("Settings.Color") + "##cleared").c_str(), settings->clearedBadgeColorR, settings->clearedBadgeColorG,
                   settings->clearedBadgeColorB, settings->clearedBadgeColorA);
    }

    static void PanelMarkerImages(Settings* settings) {
        ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.AutoPictures").c_str(), &settings->autoPictures);
        ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.ImageMinWidth") + "##markerimg").c_str(), &settings->markerImageMinWidth, 0, 800, "%d px");
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Opacity") + "##markerimg").c_str(), &settings->markerImageAlpha,
                              0.0f, 1.0f, "%.2f");
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ImageFadeHeight") + "##markerimg").c_str(), &settings->markerImageFadeHeight,
                              0.1f, 1.0f, "%.2f");
        ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ImageFadeStrength") + "##markerimg").c_str(), &settings->markerImageFadeStrength,
                              0.0f, 1.0f, "%.2f");
    }

    static void PanelMapHover(Settings* settings) {
        ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.HoverRange").c_str(), &settings->markerHoverRange, 0, 150);

        SectionLabel(LocalizationManager::Get("Settings.SectionVanillaCardPlacement").c_str());
        const std::string cardName = LocalizationManager::Get("Settings.HoverCardName");
        const std::string cardFull = LocalizationManager::Get("Settings.HoverCardFull");
        const char* cardModes[] = { cardName.c_str(), cardFull.c_str() };
        int cardChoice = settings->statCardMode - 1;
        SegmentedPicker(LocalizationManager::Get("Settings.HoverCard").c_str(), &cardChoice, cardModes, 2);
        settings->statCardMode = cardChoice + 1;
        const std::string anchorTop    = LocalizationManager::Get("Settings.AnchorTop");
        const std::string anchorBottom = LocalizationManager::Get("Settings.AnchorBottom");
        const std::string anchorLeft   = LocalizationManager::Get("Settings.AnchorLeft");
        const std::string anchorRight  = LocalizationManager::Get("Settings.AnchorRight");
        const char* anchors[] = { anchorTop.c_str(), anchorBottom.c_str(), anchorLeft.c_str(), anchorRight.c_str() };
        SegmentedPicker(LocalizationManager::Get("Settings.Anchor").c_str(), &settings->statCardAnchor, anchors, 4);
        ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.OffsetX").c_str(), &settings->statCardOffsetX, -300, 300);
        ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.OffsetY").c_str(), &settings->statCardOffsetY, -300, 300);
        if (settings->HoverMinimalAtPin()) {
            ColorEdit4((LocalizationManager::Get("Settings.Background") + "##minimalCard").c_str(),
                 settings->minimalBgR, settings->minimalBgG, settings->minimalBgB, settings->minimalBgA);
            ImGuiMCP::SameLine();
            ColorEdit4((LocalizationManager::Get("Settings.Border") + "##minimalCard").c_str(),
                 settings->minimalBorderR, settings->minimalBorderG, settings->minimalBorderB, settings->minimalBorderA);
            ImGuiMCP::SameLine();
            ColorEdit4((LocalizationManager::Get("Settings.TextColor") + "##minimalCard").c_str(),
                 settings->minimalTextR, settings->minimalTextG, settings->minimalTextB, settings->minimalTextA);
        }
        if (settings->statCardMode == 2) {
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.CustomCardColors").c_str(), &settings->cardCustomColors);
            if (settings->cardCustomColors) {
        ImGuiMCP::Indent();
                ColorEdit4((LocalizationManager::Get("Settings.Background") + "##fullCard").c_str(),
                    settings->cardBgR, settings->cardBgG, settings->cardBgB, settings->cardBgA);
                ColorEdit4((LocalizationManager::Get("Settings.BorderTint") + "##fullCard").c_str(),
                    settings->cardBorderR, settings->cardBorderG, settings->cardBorderB, settings->cardBorderA);
                ColorEdit3((LocalizationManager::Get("Settings.TitleColor") + "##fullCard").c_str(),
                    settings->cardTitleR, settings->cardTitleG, settings->cardTitleB);
                ColorEdit3((LocalizationManager::Get("Settings.BodyColor") + "##fullCard").c_str(),
                    settings->cardBodyR, settings->cardBodyG, settings->cardBodyB);
                ColorEdit4((LocalizationManager::Get("Settings.IconTint") + "##fullCard").c_str(),
                    settings->cardIconTintR, settings->cardIconTintG, settings->cardIconTintB, settings->cardIconTintA);
                ImGuiMCP::Unindent();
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
        SegmentedPicker(LocalizationManager::Get("Settings.DistanceUnits").c_str(), &settings->statCardDistanceUnits, distanceUnits, 2);
        if (fullCard) ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.NotesScale").c_str(), &settings->noteTextScale, 0.5f, 3.0f, "%.2f");

        SectionLabel(LocalizationManager::Get("Settings.HoldSectionBanner").c_str());
        ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowHoldBanner").c_str(), &settings->holdBannerEnabled);
        if (settings->holdBannerEnabled) {
            ImGuiMCP::SameLine();
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.HoldHeaderIcons").c_str(), &settings->holdHeaderIcons);
            if (settings->holdHeaderIcons) {
                ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.HoldHeaderIconSize") + "##holdHeader").c_str(), &settings->holdHeaderIconPct, 50, 200, "%d%%");
                ColorEdit4((LocalizationManager::Get("Settings.IconTint") + "##holdHeader").c_str(),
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
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.OffsetX") + "##holdBanner").c_str(), &settings->holdBannerOffsetX, -1000, 1000);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.OffsetY") + "##holdBanner").c_str(), &settings->holdBannerOffsetY, 0, 1000);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.CustomBannerColor").c_str(), &settings->holdBannerCustomColor);
            if (settings->holdBannerCustomColor) {
                ColorEdit4(LocalizationManager::Get("Settings.HoldBannerBgColor").c_str(), settings->holdBannerBgR, settings->holdBannerBgG,
                    settings->holdBannerBgB, settings->holdBannerBgA);
            }
        }
    }

    static void PanelMap(Settings* settings) {
        ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShareDestination").c_str(), &settings->navShareDestination);
        ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.PanelOpenDelay").c_str(), &settings->panelOpenDelay, 0.0f, 3.0f, "%.1f s");
        const std::string onOpenDisc     = LocalizationManager::Get("Settings.PanelOnOpenDisc");
        const std::string onOpenStrip    = LocalizationManager::Get("Settings.PanelOnOpenStrip");
        const std::string onOpenExpanded = LocalizationManager::Get("Settings.PanelOnOpenExpanded");
        const std::string onOpenMinimal  = LocalizationManager::Get("Settings.PanelOnOpenMinimal");
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.PanelStyleHeader").c_str())) {
            ImGuiMCP::Indent();
            const std::string bgColor = LocalizationManager::Get("Settings.PanelBgColor");
            const std::string bgImage = LocalizationManager::Get("Settings.PanelBgImage");
            const std::string bgGilded = LocalizationManager::Get("Settings.PanelBgGilded");
            const char* bgModes[] = { bgColor.c_str(), bgImage.c_str(), bgGilded.c_str() };
            SegmentedPicker(LocalizationManager::Get("Settings.PanelBackground").c_str(), &settings->panelBgMode, bgModes, 3);
            if (settings->panelBgMode == static_cast<int>(Settings::PanelBg::Image)) {
                RenderBackgroundPickerCombo("##panelStyleBgPicker", settings->panelBgIndex, BackgroundManager::Type::ListPanel);
            } else {
                ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.CustomPanelColors").c_str(), &settings->panelCustomColors);
                if (settings->panelCustomColors) {
                    ImGuiMCP::Indent();
                    ColorEdit4((LocalizationManager::Get("Settings.Background") + "##panelStyle").c_str(),
                        settings->panelBgR, settings->panelBgG, settings->panelBgB, settings->panelBgA);
                    ColorEdit4((LocalizationManager::Get("Settings.Border") + "##panelStyle").c_str(),
                        settings->panelBorderR, settings->panelBorderG, settings->panelBorderB, settings->panelBorderA);
                    ColorEdit3((LocalizationManager::Get("Settings.TitleColor") + "##panelStyle").c_str(),
                        settings->panelTitleR, settings->panelTitleG, settings->panelTitleB);
                    ColorEdit3((LocalizationManager::Get("Settings.BodyColor") + "##panelStyle").c_str(),
                        settings->panelBodyR, settings->panelBodyG, settings->panelBodyB);
                    ColorEdit4((LocalizationManager::Get("Settings.IconTint") + "##panelStyle").c_str(),
                        settings->panelIconTintR, settings->panelIconTintG, settings->panelIconTintB, settings->panelIconTintA);
                    ImGuiMCP::Unindent();
                }
            }
            ColorEdit4((LocalizationManager::Get("Settings.HighlightColor") + "##panelStyle").c_str(),
                settings->highlightColorR, settings->highlightColorG, settings->highlightColorB, settings->highlightColorA);
            ImGuiMCP::SameLine();
            ColorEdit4((LocalizationManager::Get("Settings.TabColor") + "##panelStyle").c_str(),
                settings->tabColorR, settings->tabColorG, settings->tabColorB, settings->tabColorA);
            const std::string foldDefault = LocalizationManager::Get("Settings.CollapsedDefault");
            const std::string foldBanner = LocalizationManager::Get("Settings.CollapsedBanner");
            const char* foldStyles[] = { foldDefault.c_str(), foldBanner.c_str() };
            SegmentedPicker(LocalizationManager::Get("Settings.CollapsedStyle").c_str(), &settings->panelCollapsedStyle, foldStyles, 2);

            SectionLabel(LocalizationManager::Get("Settings.SectionIconDesign").c_str());
            const FlowItem iconEffects[] = {
                { LocalizationManager::Get("Settings.Icons3D") + "##panelStyle",  &settings->legendIcon3D },
                { LocalizationManager::Get("Settings.BgShadow") + "##panelStyle", &settings->legendIconShadow },
                { LocalizationManager::Get("Settings.IconGlow") + "##panelStyle", &settings->legendIconGlow },
                { LocalizationManager::Get("Settings.IconGloss") + "##panelStyle", &settings->legendIconGloss },
            };
            CheckboxFlow(iconEffects, 4);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.LegendIconSize") + "##panelStyle").c_str(), &settings->legendIconSizePct, 50, 400, "%d%%");
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.LegendIconDiscs").c_str(), &settings->legendIconDiscs);
            if (settings->legendIconDiscs) {
                ColorEdit4((LocalizationManager::Get("Settings.LegendDiscColor") + "##panelStyle").c_str(),
                           settings->legendDiscR, settings->legendDiscG, settings->legendDiscB, settings->legendDiscA);
                ColorEdit4((LocalizationManager::Get("Settings.LegendRingColor") + "##panelStyle").c_str(),
                           settings->legendRingR, settings->legendRingG, settings->legendRingB, settings->legendRingA);
            }
            ImGuiMCP::Unindent();
        }
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.LegendHeader").c_str())) {
            ImGuiMCP::Indent();
            const char* legendOnOpen[] = { onOpenDisc.c_str(), onOpenStrip.c_str(), onOpenExpanded.c_str() };
            SegmentedPicker((LocalizationManager::Get("Settings.PanelOnOpen") + "##legend").c_str(),
                            &settings->legendOnOpen, legendOnOpen, 3);
            ImGuiMCP::Unindent();
        }
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.ListPanelHeader").c_str())) {
            ImGuiMCP::Indent();
            const char* listOnOpen[] = { onOpenDisc.c_str(), onOpenMinimal.c_str(), onOpenExpanded.c_str() };
            SegmentedPicker((LocalizationManager::Get("Settings.PanelOnOpen") + "##list").c_str(),
                            &settings->listPanelOnOpen, listOnOpen, 3);
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.Width").c_str(), &settings->listPanelWidth, 200, 600);
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MinHeightPct").c_str(), &settings->listPanelMinHeightPct, 0, 95, "%d%%");
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MaxHeightPct").c_str(), &settings->listPanelMaxHeightPct, 30, 95, "%d%%");
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowOverview").c_str(), &settings->listShowOverview);
            if (settings->listShowOverview) {
                ImGuiMCP::SameLine();
                ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowCompanions").c_str(), &settings->listShowCompanions);
            }
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowActiveQuests").c_str(), &settings->listShowActiveQuests);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowHolds").c_str(), &settings->listShowHolds);
            ImGuiMCP::Unindent();
        }
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.MapHoverHeader").c_str())) {
            ImGuiMCP::Indent();
            PanelMapHover(settings);
            ImGuiMCP::Unindent();
        }
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.HoldMapHeader").c_str())) {
            ImGuiMCP::Indent();
            ImGuiMCP::BeginDisabled(!settings->holdRegionsEnabled);
            const std::string optOff     = LocalizationManager::Get("Settings.HoldOptOff");
            const std::string optHovered = LocalizationManager::Get("Settings.HoldOptHovered");
            const std::string optAll     = LocalizationManager::Get("Settings.HoldOptAll");
            const char* holdOptions[] = { optOff.c_str(), optHovered.c_str(), optAll.c_str() };

            ImGuiMCP::Checkbox((LocalizationManager::Get("Settings.HoldShowOnFlatMaps") + "##hold").c_str(), &settings->holdShowOnFlatMaps);
            SectionLabel(LocalizationManager::Get("Settings.HoldSectionAreas").c_str());
            const std::string colourPastel   = LocalizationManager::Get("Settings.HoldColourPastel");
            const std::string colourHeraldic = LocalizationManager::Get("Settings.HoldColourHeraldic");
            const std::string colourSingle   = LocalizationManager::Get("Settings.HoldColourSingle");
            const char* colourStyles[] = { colourPastel.c_str(), colourHeraldic.c_str(), colourSingle.c_str() };
            SegmentedPicker((LocalizationManager::Get("Settings.HoldColourStyle") + "##hold").c_str(), &settings->holdColourStyle, colourStyles, 3);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.HoldTintStrength") + "##hold").c_str(), &settings->holdTintStrength, 0, 100);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.HoldAreaStrength") + "##hold").c_str(), &settings->holdAreaStrength, 0, 100);

            SectionLabel(LocalizationManager::Get("Settings.HoldSectionBorders").c_str());
            SegmentedPicker((LocalizationManager::Get("Settings.HoldBorders") + "##hold").c_str(), &settings->holdBorders, holdOptions, 3);
            if (settings->holdBorders != 0) {
                ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.HoldBorderWidth") + "##hold").c_str(), &settings->holdBorderWidth, 1, 5);
                const std::string borderSolid = LocalizationManager::Get("Settings.HoldBorderSolid");
                const std::string borderGlow  = LocalizationManager::Get("Settings.HoldBorderGlow");
                const char* borderStyles[] = { borderSolid.c_str(), borderGlow.c_str() };
                SegmentedPicker((LocalizationManager::Get("Settings.HoldBorderStyle") + "##hold").c_str(), &settings->holdBorderStyle, borderStyles, 2);
            }

            SectionLabel(LocalizationManager::Get("Settings.HoldSectionNames").c_str());
            SegmentedPicker((LocalizationManager::Get("Settings.HoldShowNames") + "##hold").c_str(), &settings->holdShowNames, holdOptions, 3);
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.CustomPinsHeader").c_str())) {
            ImGuiMCP::Indent();
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.IconScale").c_str(), &settings->markerIconScale, 0.5f, 2.0f, "%.2f");
            ColorEdit4(LocalizationManager::Get("Settings.PinTint").c_str(), settings->pinTintR, settings->pinTintG,
                       settings->pinTintB, settings->pinTintA);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.Icons3D").c_str(), &settings->iconFx3D);
            ImGuiMCP::SameLine();
            ImGuiMCP::Checkbox((LocalizationManager::Get("Settings.BgShadow") + "##IconShadow").c_str(), &settings->iconShadow);
            SectionLabel(LocalizationManager::Get("Settings.SectionCustomCardPlacement").c_str());
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.OffsetX") + "##hover").c_str(), &settings->markerHoverOffsetX, -300, 300);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.OffsetY") + "##hover").c_str(), &settings->markerHoverOffsetY, -300, 300);
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.BadgesHeader").c_str())) {
            ImGuiMCP::Indent();
            PanelMarkers(settings);
            ImGuiMCP::Unindent();
        }
    }

    static void PanelPathTracking(Settings* settings) {
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.TabPathTracking").c_str())) {
            ImGuiMCP::Indent();
        SectionLabel(LocalizationManager::Get("Settings.SectionTrail").c_str());
        ColorEdit4(LocalizationManager::Get("Settings.Color").c_str(), settings->pathTrailColorR, settings->pathTrailColorG,
                   settings->pathTrailColorB, settings->pathTrailColorA);
        ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.Thickness").c_str(), &settings->pathTrailThickness, 1.0f, 8.0f, "%.1f");
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.FadeOlderSegments"), &settings->pathTrailFadeByAge },
                { LocalizationManager::Get("Settings.SmartSpacing"),      &settings->pathTrailSmartSpacing },
            };
            CheckboxFlow(items, 2);
        }
        SectionLabel(LocalizationManager::Get("Settings.SectionCurrentPositionPulse").c_str());
        ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.EnablePulse").c_str(), &settings->pathPulseEnabled);
        ColorEdit3(LocalizationManager::Get("Settings.PulseColor").c_str(), settings->pathPulseColorR, settings->pathPulseColorG,
                   settings->pathPulseColorB);
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.DestinationRouteHeader").c_str())) {
            ImGuiMCP::Indent();
            ImGuiMCP::BeginDisabled(!settings->navRouteEnabled);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.AvoidSwimming").c_str(), &settings->navRouteAvoidSwimming);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowGroundMist").c_str(), &settings->navRouteShowMist);
            ColorEdit4(LocalizationManager::Get("Settings.RouteColor").c_str(), settings->navRouteColorR,
                       settings->navRouteColorG, settings->navRouteColorB, settings->navRouteColorA);
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.RouteThickness").c_str(), &settings->navRouteThickness, 1.0f, 8.0f, "%.1f");
            ColorEdit4(LocalizationManager::Get("Settings.RouteGlowColor").c_str(), settings->navRouteGlowR,
                       settings->navRouteGlowG, settings->navRouteGlowB, settings->navRouteGlowA);
            ColorEdit4(LocalizationManager::Get("Settings.RouteChevronColor").c_str(), settings->navRouteChevronR,
                       settings->navRouteChevronG, settings->navRouteChevronB, settings->navRouteChevronA);
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MistPieces").c_str(), &settings->navRouteHazardCount, 1, 40);
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.MistSpacing").c_str(), &settings->navRouteHazardSpacing, 100.0f, 1000.0f, "%.0f");
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Unindent();
        }
    }

    static void EntityColumns(Settings* settings) {
        const std::string radarLabel   = LocalizationManager::Get("Settings.ColumnRadar");
        const std::string inspectLabel = LocalizationManager::Get("Settings.ColumnInspect");
        const float spacing  = (ImGuiMCP::GetStyle() ? ImGuiMCP::GetStyle()->ItemSpacing.x : 8.0f);
        const float box      = ImGuiMCP::GetFrameHeight();
        const float radarW   = std::max(box, ImGuiMCP::CalcTextSize(radarLabel.c_str()).x) + spacing;
        const float inspectW = std::max(box, ImGuiMCP::CalcTextSize(inspectLabel.c_str()).x) + spacing;
        const float startX   = ImGuiMCP::GetCursorPosX();

        ImGuiMCP::TextDisabled("%s", radarLabel.c_str());
        ImGuiMCP::SameLine(startX + radarW);
        ImGuiMCP::TextDisabled("%s", inspectLabel.c_str());

        for (const auto& group : RadarEntityRows::kGroups) {
            SectionLabel(LocalizationManager::Get(group.labelKey).c_str());
            for (int i = 0; i < group.count; ++i) {
                const auto& row = group.rows[i];
                ImGuiMCP::PushID(row.labelKey);
                ImGuiMCP::Checkbox("##radar", &(settings->*row.radar));
                ImGuiMCP::SameLine(startX + radarW);
                ImGuiMCP::Checkbox("##inspect", &(settings->*row.inspect));
                ImGuiMCP::SameLine(startX + radarW + inspectW);
                ImGuiMCP::TextUnformatted(LocalizationManager::Get(row.labelKey).c_str());
                ImGuiMCP::PopID();
            }
        }
    }

    static void PanelRadarInspect(Settings* settings) {
        constexpr float kLabelShare = 0.42f;
        ImGuiMCP::PushItemWidth(-ImGuiMCP::GetContentRegionAvail().x * kLabelShare);

        SectionLabel(LocalizationManager::Get("Settings.SectionHUD").c_str());
        {
            const FlowItem items[] = {
                { LocalizationManager::Get("Settings.HideCompass"),      &settings->navHideCompass },
                { LocalizationManager::Get("Settings.HideCNOQuestList"), &settings->navHideCNOQuestList },
            };
            CheckboxFlow(items, 2);
        }
        ImGuiMCP::Spacing();

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.BothViewsHeader").c_str())) {
            ImGuiMCP::Indent();
            SectionLabel(LocalizationManager::Get("Settings.SectionVisibility").c_str());
            {
                float rangeMeters = settings->navMarkerRange / Settings::kUnitsPerMeter;
                if (ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.ShowMarkersWithin").c_str(), &rangeMeters, 100.0f, 5000.0f, "%.0f m")) {
                    settings->navMarkerRange = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MaxQuestMarkers").c_str(), &settings->navMaxQuestMarkers, 0, 10);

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
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.DetectionRange").c_str(), &settings->navActorProximityUnits, 200.0f, 4000.0f, "%.0f");

            SectionLabel(LocalizationManager::Get("Settings.EntityIconStyle").c_str());
            ColorEdit4(LocalizationManager::Get("Settings.Background").c_str(),
                       settings->navEntityIconBgR, settings->navEntityIconBgG,
                       settings->navEntityIconBgB, settings->navEntityIconBgA);
            ColorEdit4(LocalizationManager::Get("Settings.Border").c_str(),
                       settings->navEntityIconBorderR, settings->navEntityIconBorderG,
                       settings->navEntityIconBorderB, settings->navEntityIconBorderA);
            ColorEdit4(LocalizationManager::Get("Settings.IconTint").c_str(),
                       settings->navEntityIconTintR, settings->navEntityIconTintG,
                       settings->navEntityIconTintB, settings->navEntityIconTintA);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.Icons3D").c_str(), &settings->navEntityIcon3D);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.BgShadow").c_str(), &settings->navEntityIconShadow);
            ImGuiMCP::BeginDisabled(!PNGIIBridge::HasDoorDestinations());
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.DoorDestinationIcons").c_str(), &settings->navDoorDestinationIcons);
            ImGuiMCP::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.RadarMapImageHeader").c_str());
            ImGuiMCP::TextDisabled("%s", LocalizationManager::Get("Settings.RadarMapImageDesc").c_str());
            ImGuiMCP::Checkbox((LocalizationManager::Get("Settings.LookFloorSlice") + "##look").c_str(), &settings->navFloorSlice);
            ImGuiMCP::TextDisabled("%s", LocalizationManager::Get("Settings.LookFloorSliceDesc").c_str());
            ImGuiMCP::BeginDisabled(!settings->navFloorSlice);
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.LookFloorSliceHeight") + "##look").c_str(), &settings->navFloorSliceAboveUnits, 100.0f, 2000.0f, "%.0f");
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.GlanceRadarHeader").c_str())) {
            ImGuiMCP::Indent();
            int radarLayout = settings->MatchingGlanceLayout();
            {
                const std::string classic = LocalizationManager::Get("Settings.GlanceLayoutClassic");
                const std::string ring = LocalizationManager::Get("Settings.GlanceLayoutRing");
                const char* layouts[] = { classic.c_str(), ring.c_str() };
                if (SegmentedPicker(LocalizationManager::Get("Settings.GlanceLayout").c_str(), &radarLayout, layouts, Settings::kLayoutCount)) {
                    settings->ApplyGlanceLayout(radarLayout);
                }
            }
            ImGuiMCP::Spacing();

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
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.Size") + "##glance").c_str(), &settings->navGlanceSize, 100, 500);
            {
                const std::string circle = LocalizationManager::Get("Settings.Circle");
                const std::string square = LocalizationManager::Get("Settings.Square");
                const char* shapes[] = { circle.c_str(), square.c_str() };
                SegmentedPicker(LocalizationManager::Get("Settings.GlanceShape").c_str(),
                                &settings->navGlanceShape, shapes, 2);
            }
            {
                const std::string fixedNorth = LocalizationManager::Get("Settings.GlanceFixedNorth");
                const std::string followCamera = LocalizationManager::Get("Settings.GlanceFollowCamera");
                const char* orientations[] = { fixedNorth.c_str(), followCamera.c_str() };
                SegmentedPicker(LocalizationManager::Get("Settings.GlanceOrientation").c_str(),
                                &settings->navGlanceOrientation, orientations, 2);
            }
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ZoomMap") + "##glance").c_str(), &settings->navGlanceRangeUnits, 400.0f, 3000.0f, "%.0f");
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ZoomMapIndoors") + "##glance").c_str(), &settings->navGlanceRangeIndoorUnits, 400.0f, 3000.0f, "%.0f");

            {
                auto* io = ImGuiMCP::GetIO();
                const ImGuiMCP::ImVec2 disp = io ? io->DisplaySize : ImGuiMCP::ImVec2{ 1920.0f, 1080.0f };
                const int drawnMaxX = GlanceBounds::maxPosX.load();
                const int drawnMaxY = GlanceBounds::maxPosY.load();
                const int maxX = drawnMaxX >= 0 ? drawnMaxX : std::max(0, static_cast<int>(disp.x) - settings->navGlanceSize);
                const int maxY = drawnMaxY >= 0 ? drawnMaxY : std::max(0, static_cast<int>(disp.y) - settings->navGlanceSize);
                ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.PositionX") + "##glance").c_str(), &settings->navGlancePosX, 0, maxX);
                ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.PositionY") + "##glance").c_str(), &settings->navGlancePosY, 0, maxY);
                if (ImGuiMCP::Button((LocalizationManager::Get("Settings.ResetPosition") + "##glance").c_str())) {
                    settings->navGlancePosX = maxX - 22;
                    settings->navGlancePosY = 22;
                }
            }

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionRim").c_str());
            ImGuiMCP::Checkbox((LocalizationManager::Get("Settings.GildedFrame") + "##glance").c_str(), &settings->navGlanceGilded);
            ImGuiMCP::BeginDisabled(settings->navGlanceGilded);
            ColorEdit4(LocalizationManager::Get("Settings.GlanceBorderColor").c_str(),
                       settings->navGlanceBorderR, settings->navGlanceBorderG,
                       settings->navGlanceBorderB, settings->navGlanceBorderA);
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceRimBand").c_str(), &settings->navGlanceRimBand);
            ImGuiMCP::BeginDisabled(!settings->navGlanceRimBand);
            ColorEdit4(LocalizationManager::Get("Settings.GlanceRimBandColor").c_str(),
                       settings->navGlanceRimBandR, settings->navGlanceRimBandG,
                       settings->navGlanceRimBandB, settings->navGlanceRimBandA);
            ImGuiMCP::EndDisabled();
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.GlanceRimIconOffset").c_str(), &settings->navGlanceRimIconOffset, -40, 40);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceShowCardinals").c_str(), &settings->navGlanceShowCardinals);
            ImGuiMCP::BeginDisabled(!settings->navGlanceShowCardinals);
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.GlanceCardinalOffset").c_str(), &settings->navGlanceCardinalOffset, -40, 40);
            ImGuiMCP::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.SectionEnemies").c_str());
            ImGuiMCP::BeginDisabled(!settings->navActorShowHostile);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowEnemiesOnRim").c_str(), &settings->navActorHostilesOnRim);
            ImGuiMCP::EndDisabled();
            ImGuiMCP::BeginDisabled(!settings->navActorShowHostile || !settings->navActorHostilesOnRim);
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.EnemyRange").c_str(), &settings->navActorHostileRangeUnits, 200.0f, 8000.0f, "%.0f");
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.EnemyTrackOffset").c_str(), &settings->navGlanceHostileTrackOffset, -40, 40);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.EnemyThreatArcs").c_str(), &settings->navActorHostileArcs);
            ImGuiMCP::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.SectionRimMarkers").c_str());
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowRimMarkers").c_str(), &settings->navRimMarkersEnabled);
            ImGuiMCP::BeginDisabled(!settings->navRimMarkersEnabled);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.HideMapMarkersInCombat").c_str(), &settings->navRimMarkersHideInCombat);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.RimShowUndiscovered").c_str(), &settings->navRimShowUndiscovered);
            {
                float rangeMeters = settings->navRimMarkerRange / Settings::kUnitsPerMeter;
                if (ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ShowMarkersWithin") + "##rim").c_str(), &rangeMeters, 50.0f, 2000.0f, "%.0f m")) {
                    settings->navRimMarkerRange = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MaxRimMarkers").c_str(), &settings->navMaxRimMarkers, 1, 30);
            ImGuiMCP::TextUnformatted(LocalizationManager::Get("Settings.RimCategories").c_str());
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
            ImGuiMCP::EndDisabled();

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionIcons").c_str());
            const bool pinSizeChanged = ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##glance").c_str(), &settings->navGlancePinSize, 6, 24);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.ActorDotSize") + "##glance").c_str(), &settings->navGlanceActorDotSize, 2, 16);
            ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.PlayerArrowSize").c_str(), &settings->navGlancePlayerArrowSize, 10, 48);
            if (pinSizeChanged && radarLayout >= 0) settings->ApplyGlanceLayout(radarLayout);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.EntityIconSize") + "##glance").c_str(), &settings->navGlanceEntityIconSize, 12, 48);
            ImGuiMCP::BeginDisabled(!settings->navDoorDestinationIcons);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.DoorIconSize") + "##glance").c_str(), &settings->navGlanceDoorIconSize, 6, 48);
            ImGuiMCP::EndDisabled();
            {
                const std::string unlimitedLabel = LocalizationManager::Get("Settings.Unlimited");
                ImGuiMCP::SliderInt(LocalizationManager::Get("Settings.MaxCustomMarkers").c_str(), &settings->navMaxCustomMarkers, 0, 30,
                                 settings->navMaxCustomMarkers == 0 ? unlimitedLabel.c_str() : "%d");
            }

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionLabel").c_str());
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceShowLabel").c_str(), &settings->navGlanceShowLabel);
            // The label gates on GlanceShowLabel in MinimapRenderer, so these follow it.
            ImGuiMCP::BeginDisabled(!settings->navGlanceShowLabel);
            ImGuiMCP::SliderFloat(LocalizationManager::Get("Settings.GlanceLabelScale").c_str(), &settings->navGlanceLabelScale, 0.5f, 3.0f, "%.2f");
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceLabelGilded").c_str(), &settings->navGlanceLabelGilded);
            ColorEdit3(LocalizationManager::Get("Settings.GlanceLabelColor").c_str(), settings->navGlanceLabelColorR,
                       settings->navGlanceLabelColorG, settings->navGlanceLabelColorB);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceLabelShowDistance").c_str(), &settings->navGlanceLabelShowDistance);
            ImGuiMCP::SameLine();
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.GlanceLabelShowIcon").c_str(), &settings->navGlanceLabelShowIcon);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.ShowEnemyInCombat").c_str(), &settings->navGlanceLabelCombatEnemy);
            ImGuiMCP::Checkbox(LocalizationManager::Get("Settings.NameNearbyIndoors").c_str(), &settings->navGlanceLabelNearbyIndoors);
            {
                const std::string unitMetric   = LocalizationManager::Get("Settings.DistanceUnitsMetric");
                const std::string unitImperial = LocalizationManager::Get("Settings.DistanceUnitsImperial");
                const char* labelUnits[] = { unitMetric.c_str(), unitImperial.c_str() };
                SegmentedPicker((LocalizationManager::Get("Settings.DistanceUnits") + "##glancelabel").c_str(),
                                &settings->navGlanceLabelDistanceUnits, labelUnits, 2);
            }
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.InspectModeHeader").c_str())) {
            ImGuiMCP::Indent();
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
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.SizePercent") + "##inspect").c_str(), &settings->navInspectSizePct, 50, 100);
            ImGuiMCP::Checkbox((LocalizationManager::Get("Settings.GildedFrame") + "##inspect").c_str(), &settings->navInspectGilded);
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.InspectOpacity") + "##inspect").c_str(), &settings->navInspectOpacity, 0.2f, 1.0f, "%.2f");
            {
                const std::string fixedNorth = LocalizationManager::Get("Settings.GlanceFixedNorth");
                const std::string followCamera = LocalizationManager::Get("Settings.GlanceFollowCamera");
                const char* orientations[] = { fixedNorth.c_str(), followCamera.c_str() };
                SegmentedPicker((LocalizationManager::Get("Settings.GlanceOrientation") + "##inspect").c_str(),
                             &settings->navInspectOrientation, orientations, 2);
            }
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.ZoomMapRadarMode") + "##inspect").c_str(), &settings->navInspectRadarRangeUnits, 1000.0f, 8000.0f, "%.0f");

            SectionLabel(LocalizationManager::Get("Settings.GlanceSectionIcons").c_str());
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##inspect").c_str(), &settings->navInspectPinSize, 12, 48);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.ActorDotSize") + "##inspect").c_str(), &settings->navInspectActorDotSize, 3, 24);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.EntityIconSize") + "##inspect").c_str(), &settings->navInspectEntityIconSize, 10, 80);
            ImGuiMCP::BeginDisabled(!settings->navDoorDestinationIcons);
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.DoorIconSize") + "##inspect").c_str(), &settings->navInspectDoorIconSize, 12, 80);
            ImGuiMCP::EndDisabled();
            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.WhatToShowHeader").c_str())) {
            ImGuiMCP::Indent();
            EntityColumns(settings);
            ImGuiMCP::Unindent();
        }
        ImGuiMCP::PopItemWidth();
    }

    static void PanelBeacons(Settings* settings) {
        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.WorldBeaconsHeader").c_str())) {
            ImGuiMCP::Indent();
            ImGuiMCP::TextUnformatted(LocalizationManager::Get("Settings.BeaconStyle").c_str());
            ImGuiMCP::SameLine();
            ImGuiMCP::RadioButton((LocalizationManager::Get("Settings.BeaconStyleWisp") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 0);
            ImGuiMCP::SameLine();
            ImGuiMCP::RadioButton((LocalizationManager::Get("Settings.BeaconStyleGold") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 1);
            ImGuiMCP::SameLine();
            ImGuiMCP::RadioButton((LocalizationManager::Get("Settings.BeaconStyleBlue") + "##beaconStyle").c_str(), &settings->navBeaconStyle, 2);
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.ShowTitle") + "##beacon", &settings->navBeaconShowTitle },
                    { LocalizationManager::Get("Settings.ShowIcon") + "##beacon", &settings->navBeaconShowIcon },
                };
                CheckboxFlow(items, 2);
            }
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.PinSize") + "##beacon").c_str(), &settings->navBeaconPinSize, 12, 48);
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.PillarHeight") + "##beacon").c_str(), &settings->navBeaconPillarHeight,
                                  50.0f, 2000.0f, "%.0f");
            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.NearHeight") + "##beacon").c_str(), &settings->navBeaconNearScale,
                                  0.05f, 1.0f, "%.2f");
            {
                float fadeMeters = settings->navBeaconFadeNearUnits / Settings::kUnitsPerMeter;
                if (ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.FadeNear") + "##beacon").c_str(), &fadeMeters, 1.0f, 30.0f, "%.0f m")) {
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
            ImGuiMCP::Spacing();

            ImGuiMCP::Unindent();
        }

        if (ImGuiMCP::CollapsingHeader(LocalizationManager::Get("Settings.LootBeamsHeader").c_str())) {
            ImGuiMCP::Indent();
            {
                const std::string modern = LocalizationManager::Get("Settings.LootBeamModern");
                const std::string wisp = LocalizationManager::Get("Settings.LootBeamWisp");
                const char* designs[] = { modern.c_str(), wisp.c_str() };
                SegmentedPicker(LocalizationManager::Get("Settings.LootBeamDesign").c_str(),
                                &settings->lootBeamDesign, designs, 2);
            }
            {
                const bool modern = settings->lootBeamDesign == 0;
                ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.LootBeamBottomWidth") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernBottomWidth : &settings->lootBeamWispBottomWidth,
                    0.0f, modern ? 36.0f : 20.0f, "%.2f px", ImGuiMCP::ImGuiSliderFlags_AlwaysClamp);
                ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.LootBeamTopWidth") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernTopWidth : &settings->lootBeamWispTopWidth,
                    0.0f, modern ? 36.0f : 20.0f, "%.2f px", ImGuiMCP::ImGuiSliderFlags_AlwaysClamp);
                ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.LootBeamGroundGlow") + "##lootbeam").c_str(),
                    modern ? &settings->lootBeamModernGroundGlow : &settings->lootBeamWispGroundGlow,
                    0.0f, 1.0f, "%.2f", ImGuiMCP::ImGuiSliderFlags_AlwaysClamp);
            }
            ImGuiMCP::Spacing();
            {
                const FlowItem items[] = {
                    { LocalizationManager::Get("Settings.HideInCombat") + "##lootbeam", &settings->lootBeamHideInCombat },
                    { LocalizationManager::Get("Settings.HideAfterLooting") + "##lootbeam", &settings->lootBeamHideAfterLooting },
                    { LocalizationManager::Get("Settings.HideAfterInspecting") + "##lootbeam", &settings->lootBeamHideAfterInspecting },
                    { LocalizationManager::Get("Settings.DiscoverOnSight") + "##lootbeam", &settings->lootBeamRequireLOS },
                    { LocalizationManager::Get("Settings.HideBehindWalls") + "##lootbeam", &settings->lootBeamOcclusion },
                    { LocalizationManager::Get("Settings.HideOwnedLoot") + "##lootbeam", &settings->lootBeamHideOwned },
                    { LocalizationManager::Get("Settings.TrackDroppedWeapons") + "##lootbeam", &settings->lootBeamTrackDroppedWeapons },
                };
                CheckboxFlow(items, 7);
            }
            ImGuiMCP::Spacing();

            {
                float rangeMeters = settings->lootBeamRangeUnits / Settings::kUnitsPerMeter;
                if (ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Range") + "##lootbeam").c_str(), &rangeMeters, 3.0f, 85.0f, "%.0f m")) {
                    settings->lootBeamRangeUnits = rangeMeters * Settings::kUnitsPerMeter;
                }
            }
            {
                float bandMeters = settings->lootBeamZBandUnits / Settings::kUnitsPerMeter;
                if (ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.FloorBand") + "##lootbeam").c_str(), &bandMeters, 1.0f, 28.0f, "%.0f m")) {
                    settings->lootBeamZBandUnits = bandMeters * Settings::kUnitsPerMeter;
                }
            }
            ImGuiMCP::Spacing();

            ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.BeamLength") + "##lootbeam").c_str(), &settings->lootBeamLengthUnits,
                                  20.0f, 600.0f, "%.0f");
            {
                float brightnessPct = settings->lootBeamBrightness * 100.0f;
                if (ImGuiMCP::SliderFloat((LocalizationManager::Get("Settings.Brightness") + "##lootbeam").c_str(), &brightnessPct, 10.0f, 100.0f, "%.0f%%")) {
                    settings->lootBeamBrightness = brightnessPct / 100.0f;
                }
            }
            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.IconSize") + "##lootbeam").c_str(), &settings->lootBeamIconSize, 10, 48);
            ImGuiMCP::Spacing();

            ImGuiMCP::SliderInt((LocalizationManager::Get("Settings.MinGoldValue") + "##lootbeam").c_str(),
                                &settings->lootBeamMinGoldValue, 0, 5000,
                                (settings->lootBeamMinGoldValue == 0 ? LocalizationManager::Get("Settings.GoldOff")
                                                                  : LocalizationManager::Get("Settings.GoldValueFormat")).c_str());
            ImGuiMCP::Spacing();

            if (ImGuiMCP::TreeNode((LocalizationManager::Get("Settings.LootTypesTree") + "##lootbeam").c_str())) {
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
                    CheckboxFlow(items, static_cast<int>(sizeof(items) / sizeof(items[0])));
                }
                ImGuiMCP::TreePop();
            }
            ImGuiMCP::Unindent();
        }
    }

    static void DrawActivePanel(Settings* settings) {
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
    }

    static void __stdcall RenderFrameworkSettings() {
        auto* settings = Settings::GetSingleton();
        if (!settings) {
            return;
        }

        if (!g_tabInitialized) {
            const auto value = settings->menuActiveTab;
            g_activeTab = value >= 0 && value < static_cast<std::int32_t>(Tab::Count)
                ? static_cast<Tab>(value)
                : Tab::General;
            g_tabInitialized = true;
        }

        if (ImGuiMCP::BeginChild("CMMSettingsContent", ImGuiMCP::ImVec2(0.0f, -45.0f))) {
            DrawBanner();
            DrawTabs(settings);
            DrawActivePanel(settings);
        }
        ImGuiMCP::EndChild();

        ImGuiMCP::Separator();
        if (ImGuiMCP::Button(
                LocalizationManager::Get("Settings.SaveSettingsButton").c_str(),
                ImGuiMCP::ImVec2(-1.0f, 0.0f))) {
            settings->Save();
        }
    }

    namespace About {

        struct Line { const char* title; const char* text; };

        constexpr Line kWhatsNew[] = {
            { "World Map", "Hover a hold to highlight it and see its details. Hover a dungeon to see its enemy level, with skulls when it is above yours." },
            { "Map Hover", "Hovering markers is much more responsive. Choose no card, name only or the full card." },
            { "Mini Radar", "Ready-made layouts, clearer quest labels, and separate view distances for indoors and outdoors." },
            { "Inspect", "Look at a marker or door to set a route to it, and step through loot, containers, corpses, ingredients and people." },
            { "New Look", "New fonts, Legend icon styles, and one shared style for the List panel and both Legends." },
            { "Controller", "Works across the map panels, Inspect and the settings window. Typing notes still needs a keyboard." },
            { "Marker Pictures", "Saved in your Documents folder, so MO2's Overwrite stays clean. Pick another folder with PictureFolder in CustomMarkers.ini." },
            { "Settings", "Reorganised so each panel, the Mini Radar and Inspect have their options in one place." },
        };

        constexpr Line kRecommended[] = {
            { "Local Map Enhanced", "Colored map and 3D shading for the local map, Mini Radar and Inspect, plus a full screen local map." },
            { "PNG Icon Injector", "Custom icons for map markers, doors and the Mini Radar." },
            { "Party Sheet", "Overlays step aside while its panels are open." },
        };

        void DrawSection(const char* a_title, const Line* a_lines, std::size_t a_count) {
            ImGuiMCP::TextColored(ImGuiMCP::ImVec4{ 0.88f, 0.84f, 0.72f, 1.0f }, "%s", a_title);
            ImGuiMCP::Separator();
            for (std::size_t i = 0; i < a_count; ++i) {
                ImGuiMCP::TextColored(ImGuiMCP::ImVec4{ 0.96f, 0.84f, 0.56f, 1.0f }, "%s", a_lines[i].title);
                ImGuiMCP::Indent();
                ImGuiMCP::TextWrapped("%s", a_lines[i].text);
                ImGuiMCP::Unindent();
            }
            ImGuiMCP::Spacing();
        }

        void __stdcall Render() {
            DrawBanner();
            ImGuiMCP::Text("Custom Markers v%s", VersionNotice::CurrentVersion().c_str());
            ImGuiMCP::Spacing();
            DrawSection(LocalizationManager::Get("About.WhatsNew").c_str(), kWhatsNew, std::size(kWhatsNew));
            DrawSection(LocalizationManager::Get("About.Recommended").c_str(), kRecommended, std::size(kRecommended));
        }
    }
}

void SettingsMenu::RegisterWithMenuFramework() {
    if (SettingsMenuFramework::g_registered) {
        return;
    }

    auto module = GetMenuFrameworkModule();
    if (!module || !GetProcAddress(module, "AddSectionItem")) {
        return;
    }

    SKSEMenuFramework::SetSection("Custom Markers");
    static const std::string hudLabel = LocalizationManager::Get("About.HudSettingsPage");
    static const std::string aboutLabel = LocalizationManager::Get("About.Page");
    SKSEMenuFramework::AddSectionItem(hudLabel, &SettingsMenuFramework::RenderFrameworkSettings);
    SKSEMenuFramework::AddSectionItem(aboutLabel, &SettingsMenuFramework::About::Render);
    SettingsMenuFramework::g_registered = true;
    logger::info("SettingsMenu: registered with SKSE Menu Framework");
}
