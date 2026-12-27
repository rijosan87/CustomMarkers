#pragma once

#include "CardSurface.h"
#include "LocalizationManager.h"
#include "MapDrawHelpers.h"
#include "Settings.h"
#include "TextureManager.h"

#include <imgui.h>
#include <string>

namespace PinCard {

    inline std::string PinSubtitle() {
        return Settings::GetSingleton()->HoverMinimalAtPin() ? std::string{} : LocalizationManager::Get("Labels.CustomMarker");
    }

    inline void Draw(ImDrawList* a_dl, const MapDraw::InfoPanelLayout& a_layout, const std::string& a_name, const std::string& a_subtitle,
                     ImFont* a_titleFont, float a_titleScale, float a_bodyScale, float a_geometryScale) {
        const auto* set     = Settings::GetSingleton();
        const bool  minimal = set->HoverMinimalAtPin();
        const ImVec2 min = a_layout.panel.mn;
        const ImVec2 max = a_layout.panel.mx;
        const float  fs  = ImGui::GetFontSize();
        const float  textX = min.x + a_layout.padX;

        const ImU32 minimalText = IM_COL32(set->minimalTextR, set->minimalTextG, set->minimalTextB, set->minimalTextA);
        const ImU32 titleCol = minimal ? minimalText : set->CardTitleCol();
        const ImU32 bodyCol  = minimal ? minimalText : set->CardBodyCol();

        if (minimal) {
            MapDraw::DrawPanelCard(a_dl, min, max,
                                   IM_COL32(set->minimalBgR, set->minimalBgG, set->minimalBgB, set->minimalBgA),
                                   IM_COL32(set->minimalBorderR, set->minimalBorderG, set->minimalBorderB, set->minimalBorderA),
                                   1.0f, a_geometryScale);
        } else {
            CardSurface::CardPaint paint;
            paint.background = set->CardBgCol();
            paint.border     = set->CardBorderCol();
            paint.light      = titleCol;
            paint.grain      = reinterpret_cast<ImTextureID>(TextureManager::GetIconByName("card_grain"));
            paint.shadow     = set->bgShadow;
            CardSurface::DrawCard(a_dl, CardSurface::MakeCardShape(min, max, a_geometryScale), paint);
        }

        MapDraw::DrawTextShadowed(a_dl, a_titleFont, fs * a_titleScale, ImVec2(textX, min.y + a_layout.padY),
                                  titleCol, a_name.c_str(), nullptr, a_layout.noteWrapW);
        if (a_subtitle.empty()) return;

        if (!minimal) {
            const float ruleY = min.y + a_layout.padY + a_layout.nameH + a_layout.subGap * 0.5f;
            CardSurface::DrawBrushRule(a_dl, textX, max.x - a_layout.padX, ruleY, set->CardBorderCol(), a_geometryScale);
        }
        const ImVec2 subPos(textX, min.y + a_layout.padY + a_layout.nameH + a_layout.subGap);
        const ImU32  subCol = MapDraw::FadeAlpha(bodyCol, MapDraw::kLabelAlpha);
        if (minimal) MapDraw::DrawTextShadowed(a_dl, ImGui::GetFont(), fs * a_bodyScale * 0.85f, subPos, subCol, a_subtitle.c_str());
        else a_dl->AddText(ImGui::GetFont(), fs * a_bodyScale * 0.85f, subPos, subCol, a_subtitle.c_str());
    }
}
