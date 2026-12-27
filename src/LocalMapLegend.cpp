#include "LocalMapLegend.h"
#include "FontManager.h"
#include "InputHandler.h"
#include "ImGui/Renderer.h"
#include "LocalizationManager.h"
#include "LocalMapRenderer.h"
#include "MapDrawHelpers.h"
#include "MapTheme.h"
#include "PanelStyle.h"
#include "Settings.h"
#include "TextureManager.h"
#include "UIScale.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace {
    using LocalMapLegend::Row;

    struct RowDef {
        const char* headingKey;
        const char* labelKey;
        const char* iconName;
        bool Settings::* shown;
        ImU32       dotColor;
    };

    constexpr RowDef kRows[] = {
        { "Settings.ActorsHeader", "LocalMapLegend.Allies", nullptr, &Settings::localLegendAllies, MapTheme::kActorAlly },
        { nullptr, "LocalMapLegend.Hostiles", nullptr, &Settings::localLegendHostiles, MapTheme::kActorHostile },
        { nullptr, "LocalMapLegend.Neutral",  nullptr, &Settings::localLegendNeutral,  MapTheme::kActorNeutral },
        { nullptr, "LocalMapLegend.Wildlife", nullptr, &Settings::localLegendWildlife, MapTheme::kActorAnimal },

        { "Settings.Containers", "Settings.Chests", "chest", &Settings::localLegendChests, 0 },
        { nullptr, "Settings.Barrels",     "barrel",    &Settings::localLegendBarrels,     0 },
        { nullptr, "Settings.Sacks",       "sack",      &Settings::localLegendSacks,       0 },
        { nullptr, "Settings.Urns",        "urn",       &Settings::localLegendUrns,        0 },
        { nullptr, "Settings.Coffins",     "coffin",    &Settings::localLegendCoffins,     0 },
        { nullptr, "Settings.Strongboxes", "strongbox", &Settings::localLegendStrongboxes, 0 },
        { nullptr, "Settings.OtherContainers", "container", &Settings::localLegendOtherContainers, 0 },

        { "Settings.LooseLoot", "Settings.Weapons", "weapon", &Settings::localLegendWeapons, 0 },
        { nullptr, "Settings.Ammo",     "ammo",     &Settings::localLegendAmmo,     0 },
        { nullptr, "Settings.Armor",    "armor",    &Settings::localLegendArmor,    0 },
        { nullptr, "Settings.Gold",     "gold",     &Settings::localLegendGold,     0 },
        { nullptr, "Settings.Keys",     "key",      &Settings::localLegendKeys,     0 },
        { nullptr, "Settings.Potions",  "potion",   &Settings::localLegendPotions,  0 },
        { nullptr, "Settings.Food",     "food",     &Settings::localLegendFood,     0 },
        { nullptr, "Settings.Drinks",   "drink",    &Settings::localLegendDrinks,   0 },
        { nullptr, "Settings.Books",    "book",     &Settings::localLegendBooks,    0 },
        { nullptr, "Settings.SoulGems", "soulgem",  &Settings::localLegendSoulGems, 0 },
        { nullptr, "Settings.Scrolls",  "scroll",   &Settings::localLegendScrolls,  0 },
        { nullptr, "Settings.OreVeins", "misc_ore", &Settings::localLegendOreVeins, 0 },

        { "Settings.Corpses", "Settings.Humanoids", "corpse", &Settings::localLegendCorpseHumanoids, 0 },
        { nullptr, "Settings.Creatures", "corpse_creature", &Settings::localLegendCorpseCreatures, 0 },

        { "Settings.Ingredients", "Settings.LooseIngredients", "ingredient", &Settings::localLegendIngredientsLoose, 0 },
        { nullptr, "Settings.Plants", "plant", &Settings::localLegendPlants, 0 },
    };
    static_assert(std::size(kRows) == static_cast<std::size_t>(Row::kCount),
                  "kRows must stay in sync with Row");

    constexpr float kHiddenDim = 0.35f;
    constexpr float kClickSlopPx = 4.0f;
    constexpr float kActorDotFrac = 0.28f;
    constexpr float kDiscIconFrac = 0.8f;
    constexpr float kHeadingTextFrac = 0.85f;
    constexpr float kHeadingTrackFrac = 0.12f;
    constexpr float kHeadingMinShrink = 0.8f;
    constexpr float kExpandedWidthEm = 12.0f;
    constexpr float kMinLabelWidthEm = 6.0f;
    constexpr float kCountTextFrac = 0.65f;
    constexpr int kMaxShownCount = 99;

    bool g_mouseOver = false;

    struct HitAreas {
        bool                visible = false;
        ImVec4              window{};
        ImVec4              header{};
        std::vector<ImVec4> rows;
    };
    std::mutex g_hitMutex;
    HitAreas   g_hitAreas;

    constexpr int    kNoAction     = -1;
    constexpr int    kHeaderAction = -2;
    std::atomic<int> g_pendingAction{ kNoAction };

    void PublishHitAreas(HitAreas a_areas) {
        std::scoped_lock lock{ g_hitMutex };
        g_hitAreas = std::move(a_areas);
    }

    bool  g_headerPressed = false;
    ImVec2 g_headerPressPos{};

    bool  g_windowPressed = false;
    ImVec2 g_windowPressPos{};

    std::string ToHeadingCaps(std::string a_text) {
        for (char& c : a_text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return a_text;
    }

    void DrawGroupHeading(ImDrawList* a_dl, ImFont* a_font, float a_fontSize, ImVec2 a_pos, float a_rowWidth,
                          bool a_spacedCaps, ImU32 a_col, const std::string& a_label) {
        const std::string text = a_spacedCaps ? ToHeadingCaps(a_label) : a_label;
        const auto measure = [&](float a_size) {
            return MapDraw::DrawTrackedText(nullptr, a_font, a_size, ImVec2(), a_spacedCaps ? a_size * kHeadingTrackFrac : 0.0f, 0, text);
        };
        const float lineGap  = UIScale::Px(8.0f);
        const float minLineW = UIScale::Px(24.0f);

        float size = a_fontSize;
        float textW = measure(size);
        const float roomForText = a_rowWidth - lineGap - minLineW;
        if (textW > roomForText) {
            size = std::floor(a_fontSize * (std::max)(kHeadingMinShrink, roomForText / textW));
            textW = measure(size);
        }
        if (textW > a_rowWidth) {
            size *= a_rowWidth / textW;
            textW = measure(size);
        }

        const float textY = a_pos.y + (a_fontSize - size) * 0.5f;
        MapDraw::DrawTrackedText(a_dl, a_font, size, ImVec2(a_pos.x, textY),
                                 a_spacedCaps ? size * kHeadingTrackFrac : 0.0f, a_col, text);

        const float lineLeft  = std::floor(a_pos.x + textW + lineGap);
        const float lineRight = std::floor(a_pos.x + a_rowWidth);
        if (lineRight - lineLeft < minLineW) return;
        const float lineTop    = std::floor(a_pos.y + a_fontSize * 0.5f);
        const float lineBottom = lineTop + (std::max)(1.0f, std::round(UIScale::Px(1.0f)));
        const float fadeStart  = std::floor(lineLeft + (lineRight - lineLeft) * 0.6f);
        const ImU32 lineCol    = MapDraw::WithAlpha(a_col, 0.55f);
        const ImU32 lineClear  = MapDraw::WithAlpha(a_col, 0.0f);
        a_dl->AddRectFilled(ImVec2(lineLeft, lineTop), ImVec2(fadeStart, lineBottom), lineCol);
        a_dl->AddRectFilledMultiColor(ImVec2(fadeStart, lineTop), ImVec2(lineRight, lineBottom),
                                      lineCol, lineClear, lineClear, lineCol);
    }

    void StoreWindowPosition(const ImVec2& a_pos) {
        auto* settings = Settings::GetSingleton();
        settings->localLegendPosX = static_cast<std::int32_t>(a_pos.x);
        settings->localLegendPosY = static_cast<std::int32_t>(a_pos.y);
        settings->SaveLocalMapLegend();
    }
}

namespace LocalMapLegend {
    Row RowForEntity(EntityMarkerSource::Category, EntityMarkerSource::SubCategory a_sub) {
        using Sub = EntityMarkerSource::SubCategory;
        switch (a_sub) {
            case Sub::ContChest:      return Row::Chests;
            case Sub::ContBarrel:     return Row::Barrels;
            case Sub::ContSack:
            case Sub::ContSatchel:    return Row::Sacks;
            case Sub::ContUrn:        return Row::Urns;
            case Sub::ContCoffin:     return Row::Coffins;
            case Sub::ContStrongbox:  return Row::Strongboxes;
            case Sub::ContOther:      return Row::OtherContainers;
            case Sub::LootWeapon:     return Row::Weapons;
            case Sub::LootAmmo:       return Row::Ammo;
            case Sub::LootArmor:      return Row::Armor;
            case Sub::LootGold:
            case Sub::LootCoinPurse:  return Row::Gold;
            case Sub::LootKey:        return Row::Keys;
            case Sub::LootPotion:     return Row::Potions;
            case Sub::LootFood:       return Row::Food;
            case Sub::LootDrink:      return Row::Drinks;
            case Sub::LootSpellTome:
            case Sub::LootBook:       return Row::Books;
            case Sub::LootSoulGem:    return Row::SoulGems;
            case Sub::LootScroll:     return Row::Scrolls;
            case Sub::LootOreVein:    return Row::OreVeins;
            case Sub::CorpseHumanoid: return Row::Humanoids;
            case Sub::CorpseCreature: return Row::Creatures;
            case Sub::IngrLoose:      return Row::LooseIngredients;
            case Sub::IngrPlant:      return Row::Plants;
            default:                  return kNoRow;
        }
    }

    Row RowForActor(ActorMarkerSource::ActorMarker::Allegiance a_allegiance) {
        using Al = ActorMarkerSource::ActorMarker::Allegiance;
        switch (a_allegiance) {
            case Al::Ally:    return Row::Allies;
            case Al::Hostile: return Row::Hostiles;
            case Al::Neutral: return Row::Neutral;
            case Al::Animal:  return Row::Wildlife;
        }
        return kNoRow;
    }

    bool IsRowShown(Row a_row) {
        if (a_row == kNoRow) return false;
        return Settings::GetSingleton()->*kRows[static_cast<std::size_t>(a_row)].shown;
    }

    std::string RowLabel(Row a_row) {
        if (a_row == kNoRow) return {};
        return LocalizationManager::Get(kRows[static_cast<std::size_t>(a_row)].labelKey);
    }

    std::string CategoryLabel(EntityMarkerSource::Category a_cat) {
        using Cat = EntityMarkerSource::Category;
        switch (a_cat) {
            case Cat::Container:  return LocalizationManager::Get("Settings.Containers");
            case Cat::LooseLoot:  return LocalizationManager::Get("Settings.LooseLoot");
            case Cat::Corpse:     return LocalizationManager::Get("Settings.Corpses");
            case Cat::Ingredient: return LocalizationManager::Get("Settings.Ingredients");
            case Cat::Door:       break;
        }
        return {};
    }

    bool IsMouseOver() { return g_mouseOver; }

    bool TryControllerActivate(float a_x, float a_y) {
        const auto contains = [&](const ImVec4& r) { return a_x >= r.x && a_x <= r.z && a_y >= r.y && a_y <= r.w; };
        std::scoped_lock lock{ g_hitMutex };
        if (!g_hitAreas.visible || !contains(g_hitAreas.window)) return false;

        int action = contains(g_hitAreas.header) ? kHeaderAction : kNoAction;
        for (std::size_t i = 0; action == kNoAction && i < g_hitAreas.rows.size(); ++i) {
            if (contains(g_hitAreas.rows[i])) action = static_cast<int>(i);
        }
        if (action != kNoAction) g_pendingAction.store(action);
        if (Settings::GetSingleton()->inputVerboseLog) {
            logger::info("[InputVerbose] controller_map_A target=local_legend action={}", action);
        }
        return true;
    }

    void Draw(const Counts& a_counts, ImVec2 a_anchor) {
        auto* settings = Settings::GetSingleton();

        if (!settings->localLegendShown) {
            g_mouseOver = false;
            PublishHitAreas({});
            return;
        }

        const float geometryScale = UIScale::Master();
        const float fontScale     = UIScale::Font();
        const float bodyScale     = std::clamp(settings->bodyScale, 0.5f, 3.0f);
        const float titleScale    = std::clamp(settings->titleScale, 0.5f, 3.0f);
        const float effectiveBodyScale  = bodyScale * fontScale;
        const float effectiveTitleScale = titleScale * fontScale;

        if (settings->localLegendPosX >= 0 && settings->localLegendPosY >= 0) {
            ImGui::SetNextWindowPos(ImVec2(static_cast<float>(settings->localLegendPosX),
                                           static_cast<float>(settings->localLegendPosY)),
                                    ImGuiCond_FirstUseEver);
        } else {
            ImGui::SetNextWindowPos(a_anchor, ImGuiCond_FirstUseEver);
        }

        const bool collapsed = settings->localLegendCollapsed;
        const ImVec2 padding = collapsed ? ImVec2(UIScale::Px(14.0f), UIScale::Px(12.0f))
                                         : ImVec2(UIScale::Px(26.0f), UIScale::Px(26.0f));

        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border,   ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImVec4(settings->bodyColorR / 255.0f, settings->bodyColorG / 255.0f,
                                     settings->bodyColorB / 255.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(UIScale::Px(8.0f),  UIScale::Px(2.0f)));

        if (ImGui::Begin("Local Map Legend", nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * effectiveBodyScale);

            const ImVec2 wPos  = ImGui::GetWindowPos();
            const ImVec2 wSize = ImGui::GetWindowSize();
            const int  controllerAction = g_pendingAction.exchange(kNoAction);
            HitAreas   hitAreas;

            const PanelStyle::Look look = PanelStyle::Current();
            if (wSize.x > 1.0f && wSize.y > 1.0f) {
                const ImVec2 wMax(wPos.x + wSize.x, wPos.y + wSize.y);
                PanelStyle::DrawBackground(ImGui::GetWindowDrawList(), look, wPos, wMax, wPos, wMax,
                                           collapsed ? 0.0f : 1.0f, 1.0f, geometryScale);
            }

            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImFont* defaultFont = ImGui::GetFont();
            const float baseFS = defaultFont ? defaultFont->LegacySize : ImGui::GetFontSize();
            const float logicalBodyFS = baseFS * bodyScale;
            const float fs = ImGui::GetFontSize();

            std::string title = LocalizationManager::Get("LocalMapLegend.Title");
            const bool spacedTitle = FontManager::GetSingleton()->HeadingUsesSpacedCaps();
            if (spacedTitle) title = ToHeadingCaps(title);
            ImFont* titleFont = FontManager::GetSingleton()->GetHeadingFont();
            const float titleBaseFS = titleFont ? titleFont->LegacySize : baseFS;
            ImGui::PushFont(titleFont, titleBaseFS * effectiveTitleScale);
            const float titleFs = ImGui::GetFontSize();
            const float titleTrack = spacedTitle ? std::floor(titleFs * 0.15f) : 0.0f;
            const float titleW = MapDraw::DrawTrackedText(nullptr, ImGui::GetFont(), titleFs, ImVec2(), titleTrack, 0, title);
            ImGui::PopFont();

            const float btnSz = std::floor(logicalBodyFS * 1.35f * geometryScale);
            const float iconScale = static_cast<float>(std::clamp(settings->legendIconSizePct, 50, 400)) / 100.0f;
            const float iconSz = std::floor(logicalBodyFS * 1.15f * geometryScale * iconScale) + std::round(UIScale::Px(2.0f));
            const float gap = UIScale::Px(8.0f);
            const float rowPadY = UIScale::Px(1.0f);
            const float rowH = (std::max)(fs, iconSz) + rowPadY * 2.0f;
            const float hoverPadX = UIScale::Px(5.0f);
            const float itemGapX = UIScale::Px(14.0f);
            const float lineGapY = UIScale::Px(2.0f);
            const float discRingW = (std::max)(2.0f, std::floor(iconSz * 0.5f * 0.08f) + 1.0f);
            const ImU32 legendDisc = IM_COL32(settings->legendDiscR, settings->legendDiscG, settings->legendDiscB, settings->legendDiscA);
            const ImU32 legendRing = IM_COL32(settings->legendRingR, settings->legendRingG, settings->legendRingB, settings->legendRingA);
            const bool discRows = settings->legendIconDiscs;
            const MapDraw::IconEffects iconEffects = MapDraw::LegendIconEffects();
            const float headingFs = fs * kHeadingTextFrac;
            const float headingH = headingFs + UIScale::Px(2.0f);
            const float headingGapY = UIScale::Px(4.0f);

            constexpr std::size_t kRowCount = static_cast<std::size_t>(Row::kCount);
            const float headerW = titleW + gap + btnSz;
            const float expandedW = (std::max)(fs * kExpandedWidthEm, iconSz + gap + fs * kMinLabelWidthEm);
            const float rowW = std::floor(collapsed ? headerW : (std::max)(expandedW, headerW));
            const float maxLabelW = rowW - iconSz - gap;

            {
                const ImVec2 hMin = ImGui::GetCursorScreenPos();
                const float hH = (std::max)(btnSz, titleFs);

                const bool gilded = !collapsed && look.background == Settings::PanelBg::Gilded;
                ID3D11ShaderResourceView* ruleSrv = collapsed || gilded ? nullptr : TextureManager::GetIconByName("legend_rule");
                const float ruleGap = UIScale::Px(4.0f);
                const float ruleH = gilded ? UIScale::Px(3.0f) : std::floor(rowW * 70.0f / 716.0f);
                const float ruleSpace = ruleSrv || gilded ? ruleGap + ruleH : (collapsed ? 0.0f : UIScale::Px(2.0f));

                const float hdrPad = UIScale::Px(4.0f);
                const ImVec2 hdrMin(hMin.x - hdrPad, hMin.y - hdrPad);
                const ImVec2 hdrMax(hMin.x + rowW + hdrPad, hMin.y + hH + hdrPad);
                hitAreas.header = ImVec4(hdrMin.x, hdrMin.y, hdrMax.x, hdrMax.y);
                const bool headerHover = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(hdrMin, hdrMax, false);
                if (headerHover) MapDraw::MarkCursorHot();

                bool headerClicked = false;
                if (headerHover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    g_headerPressed = true;
                    g_headerPressPos = ImGui::GetIO().MousePos;
                }
                if (g_headerPressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    const ImVec2 now = ImGui::GetIO().MousePos;
                    const float dx = now.x - g_headerPressPos.x;
                    const float dy = now.y - g_headerPressPos.y;
                    headerClicked = dx * dx + dy * dy <= kClickSlopPx * kClickSlopPx;
                    g_headerPressed = false;
                }
                if (headerClicked || controllerAction == kHeaderAction) {
                    settings->localLegendCollapsed = !settings->localLegendCollapsed;
                    settings->SaveLocalMapLegend();
                }

                if (headerHover) {
                    MapDraw::DrawSoftStrip(dl, hdrMin, hdrMax, settings->HighlightCol());
                }

                const float collapsedShiftX = collapsed ? std::round(btnSz * 0.08f) : 0.0f;
                const float btnX = hMin.x + rowW - btnSz + collapsedShiftX;
                const float btnY = hMin.y + (hH - btnSz) * 0.5f;
                PanelStyle::DrawChevron(dl, ImVec2(btnX + btnSz * 0.5f, btnY + btnSz * 0.5f), btnSz,
                                           collapsed ? 0.0f : IM_PI,
                                        headerHover ? settings->PanelBodyColHover() : settings->PanelTitleCol(), geometryScale);
                if (settings->listPanelKey > 0 && (headerHover || !collapsed)) {
                    const std::string bind = InputHandler::FormatHotkeyWithModifier(
                        settings->listPanelKey, settings->listPanelModifier);
                    MapDraw::DrawKeyPlate(dl, defaultFont, std::floor(fs * 0.7f),
                                          ImVec2(btnX + btnSz * 0.5f, btnY + btnSz * 0.5f), btnSz * 0.5f, UIScale::Px(2.0f),
                                          bind.c_str(), MapDraw::WithAlpha(settings->PanelTitleCol(), 0.55f), settings->PanelBodyCol());
                }

                ImGui::PushFont(titleFont, titleBaseFS * effectiveTitleScale);
                const float maxTitleX = btnX - UIScale::Px(6.0f) - titleW;
                const float titleX = gilded ? hMin.x : (std::max)(hMin.x + collapsedShiftX, (std::min)(hMin.x + (rowW - titleW) * 0.5f, maxTitleX));
                const float capsDropY = collapsed && spacedTitle ? std::round(titleFs * 0.06f) : 0.0f;
                MapDraw::DrawTrackedText(dl, ImGui::GetFont(), titleFs, ImVec2(titleX, hMin.y + (hH - titleFs) * 0.5f + capsDropY),
                                         titleTrack, settings->PanelTitleCol(), title);
                ImGui::PopFont();

                if (gilded) {
                    PanelStyle::DrawHeadingRule(dl, look, hMin.x, hMin.x + rowW, hMin.y + hH + ruleGap + ruleH * 0.5f, 1.0f, geometryScale);
                } else if (ruleSrv) {
                    const float ruleY = std::floor(hMin.y + hH + ruleGap);
                    dl->AddImage(reinterpret_cast<ImTextureID>(ruleSrv), ImVec2(hMin.x, ruleY),
                                 ImVec2(hMin.x + rowW, ruleY + ruleH), ImVec2(0, 0), ImVec2(1, 1), settings->PanelTitleCol());
                }

                ImGui::SetCursorScreenPos(ImVec2(hMin.x, hMin.y + hH));
                ImGui::Dummy(ImVec2(rowW, ruleSpace));
            }

            if (!collapsed) {
                ImGui::Spacing();

                ImGuiRenderer::BeginSmallIconSampler(dl);
                const ImVec2 flowStart = ImGui::GetCursorScreenPos();
                ImVec2 pen = flowStart;
                float lineH = 0.0f;
                for (std::size_t i = 0; i < kRowCount; ++i) {
                    const RowDef& def = kRows[i];

                    if (def.headingKey) {
                        if (i > 0) pen.y += lineH + lineGapY + headingGapY;
                        const ImVec2 headMin(flowStart.x, pen.y);
                        ImGui::SetCursorScreenPos(headMin);
                        ImGui::Dummy(ImVec2(rowW, headingH));
                        DrawGroupHeading(dl, titleFont ? titleFont : defaultFont, headingFs, headMin, rowW, spacedTitle,
                                         settings->PanelTitleCol(), LocalizationManager::Get(def.headingKey));
                        pen = ImVec2(flowStart.x, headMin.y + headingH + lineGapY);
                        lineH = 0.0f;
                    }

                    const std::string label = LocalizationManager::Get(def.labelKey);
                    ImVec2 labelSize = ImGui::CalcTextSize(label.c_str());
                    float labelWrapW = 0.0f;
                    if (labelSize.x > maxLabelW) {
                        labelWrapW = maxLabelW;
                        labelSize = ImGui::CalcTextSize(label.c_str(), nullptr, false, labelWrapW);
                    }
                    const float itemW = (std::min)(std::ceil(iconSz + gap + labelSize.x), rowW);
                    const float itemH = rowH + (std::max)(0.0f, labelSize.y - fs);

                    if (pen.x > flowStart.x && pen.x + itemW > flowStart.x + rowW) {
                        pen.x = flowStart.x;
                        pen.y += lineH + lineGapY;
                        lineH = 0.0f;
                    }

                    const bool on = settings->*def.shown;
                    const ImVec2 itemMin = pen;
                    const ImVec2 itemMax(itemMin.x + itemW, itemMin.y + itemH);
                    pen.x += itemW + itemGapX;
                    lineH = (std::max)(lineH, itemH);

                    hitAreas.rows.emplace_back(itemMin.x, itemMin.y, itemMax.x, itemMax.y);

                    ImGui::PushID(static_cast<int>(i));
                    ImGui::SetCursorScreenPos(itemMin);
                    const bool clicked = ImGui::InvisibleButton("##item", ImVec2(itemW, itemH));
                    const bool hovered = ImGui::IsItemHovered();
                    ImGui::PopID();
                    if (clicked || controllerAction == static_cast<int>(i)) {
                        settings->*def.shown = !on;
                        settings->SaveLocalMapLegend();
                        LocalMapRenderer::RequestRescan();
                    }

                    const float dim = on ? 1.0f : kHiddenDim;
                    const ImU32 iconTint = MapDraw::WithAlpha(MapDraw::PanelIconTint(), dim);
                    const ImU32 textCol = on ? (hovered ? settings->PanelBodyColHover() : settings->PanelBodyCol())
                                             : MapTheme::kMutedText;

                    if (hovered) {
                        MapDraw::DrawSoftStrip(dl, ImVec2(itemMin.x - hoverPadX, itemMin.y),
                                               ImVec2(itemMax.x + hoverPadX, itemMax.y), settings->HighlightCol());
                    }

                    const ImVec2 iconCenter(std::floor(itemMin.x + iconSz * 0.5f), std::floor(itemMin.y + rowH * 0.5f));
                    ID3D11ShaderResourceView* srv = def.iconName ? TextureManager::GetIconByName(def.iconName) : nullptr;
                    if (discRows) {
                        MapDraw::DrawIconDisc(dl, iconCenter, iconSz * 0.5f, srv, iconTint,
                                              MapDraw::WithAlpha(legendRing, dim), 0, nullptr, 0.0f, kDiscIconFrac,
                                              MapDraw::WithAlpha(legendDisc, dim), discRingW, iconEffects);
                    } else if (srv) {
                        const auto iconRect = MapDraw::SnapIconRect(itemMin.x + iconSz * 0.5f, itemMin.y + rowH * 0.5f, iconSz);
                        MapDraw::DrawIconWithEffects(dl, srv, iconRect.min, iconRect.max, iconTint, iconEffects);
                    }
                    if (!def.iconName) {
                        MapDraw::DrawDotFx(dl, iconCenter, iconSz * kActorDotFrac, MapDraw::WithAlpha(def.dotColor, dim));
                    }

                    if (a_counts[i] > 0) {
                        const std::string count = a_counts[i] > kMaxShownCount
                            ? std::to_string(kMaxShownCount) + "+" : std::to_string(a_counts[i]);
                        MapDraw::DrawKeyPlate(dl, defaultFont, std::floor(fs * kCountTextFrac), iconCenter, iconSz * 0.5f,
                                              UIScale::Px(1.0f), count.c_str(),
                                              MapDraw::WithAlpha(settings->PanelTitleCol(), 0.55f * dim),
                                              on ? settings->PanelTitleCol() : MapTheme::kMutedText,
                                              UIScale::Px(1.0f));
                    }

                    MapDraw::DrawTextShadowed(dl, ImGui::GetFont(), fs,
                                              ImVec2(itemMin.x + iconSz + gap, itemMin.y + (rowH - fs) * 0.5f),
                                              textCol, label.c_str(), nullptr, labelWrapW);
                }
                ImGui::SetCursorScreenPos(flowStart);
                ImGui::Dummy(ImVec2(rowW, pen.y + lineH - flowStart.y));
                ImGuiRenderer::EndSmallIconSampler(dl);
            }

            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                g_windowPressed = true;
                g_windowPressPos = wPos;
            }
            if (g_windowPressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                g_windowPressed = false;
                if (wPos.x != g_windowPressPos.x || wPos.y != g_windowPressPos.y) StoreWindowPosition(wPos);
            }

            g_mouseOver = ImGui::IsMouseHoveringRect(wPos, ImVec2(wPos.x + wSize.x, wPos.y + wSize.y), false);
            hitAreas.visible = true;
            hitAreas.window  = ImVec4(wPos.x, wPos.y, wPos.x + wSize.x, wPos.y + wSize.y);
            PublishHitAreas(std::move(hitAreas));
            ImGui::PopFont();
        } else {
            g_mouseOver = false;
            PublishHitAreas({});
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(3);
    }
}
