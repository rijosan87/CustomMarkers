#pragma once

#include "BackgroundManager.h"
#include "CardSurface.h"
#include "MapDrawHelpers.h"
#include "MapTheme.h"
#include "Settings.h"
#include "TextureManager.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace PanelStyle {

    struct Look {
        Settings::PanelBg         background;
        Settings::CollapsedStyle  collapsed;
        ImU32                     fill;
        ImU32                     border;
        ID3D11ShaderResourceView* image;
    };

    inline Look Current() {
        const auto* settings = Settings::GetSingleton();
        Look look{};
        look.background = static_cast<Settings::PanelBg>(settings->panelBgMode);
        look.collapsed  = static_cast<Settings::CollapsedStyle>(settings->panelCollapsedStyle);
        const bool ownColors = settings->PanelOwnColors();
        look.fill   = ownColors ? IM_COL32(settings->panelBgR, settings->panelBgG, settings->panelBgB, settings->panelBgA)
                                : settings->BgCol();
        look.border = ownColors ? IM_COL32(settings->panelBorderR, settings->panelBorderG, settings->panelBorderB, settings->panelBorderA)
                                : settings->BorderCol();
        if (look.background == Settings::PanelBg::Gilded) look.border = settings->PanelGoldCol();
        if (look.background == Settings::PanelBg::Image) {
            look.image = BackgroundManager::GetBackground(BackgroundManager::Type::ListPanel, settings->panelBgIndex);
            if (!look.image) look.background = Settings::PanelBg::Color;
        }
        return look;
    }

    inline void DrawGildedSurface(ImDrawList* a_dl, const Look& a_look, CardSurface::Outline a_outline, ImVec2 a_min, ImVec2 a_max, float a_alpha, float a_scale) {
        const auto* settings = Settings::GetSingleton();
        CardSurface::CardPaint paint;
        paint.background = MapDraw::WithAlpha(a_look.fill, a_alpha);
        paint.border     = MapDraw::WithAlpha(a_look.border, a_alpha);
        paint.light      = settings->PanelTitleCol();
        paint.grain      = reinterpret_cast<ImTextureID>(TextureManager::GetIconByName("card_grain"));
        paint.shadow     = settings->bgShadow;
        CardSurface::DrawCachedCard(a_dl, a_outline, a_min, a_max, a_scale, paint);
    }

    inline void DrawOpenCard(ImDrawList* a_dl, const Look& a_look, ImVec2 a_min, ImVec2 a_max, float a_alpha, float a_scale) {
        if (a_alpha <= 0.0f) return;
        if (a_look.background == Settings::PanelBg::Gilded) DrawGildedSurface(a_dl, a_look, CardSurface::Outline::Card, a_min, a_max, a_alpha, a_scale);
        else MapDraw::DrawPanelCard(a_dl, a_min, a_max, a_look.fill, a_look.border, a_alpha, a_scale);
    }

    inline void DrawHeadingRule(ImDrawList* a_dl, const Look& a_look, float a_left, float a_right, float a_y, float a_alpha, float a_scale) {
        CardSurface::DrawBrushRule(a_dl, a_left, a_right, a_y, MapDraw::WithAlpha(a_look.border, a_alpha), a_scale);
    }

    inline void DrawGem(ImDrawList* a_dl, ImVec2 a_center, float a_radius, ImU32 a_light, ImU32 a_dark, ImU32 a_rim, float a_alpha, float a_scale) {
        const auto Fill = [&](float a_size, ImU32 a_col) {
            a_dl->AddQuadFilled(ImVec2(a_center.x, a_center.y - a_size), ImVec2(a_center.x + a_size, a_center.y),
                                ImVec2(a_center.x, a_center.y + a_size), ImVec2(a_center.x - a_size, a_center.y), a_col);
        };
        Fill(a_radius, MapDraw::WithAlpha(MapTheme::kDiscFill, a_alpha));
        a_dl->AddQuad(ImVec2(a_center.x, a_center.y - a_radius), ImVec2(a_center.x + a_radius, a_center.y),
                      ImVec2(a_center.x, a_center.y + a_radius), ImVec2(a_center.x - a_radius, a_center.y),
                      MapDraw::WithAlpha(a_rim, a_alpha), (std::max)(1.0f, a_scale));
        const float stone    = a_radius * 0.8f;
        const int   firstVtx = a_dl->VtxBuffer.Size;
        Fill(stone, MapDraw::WithAlpha(IM_COL32_WHITE, a_alpha));
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(a_dl, firstVtx, a_dl->VtxBuffer.Size, ImVec2(a_center.x, a_center.y - stone),
                                                      ImVec2(a_center.x, a_center.y + stone), a_light, a_dark);
    }

    inline void DrawGoldGem(ImDrawList* a_dl, ImVec2 a_center, ImU32 a_gold, float a_alpha, float a_scale) {
        const ImU32 light = MapDraw::LerpColor(a_gold, IM_COL32_WHITE, 0.35f);
        const ImU32 dark  = MapDraw::LerpColor(a_gold, IM_COL32(48, 26, 8, 255), 0.75f);
        DrawGem(a_dl, a_center, 5.5f * a_scale, light, dark, a_gold, a_alpha, a_scale);
    }

    inline void DrawBannerPlate(ImDrawList* a_dl, ImVec2 a_min, ImVec2 a_max, ImU32 a_fill, float a_alpha, float a_scale) {
        const float width  = a_max.x - a_min.x;
        const float height = a_max.y - a_min.y;
        const bool  tall   = height >= width;
        const float point  = (std::min)((std::min)(width, height) * 0.35f, 14.0f * a_scale);
        const ImVec2 center((a_min.x + a_max.x) * 0.5f, (a_min.y + a_max.y) * 0.5f);

        const auto Plate = [&](ImVec2 (&a_out)[6], float a_inset, float a_dropY) {
            const float l = a_min.x + a_inset, r = a_max.x - a_inset;
            const float t = a_min.y + a_inset + a_dropY, b = a_max.y - a_inset + a_dropY;
            const float cy = center.y + a_dropY;
            if (tall) {
                a_out[0] = { center.x, t - point }; a_out[1] = { r, t }; a_out[2] = { r, b };
                a_out[3] = { center.x, b + point }; a_out[4] = { l, b }; a_out[5] = { l, t };
            } else {
                a_out[0] = { l, t };         a_out[1] = { r, t }; a_out[2] = { r + point, cy };
                a_out[3] = { r, b };         a_out[4] = { l, b }; a_out[5] = { l - point, cy };
            }
        };

        const ImU32 gold = Settings::GetSingleton()->PanelTitleCol();
        const float line = (std::max)(1.0f, 1.2f * a_scale);
        ImVec2 pts[6];
        Plate(pts, 0.0f, 3.0f * a_scale);
        a_dl->AddConvexPolyFilled(pts, 6, IM_COL32(0, 0, 0, static_cast<int>(80.0f * a_alpha)));
        Plate(pts, 0.0f, 0.0f);
        a_dl->AddConvexPolyFilled(pts, 6, MapDraw::WithAlpha(a_fill, a_alpha));
        for (int i = 0; i < 6; ++i) a_dl->AddLine(pts[i], pts[(i + 1) % 6], MapDraw::WithAlpha(gold, 0.75f * a_alpha), line);

        const ImVec2 tipA = tall ? pts[0] : pts[2];
        const ImVec2 tipB = tall ? pts[3] : pts[5];
        Plate(pts, 3.5f * a_scale, 0.0f);
        for (int i = 0; i < 6; ++i) a_dl->AddLine(pts[i], pts[(i + 1) % 6], MapDraw::WithAlpha(gold, 0.28f * a_alpha), 1.0f);

        DrawGoldGem(a_dl, tipA, gold, a_alpha, a_scale);
        DrawGoldGem(a_dl, tipB, gold, a_alpha, a_scale);
    }

    inline void DrawGildedBanner(ImDrawList* a_dl, const Look& a_look, ImVec2 a_min, ImVec2 a_max, float a_alpha, float a_scale) {
        DrawGildedSurface(a_dl, a_look, CardSurface::Outline::Banner, a_min, a_max, a_alpha, a_scale);
        const float width = a_max.x - a_min.x, height = a_max.y - a_min.y;
        const auto  corners = CardSurface::BannerCorners(a_min, a_max, a_scale);
        const bool  tall    = height >= width;
        DrawGoldGem(a_dl, tall ? corners[0] : corners[2], a_look.border, a_alpha, a_scale);
        DrawGoldGem(a_dl, tall ? corners[3] : corners[5], a_look.border, a_alpha, a_scale);
    }

    inline void DrawCollapsed(ImDrawList* a_dl, const Look& a_look, ImVec2 a_min, ImVec2 a_max, float a_alpha, float a_scale) {
        if (!a_dl || a_alpha <= 0.0f) return;
        a_dl->PushClipRectFullScreen();
        switch (a_look.collapsed) {
            case Settings::CollapsedStyle::Banner:
                if (a_look.background == Settings::PanelBg::Gilded) DrawGildedBanner(a_dl, a_look, a_min, a_max, a_alpha, a_scale);
                else DrawBannerPlate(a_dl, a_min, a_max, a_look.fill, a_alpha, a_scale);
                break;
            case Settings::CollapsedStyle::Default:
                DrawOpenCard(a_dl, a_look, a_min, a_max, a_alpha, a_scale);
                break;
        }
        a_dl->PopClipRect();
    }

    inline void DrawLabelPlate(ImDrawList* a_dl, const Look& a_look, ImVec2 a_min, ImVec2 a_max, float a_scale) {
        constexpr float kSolid = 1.0f;
        if (a_look.collapsed == Settings::CollapsedStyle::Banner) DrawCollapsed(a_dl, a_look, a_min, a_max, kSolid, a_scale);
        else DrawOpenCard(a_dl, a_look, a_min, a_max, kSolid, a_scale);
    }

    inline void DrawBackground(ImDrawList* a_dl, const Look& a_look, ImVec2 a_min, ImVec2 a_max,
                               ImVec2 a_collapsedMin, ImVec2 a_collapsedMax, float a_open, float a_alpha, float a_scale) {
        if (!a_dl || a_alpha <= 0.0f) return;
        const bool openIsCard = a_look.background == Settings::PanelBg::Color || a_look.background == Settings::PanelBg::Gilded;
        const bool sameCard   = openIsCard && a_look.collapsed == Settings::CollapsedStyle::Default;

        a_dl->PushClipRectFullScreen();
        if (openIsCard) {
            DrawOpenCard(a_dl, a_look, a_min, a_max, sameCard ? a_alpha : a_alpha * a_open, a_scale);
        }
        if (a_look.image && a_open > 0.0f) {
            a_dl->AddImageRounded(reinterpret_cast<ImTextureID>(a_look.image), a_min, a_max, ImVec2(0, 0), ImVec2(1, 1),
                                  IM_COL32(255, 255, 255, static_cast<int>(255.0f * a_open * a_alpha)), MapTheme::kPanelRounding);
        }
        a_dl->PopClipRect();
        if (!sameCard) DrawCollapsed(a_dl, a_look, a_collapsedMin, a_collapsedMax, (1.0f - a_open) * a_alpha, a_scale);
    }

    inline void DrawChevron(ImDrawList* a_dl, ImVec2 a_center, float a_size, float a_angle, ImU32 a_col, float a_scale) {
        const float off = (std::max)(1.0f, a_scale);
        MapDraw::DrawChevronHandle(a_dl, ImVec2(a_center.x + off, a_center.y + off), a_size, a_angle, IM_COL32(0, 0, 0, 190));
        MapDraw::DrawChevronHandle(a_dl, a_center, a_size, a_angle, a_col);
    }

    inline float DiscChevronSize(float a_bodyFontSize, float a_scale) { return std::floor(a_bodyFontSize * 1.35f * a_scale); }
    inline float DiscPad(float a_scale) { return 8.0f * a_scale; }
    inline float DiscGlyphSize(float a_chevron) { return std::floor(a_chevron * 0.8f); }

    inline void DrawListGlyph(ImDrawList* a_dl, ImVec2 a_center, float a_size, ImU32 a_col) {
        const float half   = a_size * 0.5f;
        const float line   = (std::max)(1.0f, std::floor(a_size * 0.11f));
        const float bullet = line * 1.4f;
        const auto Rows = [&](float a_off, ImU32 a_tint) {
            for (int i = -1; i <= 1; ++i) {
                const float y = std::floor(a_center.y + static_cast<float>(i) * a_size * 0.32f) + a_off;
                const float x = std::floor(a_center.x - half) + a_off;
                a_dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bullet, y + line), a_tint);
                a_dl->AddRectFilled(ImVec2(x + bullet * 2.2f, y), ImVec2(x + a_size, y + line), a_tint);
            }
        };
        Rows(1.0f, IM_COL32(0, 0, 0, 190));
        Rows(0.0f, a_col);
    }
}
