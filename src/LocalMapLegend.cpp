#include "LocalMapLegend.h"
#include "FontManager.h"
#include "InputHandler.h"
#include "ImGui/Renderer.h"
#include "LocalizationManager.h"
#include "LocalMapRenderer.h"
#include "MapDrawHelpers.h"
#include "MapTheme.h"
#include "Settings.h"
#include "TextureManager.h"
#include "UIScale.h"

#include <algorithm>
#include <cmath>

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
    constexpr float kExpandedWidthEm = 12.0f;

    bool g_mouseOver = false;

    bool  g_headerPressed = false;
    ImVec2 g_headerPressPos{};

    bool  g_windowPressed = false;
    ImVec2 g_windowPressPos{};

    void DrawFadingUnderline(ImDrawList* a_dl, float a_left, float a_right, float a_y, std::uint8_t a_alpha) {
        if (a_right <= a_left) return;
        const float fadeW = (std::min)(UIScale::Px(18.0f), (a_right - a_left) * 0.25f);
        const float bottom = a_y + UIScale::Px(1.0f);
        const ImU32 lineColor = IM_COL32(130, 130, 130, a_alpha);
        const ImU32 lineClear = IM_COL32(130, 130, 130, 0);
        a_dl->AddRectFilledMultiColor(ImVec2(a_left, a_y), ImVec2(a_left + fadeW, bottom),
                                      lineClear, lineColor, lineColor, lineClear);
        a_dl->AddRectFilled(ImVec2(a_left + fadeW, a_y), ImVec2(a_right - fadeW, bottom), lineColor);
        a_dl->AddRectFilledMultiColor(ImVec2(a_right - fadeW, a_y), ImVec2(a_right, bottom),
                                      lineColor, lineClear, lineClear, lineColor);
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

    void Draw(const Counts& a_counts, ImVec2 a_anchor) {
        auto* settings = Settings::GetSingleton();

        if (!settings->localLegendShown) {
            g_mouseOver = false;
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

        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border,   ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImVec4(settings->bodyColorR / 255.0f, settings->bodyColorG / 255.0f,
                                     settings->bodyColorB / 255.0f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UIScale::Px(14.0f), UIScale::Px(12.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(UIScale::Px(8.0f),  UIScale::Px(2.0f)));

        if (ImGui::Begin("Local Map Legend", nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::SetWindowFontScale(effectiveBodyScale);

            const ImVec2 wPos  = ImGui::GetWindowPos();
            const ImVec2 wSize = ImGui::GetWindowSize();
            const bool collapsed = settings->localLegendCollapsed;

            using LegendBg = Settings::LegendBg;
            const auto bgMode = static_cast<LegendBg>(settings->legendBgMode);
            const bool ownColors = bgMode == LegendBg::OwnColor;
            const ImU32 cardBg = ownColors ? IM_COL32(settings->legendBgR, settings->legendBgG,
                                                      settings->legendBgB, settings->legendBgA)
                                           : settings->BgCol();
            const ImU32 cardBorder = ownColors ? IM_COL32(settings->legendBorderR, settings->legendBorderG,
                                                          settings->legendBorderB, settings->legendBorderA)
                                               : settings->BorderCol();
            if (bgMode != LegendBg::None && wSize.x > 1.0f && wSize.y > 1.0f) {
                ImDrawList* cardDl = ImGui::GetWindowDrawList();
                cardDl->PushClipRectFullScreen();
                MapDraw::DrawPanelCard(cardDl, wPos, ImVec2(wPos.x + wSize.x, wPos.y + wSize.y),
                                       cardBg, cardBorder, 1.0f, geometryScale);
                cardDl->PopClipRect();
            }

            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImFont* defaultFont = ImGui::GetFont();
            const float baseFS = defaultFont ? defaultFont->FontSize : ImGui::GetFontSize();
            const float logicalBodyFS = baseFS * bodyScale;
            const float fs = ImGui::GetFontSize();

            const std::string title = LocalizationManager::Get("LocalMapLegend.Title");
            ImFont* titleFont = FontManager::GetSingleton()->GetHeadingFont();
            if (titleFont) ImGui::PushFont(titleFont);
            ImGui::SetWindowFontScale(effectiveTitleScale);
            const float titleFs = ImGui::GetFontSize();
            const float titleW = ImGui::CalcTextSize(title.c_str()).x;
            if (titleFont) ImGui::PopFont();
            ImGui::SetWindowFontScale(effectiveBodyScale);

            const float btnSz = std::floor(logicalBodyFS * 1.35f * geometryScale);
            const float iconScale = static_cast<float>(std::clamp(settings->legendIconSizePct, 50, 400)) / 100.0f;
            const float iconSz = std::floor(logicalBodyFS * 1.15f * geometryScale * iconScale) + std::round(UIScale::Px(2.0f));
            const float gap = UIScale::Px(8.0f);
            const float rowPadY = UIScale::Px(1.0f);
            const float rowH = (std::max)(fs, iconSz) + rowPadY * 2.0f;
            const float hoverPadX = UIScale::Px(4.0f);
            const float hoverRounding = UIScale::Px(3.0f);
            const float discRingW = (std::max)(2.0f, std::floor(iconSz * 0.5f * 0.08f) + 1.0f);
            const ImU32 legendDisc = IM_COL32(settings->legendDiscR, settings->legendDiscG, settings->legendDiscB, settings->legendDiscA);
            const ImU32 legendRing = IM_COL32(settings->legendRingR, settings->legendRingG, settings->legendRingB, settings->legendRingA);
            const bool discRows = settings->legendIconDiscs;
            const float headingFs = fs * kHeadingTextFrac;
            const float headingH = headingFs + UIScale::Px(2.0f);
            const float headingGapY = UIScale::Px(2.0f);

            constexpr std::size_t kRowCount = static_cast<std::size_t>(Row::kCount);
            std::array<std::string, kRowCount> labels;
            float maxLabelW = 0.0f;
            for (std::size_t i = 0; i < kRowCount; ++i) {
                labels[i] = LocalizationManager::Get(kRows[i].labelKey);
                if (a_counts[i] > 0) labels[i] += " (" + std::to_string(a_counts[i]) + ")";
                maxLabelW = (std::max)(maxLabelW, ImGui::CalcTextSize(labels[i].c_str()).x);
            }
            const float headerW = titleW + gap + btnSz;
            const float expandedW = iconSz + gap + maxLabelW;
            const float fixedW = fs * kExpandedWidthEm;
            const float rowW = collapsed ? headerW : (std::max)({ fixedW, headerW, expandedW });

            {
                const ImVec2 hMin = ImGui::GetCursorScreenPos();
                const float hH = (std::max)(btnSz, titleFs);

                if (bgMode == LegendBg::None) {
                    const float bandBottom = hMin.y + hH + UIScale::Px(8.0f);
                    MapDraw::DrawPanelCard(dl, wPos, ImVec2(wPos.x + wSize.x, bandBottom),
                                           settings->BgCol(), settings->BorderCol(), 1.0f, geometryScale);
                }

                const float hdrPad = UIScale::Px(4.0f);
                const ImVec2 hdrMin(hMin.x - hdrPad, hMin.y - hdrPad);
                const ImVec2 hdrMax(hMin.x + rowW + hdrPad, hMin.y + hH + hdrPad);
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
                if (headerClicked) {
                    settings->localLegendCollapsed = !settings->localLegendCollapsed;
                    settings->SaveLocalMapLegend();
                }

                if (headerHover) {
                    MapDraw::DrawSoftStrip(dl, hdrMin, hdrMax, settings->HighlightCol());
                }

                const float btnX = hMin.x + rowW - btnSz;
                const float btnY = hMin.y + (hH - btnSz) * 0.5f;
                MapDraw::DrawChevronHandle(dl, ImVec2(btnX + btnSz * 0.5f, btnY + btnSz * 0.5f), btnSz,
                                           collapsed ? 0.0f : IM_PI,
                                           headerHover ? settings->BodyColHover() : settings->TitleCol());
                if (settings->listPanelKey > 0) {
                    const std::string bind = InputHandler::FormatHotkeyWithModifier(
                        settings->listPanelKey, settings->listPanelModifier);
                    MapDraw::DrawKeyPlate(dl, defaultFont, std::floor(fs * 0.7f),
                                          ImVec2(btnX + btnSz * 0.5f, btnY + btnSz * 0.5f), btnSz * 0.5f, UIScale::Px(2.0f),
                                          bind.c_str(), MapDraw::WithAlpha(settings->TitleCol(), 0.55f), settings->BodyCol());
                }

                if (titleFont) ImGui::PushFont(titleFont);
                ImGui::SetWindowFontScale(effectiveTitleScale);
                MapDraw::DrawTextShadowed(dl, ImGui::GetFont(), titleFs,
                                          ImVec2(hMin.x, hMin.y + (hH - titleFs) * 0.5f),
                                          settings->TitleCol(), title.c_str());
                if (titleFont) ImGui::PopFont();
                ImGui::SetWindowFontScale(effectiveBodyScale);

                ImGui::SetCursorScreenPos(ImVec2(hMin.x, hMin.y + hH));
                ImGui::Dummy(ImVec2(rowW, UIScale::Px(2.0f)));
            }

            if (!collapsed) {
                ImGui::Separator();
                const ImVec2 sepMin = ImGui::GetItemRectMin();
                const ImVec2 sepMax = ImGui::GetItemRectMax();
                DrawFadingUnderline(dl, sepMin.x, sepMin.x + rowW, (sepMin.y + sepMax.y) * 0.5f, 110);
                ImGui::Spacing();

                ImGuiRenderer::BeginSmallIconSampler(dl);
                for (std::size_t i = 0; i < kRowCount; ++i) {
                    const RowDef& def = kRows[i];

                    if (def.headingKey) {
                        if (i > 0) ImGui::Dummy(ImVec2(rowW, headingGapY));
                        const ImVec2 headMin = ImGui::GetCursorScreenPos();
                        ImGui::Dummy(ImVec2(rowW, headingH));
                        MapDraw::DrawTextShadowed(dl, ImGui::GetFont(), headingFs, headMin,
                                                  MapTheme::kMutedText,
                                                  LocalizationManager::Get(def.headingKey).c_str());
                        DrawFadingUnderline(dl, headMin.x, headMin.x + rowW, headMin.y + headingH - UIScale::Px(1.0f), 90);
                    }

                    const bool on = settings->*def.shown;
                    const ImVec2 rowMin = ImGui::GetCursorScreenPos();

                    ImGui::PushID(static_cast<int>(i));
                    const bool clicked = ImGui::InvisibleButton("##row", ImVec2(rowW, rowH));
                    const bool hovered = ImGui::IsItemHovered();
                    ImGui::PopID();
                    if (clicked) {
                        settings->*def.shown = !on;
                        settings->SaveLocalMapLegend();
                        LocalMapRenderer::RequestRescan();
                    }

                    const float dim = on ? 1.0f : kHiddenDim;
                    const ImU32 iconTint = IM_COL32(255, 255, 255, static_cast<int>(255 * dim));
                    const ImU32 textCol = on ? (hovered ? settings->LegendTextColHover() : settings->LegendTextCol())
                                             : MapTheme::kMutedText;

                    if (hovered) {
                        dl->AddRectFilled(ImVec2(rowMin.x - hoverPadX, rowMin.y),
                                          ImVec2(rowMin.x + rowW + hoverPadX, rowMin.y + rowH),
                                          settings->HighlightCol(), hoverRounding);
                    }

                    const ImVec2 iconCenter(std::floor(rowMin.x + iconSz * 0.5f), std::floor(rowMin.y + rowH * 0.5f));
                    ID3D11ShaderResourceView* srv = def.iconName ? TextureManager::GetIconByName(def.iconName) : nullptr;
                    if (discRows) {
                        MapDraw::DrawIconDisc(dl, iconCenter, iconSz * 0.5f, srv, iconTint,
                                              MapDraw::WithAlpha(legendRing, dim), 0, nullptr, 0.0f, kDiscIconFrac,
                                              MapDraw::WithAlpha(legendDisc, dim), discRingW);
                    } else if (srv) {
                        const auto iconRect = MapDraw::SnapIconRect(rowMin.x + iconSz * 0.5f, rowMin.y + rowH * 0.5f, iconSz);
                        MapDraw::DrawIconFx(dl, srv, iconRect.min, iconRect.max, iconTint);
                    }
                    if (!def.iconName) {
                        MapDraw::DrawDotFx(dl, iconCenter, iconSz * kActorDotFrac, MapDraw::WithAlpha(def.dotColor, dim));
                    }

                    MapDraw::DrawTextShadowed(dl, ImGui::GetFont(), fs,
                                              ImVec2(rowMin.x + iconSz + gap, rowMin.y + (rowH - fs) * 0.5f),
                                              textCol, labels[i].c_str());
                }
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
            ImGui::SetWindowFontScale(1.0f);
        } else {
            g_mouseOver = false;
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(4);
    }
}
