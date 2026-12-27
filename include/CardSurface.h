#pragma once

#include "MapDrawHelpers.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace CardSurface {

    using MapDraw::WithAlpha;

    constexpr float kPi = 3.14159265f;

    inline ImVec4 LerpColour(const ImVec4& a_from, const ImVec4& a_to, float a_t) {
        return { a_from.x + (a_to.x - a_from.x) * a_t, a_from.y + (a_to.y - a_from.y) * a_t,
                 a_from.z + (a_to.z - a_from.z) * a_t, a_from.w + (a_to.w - a_from.w) * a_t };
    }

    inline float Brightness(ImU32 a_col) {
        const ImVec4 col = ImGui::ColorConvertU32ToFloat4(a_col);
        return 0.2126f * col.x + 0.7152f * col.y + 0.0722f * col.z;
    }

    inline float Smooth(float a_t) {
        const float t = std::clamp(a_t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    inline float Random(int a_x, int a_y, unsigned int a_seed) {
        unsigned int h = static_cast<unsigned int>(a_x) * 374761393u + static_cast<unsigned int>(a_y) * 2246822519u + a_seed * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= h >> 16;
        return static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
    }

    inline float Wobble(float a_at, float a_period, unsigned int a_seed) {
        const float cell = std::floor(a_at / a_period);
        const float t    = Smooth(a_at / a_period - cell);
        const int   i    = static_cast<int>(cell);
        return Random(i, 0, a_seed) * (1.0f - t) + Random(i + 1, 0, a_seed) * t;
    }

    inline float Cloud(float a_x, float a_y, float a_period, unsigned int a_seed) {
        const float cellX = std::floor(a_x / a_period), cellY = std::floor(a_y / a_period);
        const float tx = Smooth(a_x / a_period - cellX), ty = Smooth(a_y / a_period - cellY);
        const int   x = static_cast<int>(cellX), y = static_cast<int>(cellY);
        const float top  = Random(x, y, a_seed) * (1.0f - tx) + Random(x + 1, y, a_seed) * tx;
        const float base = Random(x, y + 1, a_seed) * (1.0f - tx) + Random(x + 1, y + 1, a_seed) * tx;
        return top * (1.0f - ty) + base * ty;
    }

    struct Shape {
        ImVec2 min{}, max{};
        ImVec2 outlineMin{}, outlineMax{};
        float  scale = 1.0f;
        std::vector<ImVec2> points;
        std::vector<ImVec2> outward;
        std::vector<float>  along;
    };

    inline ImVec2 ClampInside(const Shape& a_shape, ImVec2 a_pos, float a_inset) {
        const float insetX = (std::min)(a_inset, (a_shape.max.x - a_shape.min.x) * 0.5f);
        const float insetY = (std::min)(a_inset, (a_shape.max.y - a_shape.min.y) * 0.5f);
        return { std::clamp(a_pos.x, a_shape.min.x + insetX, a_shape.max.x - insetX),
                 std::clamp(a_pos.y, a_shape.min.y + insetY, a_shape.max.y - insetY) };
    }

    inline float CoreInset(const Shape& a_shape) { return 14.0f * a_shape.scale; }

    inline Shape MakeShape(ImVec2 a_min, ImVec2 a_max, const std::vector<ImVec2>& a_corners, float a_scale, int a_stride) {
        constexpr float kCornerRoom = 20.0f;
        constexpr float kStep = 2.0f;
        Shape shape;
        shape.min        = a_min;
        shape.max        = a_max;
        shape.outlineMin = a_min;
        shape.outlineMax = a_max;
        shape.scale      = a_scale;
        for (const ImVec2& corner : a_corners) {
            shape.outlineMin = { (std::min)(shape.outlineMin.x, corner.x), (std::min)(shape.outlineMin.y, corner.y) };
            shape.outlineMax = { (std::max)(shape.outlineMax.x, corner.x), (std::max)(shape.outlineMax.y, corner.y) };
        }

        float travelled = 0.0f;
        for (std::size_t side = 0; side < a_corners.size(); ++side) {
            const ImVec2 from = a_corners[side], to = a_corners[(side + 1) % a_corners.size()];
            const float  length = std::hypot(to.x - from.x, to.y - from.y) / a_scale;
            const int    steps  = (std::max)(1, static_cast<int>(length / kStep));
            const float  stepLength = length / static_cast<float>(steps);
            const auto   NextStep   = [&](int a_step) {
                const bool nearStart = static_cast<float>(a_step) * stepLength < kCornerRoom;
                const bool nearEnd   = static_cast<float>(steps - a_step - a_stride) * stepLength < kCornerRoom;
                return a_step + (nearStart || nearEnd ? 1 : a_stride);
            };
            for (int step = 0; step < steps; step = NextStep(step)) {
                const float  share = static_cast<float>(step) / static_cast<float>(steps);
                const ImVec2 point(from.x + (to.x - from.x) * share, from.y + (to.y - from.y) * share);
                const ImVec2 core = ClampInside(shape, point, CoreInset(shape));
                const float  x = point.x - core.x, y = point.y - core.y;
                const float  distance = (std::max)(0.001f, std::hypot(x, y));
                shape.points.push_back(point);
                shape.outward.push_back({ x / distance, y / distance });
                shape.along.push_back(travelled + length * share);
            }
            travelled += length;
        }
        return shape;
    }

    inline Shape MakeCardShape(ImVec2 a_min, ImVec2 a_max, float a_scale, int a_stride = 1) {
        const float cut = 6.0f * a_scale;
        const float l = a_min.x, t = a_min.y, r = a_max.x, b = a_max.y;
        return MakeShape(a_min, a_max,
                         { { l + cut, t }, { r - cut, t }, { r, t + cut }, { r, b - cut },
                           { r - cut, b }, { l + cut, b }, { l, b - cut }, { l, t + cut } },
                         a_scale, a_stride);
    }

    inline std::vector<ImVec2> BannerCorners(ImVec2 a_min, ImVec2 a_max, float a_scale) {
        const float width = a_max.x - a_min.x, height = a_max.y - a_min.y;
        const float point = (std::min)((std::min)(width, height) * 0.35f, 14.0f * a_scale);
        const float l = a_min.x, t = a_min.y, r = a_max.x, b = a_max.y;
        const float x = (l + r) * 0.5f, y = (t + b) * 0.5f;
        if (height >= width) return { { x, t - point }, { r, t }, { r, b }, { x, b + point }, { l, b }, { l, t } };
        return { { l, t }, { r, t }, { r + point, y }, { r, b }, { l, b }, { l - point, y } };
    }

    inline const Shape& KeepShape(Shape& a_shape, ImVec2 a_min, ImVec2 a_max, const std::vector<ImVec2>& a_corners, float a_scale) {
        constexpr int kStride = 4;
        const bool same = !a_shape.points.empty() && a_shape.scale == a_scale && a_shape.min.x == a_min.x &&
                          a_shape.min.y == a_min.y && a_shape.max.x == a_max.x && a_shape.max.y == a_max.y;
        if (!same) a_shape = MakeShape(a_min, a_max, a_corners, a_scale, kStride);
        return a_shape;
    }

    enum class Outline { Card, Banner };

    inline const Shape& CachedPanelShape(Outline a_outline, ImVec2 a_min, ImVec2 a_max, float a_scale) {
        constexpr int kSlots  = 8;
        constexpr int kStride = 4;
        static Shape   slots[kSlots];
        static Outline outlines[kSlots];
        static int     oldest = 0;
        for (int i = 0; i < kSlots; ++i) {
            const Shape& slot = slots[i];
            if (!slot.points.empty() && outlines[i] == a_outline && slot.scale == a_scale && slot.min.x == a_min.x && slot.min.y == a_min.y &&
                slot.max.x == a_max.x && slot.max.y == a_max.y) return slot;
        }
        Shape& slot = slots[oldest];
        outlines[oldest] = a_outline;
        oldest = (oldest + 1) % kSlots;
        slot = a_outline == Outline::Banner
                   ? MakeShape(a_min, a_max, BannerCorners(a_min, a_max, a_scale), a_scale, kStride)
                   : MakeCardShape(a_min, a_max, a_scale, kStride);
        return slot;
    }

    struct Line {
        std::vector<ImVec2> points;
        std::vector<ImU32>  colours;

        void Resize(std::size_t a_count) {
            points.resize(a_count);
            colours.resize(a_count);
        }
    };

    template <class UvAt>
    inline void DrawBand(ImDrawList* a_dl, const Line& a_from, const Line& a_to, bool a_closed, const UvAt& a_uvAt) {
        const int count = static_cast<int>(a_from.points.size());
        const int quads = a_closed ? count : count - 1;
        if (quads < 1) return;
        a_dl->PrimReserve(quads * 6, count * 2);
        const unsigned int first = a_dl->_VtxCurrentIdx;
        for (int i = 0; i < count; ++i) {
            a_dl->PrimWriteVtx(a_from.points[i], a_uvAt(a_from.points[i]), a_from.colours[i]);
            a_dl->PrimWriteVtx(a_to.points[i], a_uvAt(a_to.points[i]), a_to.colours[i]);
        }
        for (int i = 0; i < quads; ++i) {
            const unsigned int here = first + static_cast<unsigned int>(i) * 2;
            const unsigned int next = first + static_cast<unsigned int>((i + 1) % count) * 2;
            for (const unsigned int index : { here, here + 1, next + 1, here, next + 1, next })
                a_dl->PrimWriteIdx(static_cast<ImDrawIdx>(index));
        }
    }

    inline void DrawPlainBand(ImDrawList* a_dl, const Line& a_from, const Line& a_to, bool a_closed) {
        const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
        DrawBand(a_dl, a_from, a_to, a_closed, [white](ImVec2) { return white; });
    }

    constexpr float kSoftEdge = 1.0f;

    template <class UvAt, class ColourAt>
    inline void FillShape(ImDrawList* a_dl, const Shape& a_shape, const UvAt& a_uvAt, const ColourAt& a_colourAt) {
        constexpr int kRows    = 32;
        constexpr int kColumns = 12;
        const std::size_t count = a_shape.points.size();
        const ImVec2 coreMin = ClampInside(a_shape, a_shape.min, CoreInset(a_shape));
        const ImVec2 coreMax = ClampInside(a_shape, a_shape.max, CoreInset(a_shape));

        const auto BuildRow = [&](int a_row, Line& a_line) {
            a_line.Resize(kColumns + 1);
            const float y = coreMin.y + (coreMax.y - coreMin.y) * static_cast<float>(a_row) / static_cast<float>(kRows);
            for (int column = 0; column <= kColumns; ++column) {
                const ImVec2 pos(coreMin.x + (coreMax.x - coreMin.x) * static_cast<float>(column) / static_cast<float>(kColumns), y);
                a_line.points[column]  = pos;
                a_line.colours[column] = a_colourAt(pos);
            }
        };
        const ImVec2 clipMin = a_dl->GetClipRectMin(), clipMax = a_dl->GetClipRectMax();
        const float  rowStep = (coreMax.y - coreMin.y) / static_cast<float>(kRows);
        Line upper, lower;
        int  builtRow = -1;
        for (int row = 0; row < kRows; ++row) {
            const float top = coreMin.y + rowStep * static_cast<float>(row);
            if (top > clipMax.y || top + rowStep < clipMin.y) continue;
            if (builtRow != row) BuildRow(row, upper);
            BuildRow(row + 1, lower);
            DrawBand(a_dl, upper, lower, false, a_uvAt);
            std::swap(upper, lower);
            builtRow = row + 1;
        }

        const float margin     = 2.5f * CoreInset(a_shape);
        const auto  EdgeColour = [&](ImVec2 a_pos) -> ImU32 {
            const bool hidden = a_pos.x < clipMin.x - margin || a_pos.x > clipMax.x + margin ||
                                a_pos.y < clipMin.y - margin || a_pos.y > clipMax.y + margin;
            return hidden ? 0 : a_colourAt(a_pos);
        };
        Line inner, outer;
        inner.Resize(count);
        outer.Resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            inner.points[i]  = ClampInside(a_shape, a_shape.points[i], CoreInset(a_shape));
            inner.colours[i] = EdgeColour(inner.points[i]);
        }
        for (const float offset : { 0.0f, kSoftEdge }) {
            for (std::size_t i = 0; i < count; ++i) {
                outer.points[i]  = { a_shape.points[i].x + a_shape.outward[i].x * offset, a_shape.points[i].y + a_shape.outward[i].y * offset };
                outer.colours[i] = WithAlpha(EdgeColour(outer.points[i]), 1.0f - offset / kSoftEdge);
            }
            DrawBand(a_dl, inner, outer, true, a_uvAt);
            std::swap(inner, outer);
        }
    }

    inline void DrawSoftShadow(ImDrawList* a_dl, const Shape& a_shape, float a_strength) {
        constexpr int         kRings     = 6;
        constexpr std::size_t kSkip      = 3;
        constexpr float       kPeakAlpha = 0.66f;

        const auto BuildRing = [&](int a_ring, Line& a_line) {
            a_line.Resize(0);
            const float t   = static_cast<float>(a_ring) / static_cast<float>(kRings);
            const ImU32 col = WithAlpha(IM_COL32_BLACK, kPeakAlpha * a_strength * (1.0f - t) * (1.0f - t));
            for (std::size_t i = 0; i < a_shape.points.size(); i += kSkip) {
                const ImVec2 out    = a_shape.outward[i];
                const float  uneven = 1.0f + 0.35f * Wobble(a_shape.along[i], 47.0f, 5u);
                const float  offset = (-1.5f + 18.5f * t * uneven * (1.0f + 0.55f * out.y)) * a_shape.scale;
                a_line.points.push_back({ a_shape.points[i].x + out.x * offset, a_shape.points[i].y + out.y * offset });
                a_line.colours.push_back(col);
            }
        };
        Line inner, outer;
        BuildRing(0, inner);
        for (int ring = 1; ring <= kRings; ++ring) {
            BuildRing(ring, outer);
            DrawPlainBand(a_dl, inner, outer, true);
            std::swap(inner, outer);
        }
    }

    struct SurfaceTone { ImVec4 fill; ImVec4 grain; };

    inline SurfaceTone SplitTone(const ImVec4& a_colour) {
        constexpr float kGrainMean    = 0.5f;
        constexpr float kGrainOpacity = 0.35f;
        constexpr float kGrainShare   = 0.9f;
        const auto GrainPart = [&](float a_c) { return (std::min)(1.0f, a_c * kGrainShare / (kGrainMean * kGrainOpacity)); };
        const auto FillPart  = [&](float a_c) {
            return std::clamp((a_c - GrainPart(a_c) * kGrainMean * kGrainOpacity) / (1.0f - kGrainOpacity), 0.0f, 1.0f);
        };
        const float grainAlpha = kGrainOpacity * a_colour.w;
        const float fillAlpha  = (a_colour.w - grainAlpha) / (1.0f - grainAlpha);
        return { { FillPart(a_colour.x), FillPart(a_colour.y), FillPart(a_colour.z), fillAlpha },
                 { GrainPart(a_colour.x), GrainPart(a_colour.y), GrainPart(a_colour.z), grainAlpha } };
    }

    inline void DrawMaterial(ImDrawList* a_dl, const Shape& a_shape, ImU32 a_background, ImTextureID a_grain) {
        constexpr float kTopLight  = 0.085f;
        constexpr float kBaseShade = 0.80f;
        const ImVec4 user = ImGui::ColorConvertU32ToFloat4(a_background);
        const float  peak = (std::max)({ user.x, user.y, user.z });
        const ImVec4 hue  = peak > 0.0f ? ImVec4(user.x / peak, user.y / peak, user.z / peak, 1.0f) : ImVec4(1, 1, 1, 1);
        const ImVec4 top((std::min)(1.0f, user.x + hue.x * kTopLight), (std::min)(1.0f, user.y + hue.y * kTopLight),
                         (std::min)(1.0f, user.z + hue.z * kTopLight), user.w);
        const ImVec4 base(user.x * kBaseShade, user.y * kBaseShade, user.z * kBaseShade, user.w);

        const SurfaceTone topTone  = a_grain ? SplitTone(top) : SurfaceTone{ top, ImVec4() };
        const SurfaceTone baseTone = a_grain ? SplitTone(base) : SurfaceTone{ base, ImVec4() };
        const float height = (std::max)(1.0f, a_shape.max.y - a_shape.min.y);
        const auto  Down   = [&](ImVec2 a_pos) { return std::clamp((a_pos.y - a_shape.min.y) / height, 0.0f, 1.0f); };

        const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
        FillShape(a_dl, a_shape, [white](ImVec2) { return white; }, [&](ImVec2 a_pos) {
            return ImGui::ColorConvertFloat4ToU32(LerpColour(topTone.fill, baseTone.fill, Down(a_pos)));
        });
        if (!a_grain) return;

        const float tile  = (std::max)(32.0f, std::floor(320.0f * a_shape.scale));
        const float spill = kSoftEdge;
        a_dl->PushTexture(ImTextureRef(a_grain));
        for (float y = std::floor(a_shape.outlineMin.y) - spill; y < a_shape.outlineMax.y + spill; y += tile) {
            for (float x = std::floor(a_shape.outlineMin.x) - spill; x < a_shape.outlineMax.x + spill; x += tile) {
                a_dl->PushClipRect({ x, y }, { x + tile, y + tile }, true);
                FillShape(a_dl, a_shape, [&](ImVec2 a_pos) { return ImVec2((a_pos.x - x) / tile, (a_pos.y - y) / tile); },
                          [&](ImVec2 a_pos) { return ImGui::ColorConvertFloat4ToU32(LerpColour(topTone.grain, baseTone.grain, Down(a_pos))); });
                a_dl->PopClipRect();
            }
        }
        a_dl->PopTexture();
    }

    inline void DrawImage(ImDrawList* a_dl, const Shape& a_shape, ImTextureID a_image, float a_imageHeight, float a_fadeEnd,
                          float a_fadeShare, float a_fadeStrength, float a_opacity) {
        const ImU32 tint  = WithAlpha(IM_COL32(235, 223, 202, 255), a_opacity);
        const float width = (std::max)(1.0f, a_shape.max.x - a_shape.min.x);
        a_dl->PushTexture(ImTextureRef(a_image));
        FillShape(a_dl, a_shape,
                  [&](ImVec2 a_pos) {
                      return ImVec2(std::clamp((a_pos.x - a_shape.min.x) / width, 0.0f, 1.0f),
                                    std::clamp((a_pos.y - a_shape.min.y) / a_imageHeight, 0.0f, 1.0f));
                  },
                  [&](ImVec2 a_pos) {
                      const float down = (a_pos.y - a_shape.min.y) / (std::max)(1.0f, a_fadeEnd);
                      const float fade = Smooth((down - (0.98f - a_fadeShare)) / (std::max)(0.01f, a_fadeShare));
                      const float edge = Smooth(((a_pos.y - a_shape.min.y) / a_imageHeight - 0.82f) / 0.18f);
                      return WithAlpha(tint, (1.0f - fade * a_fadeStrength) * (1.0f - edge));
                  });
        a_dl->PopTexture();
    }

    inline void DrawLamplight(ImDrawList* a_dl, const Shape& a_shape, ImU32 a_gold, float a_centreY, float a_spread, float a_strength) {
        const ImVec4 gold  = ImGui::ColorConvertU32ToFloat4(a_gold);
        const ImU32  warm  = ImGui::ColorConvertFloat4ToU32({ gold.x * 0.75f, gold.y * 0.60f, gold.z * 0.35f, 1.0f });
        const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
        FillShape(a_dl, a_shape, [white](ImVec2) { return white; }, [&](ImVec2 a_pos) {
            const float x = (a_pos.x - a_shape.min.x) / a_shape.scale, y = (a_pos.y - a_shape.min.y) / a_shape.scale;
            const float away   = (a_pos.y - a_centreY) / a_spread;
            const float blotch = 0.62f + 0.40f * Cloud(x * 0.6f, y, 34.0f, 91u) + 0.22f * Cloud(x * 0.6f, y, 15.0f, 92u);
            return WithAlpha(warm, a_strength * std::exp(-away * away) * std::clamp(blotch, 0.0f, 1.0f));
        });
    }

    inline void DrawEdgeFalloff(ImDrawList* a_dl, const Shape& a_shape, float a_strength) {
        constexpr int   kRings     = 4;
        constexpr float kTopAlpha  = 0.16f;
        constexpr float kBaseAlpha = 0.50f;
        const std::size_t count = a_shape.points.size();
        const float width  = a_shape.max.x - a_shape.min.x;
        const float height = (std::max)(1.0f, a_shape.max.y - a_shape.min.y);
        const float depth  = (std::min)((std::min)(width, height) * 0.24f, 28.0f * a_shape.scale);

        const auto BuildRing = [&](int a_ring, Line& a_line) {
            a_line.Resize(count);
            const float t = static_cast<float>(a_ring) / static_cast<float>(kRings);
            for (std::size_t i = 0; i < count; ++i) {
                const ImVec2 edge = a_shape.points[i], deep = ClampInside(a_shape, edge, depth);
                const ImVec2 pos(edge.x + (deep.x - edge.x) * t, edge.y + (deep.y - edge.y) * t);
                const float  down = std::clamp((pos.y - a_shape.min.y) / height, 0.0f, 1.0f);
                a_line.points[i]  = pos;
                a_line.colours[i] = WithAlpha(IM_COL32_BLACK, (kTopAlpha + (kBaseAlpha - kTopAlpha) * down) * a_strength * (1.0f - t) * (1.0f - t));
            }
        };
        Line outer, inner;
        BuildRing(0, outer);
        for (int ring = 1; ring <= kRings; ++ring) {
            BuildRing(ring, inner);
            DrawPlainBand(a_dl, outer, inner, true);
            std::swap(outer, inner);
        }
    }

    inline ImVec4 GildedColour(const ImVec4& a_gold, float a_along) {
        struct Stop { float at; float shade; float white; };
        static constexpr Stop kStops[] = { { 0.00f, 1.00f, 0.55f }, { 0.16f, 1.00f, 0.12f }, { 0.42f, 0.52f, 0.0f },
                                           { 0.66f, 0.26f, 0.00f }, { 0.84f, 0.45f, 0.00f }, { 1.00f, 0.30f, 0.0f } };
        int next = 1;
        while (next + 1 < IM_ARRAYSIZE(kStops) && a_along > kStops[next].at) ++next;
        const Stop& from = kStops[next - 1];
        const Stop& to   = kStops[next];
        const float t     = Smooth((a_along - from.at) / (to.at - from.at));
        const float shade = from.shade + (to.shade - from.shade) * t;
        const float white = from.white + (to.white - from.white) * t;
        const ImVec4 metal(a_gold.x * shade, a_gold.y * std::pow(shade, 1.25f), a_gold.z * std::pow(shade, 1.6f), a_gold.w);
        return LerpColour(metal, ImVec4(1, 1, 1, a_gold.w), white);
    }

    inline void DrawGildedEdge(ImDrawList* a_dl, const Shape& a_shape, ImU32 a_gold) {
        constexpr int kRows = 5;
        const std::size_t count  = a_shape.points.size();
        const float       width  = (std::max)(1.0f, a_shape.max.x - a_shape.min.x);
        const float       height = (std::max)(1.0f, a_shape.max.y - a_shape.min.y);
        const ImVec4      gold   = ImGui::ColorConvertU32ToFloat4(a_gold);
        const float       half   = 1.3f * a_shape.scale;
        const float       solid  = (std::max)(0.0f, half - 0.5f);
        const float offsets[kRows] = { half + 0.5f, solid, 0.0f, -solid, -half - 0.5f };
        const float shades[kRows]  = { 1.0f, 1.0f, 0.86f, 0.50f, 0.50f };
        const float alphas[kRows]  = { 0.0f, 1.0f, 1.0f, 1.0f, 0.0f };

        Line rows[kRows];
        for (Line& row : rows) row.Resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const ImVec2 point = a_shape.points[i], out = a_shape.outward[i];
            const float  along = 0.45f * (point.x - a_shape.min.x) / width + 0.55f * (point.y - a_shape.min.y) / height;
            const ImVec4 metal = GildedColour(gold, std::clamp(along, 0.0f, 1.0f));
            for (int row = 0; row < kRows; ++row) {
                rows[row].points[i]  = { point.x + out.x * offsets[row], point.y + out.y * offsets[row] };
                rows[row].colours[i] = ImGui::ColorConvertFloat4ToU32(
                    { metal.x * shades[row], metal.y * shades[row], metal.z * shades[row], metal.w * alphas[row] });
            }
        }
        for (int row = 0; row + 1 < kRows; ++row) DrawPlainBand(a_dl, rows[row], rows[row + 1], true);
    }

    struct CardPaint {
        ImU32       background   = IM_COL32(18, 16, 12, 255);
        ImU32       border       = IM_COL32(255, 220, 140, 255);
        ImU32       light        = IM_COL32(255, 220, 140, 255);
        ImTextureID grain        = 0;
        ImTextureID image        = 0;
        float       imageHeight  = 0.0f;
        float       imageFadeEnd = 0.0f;
        float       imageFadeShare    = 0.53f;
        float       imageFadeStrength = 1.0f;
        float       imageOpacity = 1.0f;
        float       titleY       = 0.0f;
        bool        shadow       = true;
    };

    inline void DrawCard(ImDrawList* a_dl, const Shape& a_shape, const CardPaint& a_paint) {
        const float opacity  = static_cast<float>((a_paint.background >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
        const float scale    = a_shape.scale;
        const bool  hasImage = a_paint.image != 0 && a_paint.imageHeight > 0.0f;

        if (a_paint.shadow) DrawSoftShadow(a_dl, a_shape, opacity);
        DrawMaterial(a_dl, a_shape, a_paint.background, a_paint.grain);
        if (hasImage) {
            DrawImage(a_dl, a_shape, a_paint.image, a_paint.imageHeight, a_paint.imageFadeEnd,
                      a_paint.imageFadeShare, a_paint.imageFadeStrength, a_paint.imageOpacity);
            DrawLamplight(a_dl, a_shape, a_paint.light, a_paint.titleY, 34.0f * scale, 0.26f * opacity * a_paint.imageFadeStrength);
        } else {
            DrawLamplight(a_dl, a_shape, a_paint.light, a_shape.min.y, 58.0f * scale, 0.32f * opacity);
        }
        DrawEdgeFalloff(a_dl, a_shape, opacity);
        DrawGildedEdge(a_dl, a_shape, a_paint.border);
    }

    struct CardKey {
        Outline     outline{};
        ImVec2      min{}, max{}, display{};
        ImVec2      white{};
        float       scale = 0.0f;
        ImU32       background = 0, border = 0, light = 0;
        ImTextureID grain  = 0;
        bool        shadow = false;

        bool operator==(const CardKey& a_other) const {
            const auto Same = [](ImVec2 a_a, ImVec2 a_b) { return a_a.x == a_b.x && a_a.y == a_b.y; };
            return outline == a_other.outline && Same(min, a_other.min) && Same(max, a_other.max) && Same(display, a_other.display) &&
                   Same(white, a_other.white) && scale == a_other.scale && background == a_other.background &&
                   border == a_other.border && light == a_other.light && grain == a_other.grain && shadow == a_other.shadow;
        }
    };

    struct StoredCard {
        struct Part {
            ImVec4      clip;
            ImTextureID texture;
            std::size_t firstIndex, indexCount;
        };
        CardKey                 key;
        int                     lastFrame = -1;
        bool                    built     = false;
        bool                    tooBig    = false;
        std::vector<ImDrawVert> vertices;
        std::vector<ImDrawIdx>  indices;
        std::vector<Part>       parts;
    };

    inline bool StoreCard(StoredCard& a_card, const Shape& a_shape, const CardPaint& a_paint) {
        constexpr int kMaxVertices = 60000;
        const ImTextureRef atlas = ImGui::GetIO().Fonts->TexRef;
        ImDrawList list(ImGui::GetDrawListSharedData());
        list._ResetForNewFrame();
        list.PushTexture(atlas);
        list.PushClipRectFullScreen();
        DrawCard(&list, a_shape, a_paint);
        a_card.built = false;
        if (list.VtxBuffer.Size == 0 || list.VtxBuffer.Size > kMaxVertices) {
            a_card.tooBig = true;
            return false;
        }

        a_card.vertices.assign(list.VtxBuffer.begin(), list.VtxBuffer.end());
        a_card.indices.assign(list.IdxBuffer.begin(), list.IdxBuffer.end());
        a_card.parts.clear();
        for (const ImDrawCmd& cmd : list.CmdBuffer) {
            if (cmd.ElemCount == 0) continue;
            const bool isAtlas = cmd.TexRef._TexData == atlas._TexData && cmd.TexRef._TexID == atlas._TexID;
            a_card.parts.push_back({ cmd.ClipRect, isAtlas ? ImTextureID(0) : cmd.TexRef._TexID, cmd.IdxOffset, cmd.ElemCount });
        }
        a_card.built = !a_card.parts.empty();
        return a_card.built;
    }

    inline void ReplayCard(ImDrawList* a_dl, const StoredCard& a_card) {
        const int    vertexCount = static_cast<int>(a_card.vertices.size());
        unsigned int firstVertex = 0;
        bool         copied      = false;
        for (const auto& part : a_card.parts) {
            a_dl->PushClipRect({ part.clip.x, part.clip.y }, { part.clip.z, part.clip.w }, true);
            if (part.texture) a_dl->PushTexture(ImTextureRef(part.texture));
            a_dl->PrimReserve(static_cast<int>(part.indexCount), copied ? 0 : vertexCount);
            if (!copied) {
                firstVertex = a_dl->_VtxCurrentIdx;
                std::copy(a_card.vertices.begin(), a_card.vertices.end(), a_dl->_VtxWritePtr);
                a_dl->_VtxWritePtr += vertexCount;
                a_dl->_VtxCurrentIdx += static_cast<unsigned int>(vertexCount);
                copied = true;
            }
            const ImDrawIdx* from = a_card.indices.data() + part.firstIndex;
            for (std::size_t i = 0; i < part.indexCount; ++i) a_dl->_IdxWritePtr[i] = static_cast<ImDrawIdx>(from[i] + firstVertex);
            a_dl->_IdxWritePtr += part.indexCount;
            if (part.texture) a_dl->PopTexture();
            a_dl->PopClipRect();
        }
    }

    inline void DrawCachedCard(ImDrawList* a_dl, Outline a_outline, ImVec2 a_min, ImVec2 a_max, float a_scale, const CardPaint& a_paint) {
        constexpr int     kSlots = 8;
        static StoredCard slots[kSlots];
        const CardKey key{ a_outline, a_min, a_max, ImGui::GetIO().DisplaySize, ImGui::GetFontTexUvWhitePixel(), a_scale,
                           a_paint.background, a_paint.border, a_paint.light, a_paint.grain, a_paint.shadow };
        const int   frame  = ImGui::GetFrameCount();
        StoredCard* oldest = &slots[0];
        for (StoredCard& slot : slots) {
            if (slot.lastFrame >= 0 && slot.key == key) {
                slot.lastFrame = frame;
                if (slot.built || (!slot.tooBig && StoreCard(slot, CachedPanelShape(a_outline, a_min, a_max, a_scale), a_paint))) ReplayCard(a_dl, slot);
                else DrawCard(a_dl, CachedPanelShape(a_outline, a_min, a_max, a_scale), a_paint);
                return;
            }
            if (slot.lastFrame < oldest->lastFrame) oldest = &slot;
        }
        oldest->key       = key;
        oldest->lastFrame = frame;
        oldest->built     = false;
        oldest->tooBig    = false;
        DrawCard(a_dl, CachedPanelShape(a_outline, a_min, a_max, a_scale), a_paint);
    }

    inline void DrawBrushRule(ImDrawList* a_dl, float a_left, float a_right, float a_y, ImU32 a_gold, float a_scale) {
        constexpr int   kPoints = 48;
        constexpr float kStroke = 46.0f;
        const float length = (a_right - a_left) / a_scale;
        const float y      = std::floor(a_y) + 0.5f;
        if (length <= 1.0f) return;

        Line rows[4];
        for (int i = 0; i < kPoints; ++i) {
            const float share = static_cast<float>(i) / static_cast<float>(kPoints - 1);
            const float at    = length * share * share;
            const float rest  = std::clamp(1.0f - at / kStroke, 0.0f, 1.0f);
            const float swell = Smooth(at / 14.0f);
            const float brush = 1.3f * std::pow(rest, 0.8f) * swell;
            const float half  = (std::max)(0.5f, brush * (1.0f + 0.3f * Wobble(at, 4.0f, 3u))) * a_scale;
            const float alpha = (std::max)(0.45f * (1.0f - at / length), 0.95f * std::clamp(rest * 1.15f, 0.0f, 1.0f)) * (0.2f + 0.8f * swell);
            const float solid = (std::max)(0.0f, half - 0.5f);
            const float offsets[4] = { -half - 0.5f, -solid, solid, half + 0.5f };
            for (int row = 0; row < 4; ++row) {
                rows[row].points.push_back({ a_left + at * a_scale, y + offsets[row] });
                rows[row].colours.push_back(WithAlpha(a_gold, row == 0 || row == 3 ? 0.0f : alpha));
            }
        }
        for (int row = 0; row < 3; ++row) DrawPlainBand(a_dl, rows[row], rows[row + 1], false);
    }

    inline void DrawShadedIcon(ImDrawList* a_dl, ImTextureID a_icon, ImVec2 a_min, ImVec2 a_max, ImU32 a_col) {
        const int first = a_dl->VtxBuffer.Size;
        a_dl->AddImage(a_icon, a_min, a_max, ImVec2(0, 0), ImVec2(1, 1), a_col);
        MapDraw::ShadeIconGilded(a_dl, first, a_min, a_max, a_col);
    }

    inline void DrawDarkDisc(ImDrawList* a_dl, ImVec2 a_centre, float a_radius, ImU32 a_iconCol) {
        constexpr int kSegments = 40;
        struct Stop { float radius; float alpha; };
        static constexpr Stop kStops[] = { { 0.0f, 0.62f }, { 0.70f, 0.58f }, { 0.92f, 0.34f }, { 1.14f, 0.0f } };
        const float opacity  = static_cast<float>((a_iconCol >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
        const float strength = opacity * std::clamp((Brightness(a_iconCol) - 0.15f) / 0.35f, 0.15f, 1.0f);

        const auto BuildRing = [&](const Stop& a_stop) {
            Line line;
            for (int i = 0; i < kSegments; ++i) {
                const float angle = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(kSegments);
                line.points.push_back({ a_centre.x + std::cos(angle) * a_radius * a_stop.radius,
                                        a_centre.y + std::sin(angle) * a_radius * a_stop.radius });
                line.colours.push_back(WithAlpha(IM_COL32_BLACK, a_stop.alpha * strength));
            }
            return line;
        };
        for (int stop = 0; stop + 1 < IM_ARRAYSIZE(kStops); ++stop)
            DrawPlainBand(a_dl, BuildRing(kStops[stop]), BuildRing(kStops[stop + 1]), true);
    }
}
