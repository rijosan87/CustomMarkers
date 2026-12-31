#include "AutomationTelemetry.h"
#include "NavPerf.h"

namespace {
    using SetRadarSnapshotFn = void (*)(bool);

    SetRadarSnapshotFn LmeSetRadarSnapshot() {
        static const SetRadarSnapshotFn fn = [] {
            auto* module = GetModuleHandleW(L"LocalMapEnhanced.dll");
            return module ? reinterpret_cast<SetRadarSnapshotFn>(GetProcAddress(module, "LME_SetRadarSnapshot")) : nullptr;
        }();
        return fn;
    }
}
// Renders HUD glance mini-radar and full-screen dungeon inspect overlay.

#include "MinimapRenderer.h"
#include "MinimapSnapshotTransition.h"
#include "MinimapEntityTransition.h"
#include "SettingsMenu.h"
#include "PathTracker.h"
#include "NavRoute.h"
#include "MarkerManager.h"
#include "Settings.h"
#include "InputHandler.h"
#include "LocalizationManager.h"
#include "MenuUtils.h"
#include "BeastForm.h"
#include "MapTheme.h"
#include "MapDrawHelpers.h"
#include "PanelStyle.h"
#include "TextureManager.h"
#include "HUDMarkerHook.h"
#include "CompassHook.h"   // WorldMatches() -- shared with the compass
#include "RimMarkerSource.h"
#include "PNGIIBridge.h"
#include "HoverImageRenderer.h"
#include "QuestTracker.h"
#include "LootBeamRenderer.h"
#include <unordered_set>
#include "GlanceBounds.h"
#include "PartySheetState.h"
#include "FontManager.h"
#include "UIScale.h"
#include "ImGui/Renderer.h"
#include "RE/B/BSTreeManager.h"
#include "RE/N/NiSwitchNode.h"

#include <imgui.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <Windows.h>
#include <algorithm>
#include <limits>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SKSE/SKSE.h>

namespace {
    struct QuestDrawCandidate {
        const HUDMarkerHook::QuestMarker* marker;
        ImVec2 screenPos;
        float distanceSq;
        std::size_t order;
        bool inView;

        bool operator<(const QuestDrawCandidate& a_other) const {
            if (inView != a_other.inView) return inView;
            if (distanceSq != a_other.distanceSq) return distanceSq < a_other.distanceSq;
            return order < a_other.order;
        }
    };

    constexpr float kInspectMoveRefreshDist = 600.0f;
    constexpr float kInspectRefreshSeconds  = 2.0f;
    constexpr float kHeightMoveStep = 12.0f;
    constexpr auto  kHeightSettleTime = std::chrono::milliseconds(200);
    constexpr float kFloorSliceSettledHeight = 20.0f;
    constexpr long long kSpaceSettleMs = 5000;
    constexpr float kSpaceSettleRetrySeconds = 0.5f;
    constexpr long long kSpaceFadeMaxHoldMs = 5000;

    std::vector<const MapMarker*> CollectVisibleMarkers(
        const std::vector<MapMarker>& a_markers, bool a_isExterior,
        RE::FormID a_worldSpaceID, RE::FormID a_cellID, const RE::NiPoint3& a_playerPos,
        bool a_applyCountCap)
    {
        auto* settings = Settings::GetSingleton();
        const float rangeSq = settings->navMarkerRange * settings->navMarkerRange;
        const int   maxCustom = a_applyCountCap ? settings->navMaxCustomMarkers : 0;

        // The frame carries only a worldspace FormID; WorldMatches needs the form to
        // walk parents. Resolved once here rather than per marker.
        auto* playerWorld = a_isExterior
            ? RE::TESForm::LookupByID<RE::TESWorldSpace>(a_worldSpaceID)
            : nullptr;

        std::vector<const MapMarker*> out;
        std::vector<std::pair<float, const MapMarker*>> ranged;  // capped candidates
        for (const auto& m : a_markers) {
            const bool sameSpace =
                a_isExterior ? CompassHook::WorldMatches(playerWorld, m.worldSpaceID)
                             : (m.worldSpaceID == 0 && m.cellID == a_cellID);
            if (!sameSpace) continue;
            if (m.isDestination) {
                out.push_back(&m);
                continue;
            }
            const float dx = m.position.x - a_playerPos.x;
            const float dy = m.position.y - a_playerPos.y;
            const float dSq = dx * dx + dy * dy;
            if (dSq > rangeSq) continue;
            ranged.emplace_back(dSq, &m);
        }
        if (maxCustom > 0 && ranged.size() > static_cast<std::size_t>(maxCustom)) {
            std::partial_sort(ranged.begin(), ranged.begin() + maxCustom, ranged.end(),
                              [](const auto& a, const auto& b) { return a.first < b.first; });
            ranged.resize(static_cast<std::size_t>(maxCustom));
        }
        for (const auto& r : ranged) out.push_back(r.second);
        return out;
    }

    bool SnapshotIsStale(const MinimapRenderer::SnapshotProjection& snap,
                         const MinimapRenderer::NavigationFrame& frame,
                         std::chrono::steady_clock::time_point a_spaceEnteredAt) {
        if (!snap.valid) return true;
        if (frame.isExterior || snap.isExterior) {
            if (snap.isExterior != frame.isExterior || snap.worldSpaceID != frame.worldSpaceID) return true;
        } else if (snap.cellID != frame.cellID) {
            return true;
        }
        if (!frame.isExterior && Settings::GetSingleton()->navFloorSlice) {
            const float heightChange = std::abs(frame.playerPos.z - snap.playerPos.z);
            if (frame.playerHeightSettled && heightChange > kFloorSliceSettledHeight) return true;
        }
        const float distSq = frame.playerPos.GetSquaredDistance(snap.playerPos);
        float moveThreshold = kInspectMoveRefreshDist;
        if (frame.isExterior && snap.frustumHalfWidth > 0.0f) {
            moveThreshold = std::min(moveThreshold, snap.frustumHalfWidth * 0.25f);
        }
        if (distSq > moveThreshold * moveThreshold) return true;
        const auto now = std::chrono::steady_clock::now();
        const auto sinceSpaceEntry = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         now - a_spaceEnteredAt).count();
        const bool settling = sinceSpaceEntry < kSpaceSettleMs;
        if (!settling && distSq < 16.0f * 16.0f) return false;
        const auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(
                              now - snap.takenAt).count();
        const float refreshSeconds = settling ? kSpaceSettleRetrySeconds
                                              : kInspectRefreshSeconds;
        return diff > refreshSeconds * 1000.0f;
    }
    ID3D11ShaderResourceView* RimMarkerIcon(const RimMarkerSource::Entry& a_entry) {
        if (!a_entry.packPath.empty()) {
            if (auto* srv = TextureManager::GetPackIcon(a_entry.packPath)) return srv;
        }
        if (a_entry.undiscovered) return TextureManager::GetIconByName("undiscovered");
        if (a_entry.type > 59) {
            return TextureManager::GetIconByName(MarkerFilterHook::kModeIcons[static_cast<std::size_t>(a_entry.mode)]);
        }
        if (a_entry.type == 30) return TextureManager::GetIconByName("shack_house");
        if (a_entry.type >= 35 && a_entry.type <= 52) return TextureManager::GetCategoryIcon(1);
        if (a_entry.type == 57 || a_entry.type == 58) return TextureManager::GetCategoryIcon(21);
        return TextureManager::GetCategoryIcon(a_entry.type);
    }

    ImVec2 WorldToGlance(const RE::NiPoint3& a_world,
                         const RE::NiPoint3& a_player,
                         float a_scale,
                         float a_rotation = 0.0f) {
        const float dx = a_world.x - a_player.x;
        const float dy = a_world.y - a_player.y;
        // Screen y is down; the arrow, view cone, and backdrop use this sign.
        const float ca = std::cos(a_rotation);
        const float sa = std::sin(a_rotation);
        const float rx = dx * ca - dy * sa;
        const float ry = dx * sa + dy * ca;
        return ImVec2(rx * a_scale, -ry * a_scale);
    }

    struct RouteRun {
        std::vector<ImVec2> pts;
        std::vector<float> arcs;
    };
    std::vector<RouteRun> ClipRouteToCircle(const std::vector<ImVec2>& a_pts, const std::vector<float>& a_arcs,
                                            ImVec2 a_center, float a_radius) {
        std::vector<RouteRun> runs;
        RouteRun current;
        auto flush = [&]() {
            if (current.pts.size() >= 2) runs.push_back(std::move(current));
            current = {};
        };
        const float r2 = a_radius * a_radius;
        for (std::size_t i = 0; i + 1 < a_pts.size(); ++i) {
            const ImVec2 a = a_pts[i], b = a_pts[i + 1];
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float fx = a.x - a_center.x, fy = a.y - a_center.y;
            const float qa = dx * dx + dy * dy;
            const float qb = 2.0f * (fx * dx + fy * dy);
            const float qc = fx * fx + fy * fy - r2;
            float t0 = 0.0f, t1 = 1.0f;
            if (qa < 1e-6f) {
                if (qc > 0.0f) { flush(); continue; }
            } else {
                const float disc = qb * qb - 4.0f * qa * qc;
                if (disc <= 0.0f) { flush(); continue; }
                const float root = std::sqrt(disc);
                t0 = (std::max)(0.0f, (-qb - root) / (2.0f * qa));
                t1 = (std::min)(1.0f, (-qb + root) / (2.0f * qa));
                if (t0 >= t1) { flush(); continue; }
            }
            const float arcA = a_arcs[i], arcB = a_arcs[i + 1];
            if (t0 > 0.0f) flush();
            if (current.pts.empty()) {
                current.pts.emplace_back(a.x + dx * t0, a.y + dy * t0);
                current.arcs.push_back(arcA + (arcB - arcA) * t0);
            }
            current.pts.emplace_back(a.x + dx * t1, a.y + dy * t1);
            current.arcs.push_back(arcA + (arcB - arcA) * t1);
            if (t1 < 1.0f) flush();
        }
        flush();
        return runs;
    }

    struct GlanceTextureVertex {
        ImVec2 pos;
        ImVec2 uv;
    };

    // The ImGui sampler wraps, so clip geometry at texture edges instead of
    // clamping individual UVs (which stretches the border pixels).
    bool DrawRotatedGlanceBackdrop(ImDrawList* a_dl,
                                   const MapDraw::RoundedRectBoundary& a_boundary,
                                   bool a_square, const ImVec2& a_uvCenter,
                                   const ImVec2& a_uvRight, const ImVec2& a_uvDown,
                                   ID3D11ShaderResourceView* a_texture, ImU32 a_color)
    {
        constexpr float kPi = 3.14159265358979323846f;
        constexpr int kCornerSegments = 8;
        std::vector<GlanceTextureVertex> perimeter;
        perimeter.reserve(64);
        auto addPerimeterPoint = [&](float a_x, float a_y) {
            perimeter.push_back({
                ImVec2(a_boundary.center.x + a_x, a_boundary.center.y + a_y),
                ImVec2(a_uvCenter.x + a_x * a_uvRight.x + a_y * a_uvDown.x,
                       a_uvCenter.y + a_x * a_uvRight.y + a_y * a_uvDown.y)
            });
        };
        if (a_square) {
            const float inset = a_boundary.halfSize - a_boundary.rounding;
            for (int corner = 0; corner < 4; ++corner) {
                const float cx = corner < 2 ? inset : -inset;
                const float cy = (corner == 0 || corner == 3) ? -inset : inset;
                const float start = (static_cast<float>(corner) - 1.0f) * (0.5f * kPi);
                for (int i = 0; i <= kCornerSegments; ++i) {
                    const float angle = start + (0.5f * kPi * i / kCornerSegments);
                    addPerimeterPoint(cx + a_boundary.rounding * std::cos(angle),
                                      cy + a_boundary.rounding * std::sin(angle));
                }
            }
        } else {
            constexpr int kCircleSegments = 64;
            for (int i = 0; i < kCircleSegments; ++i) {
                const float angle = 2.0f * kPi * i / kCircleSegments;
                addPerimeterPoint(a_boundary.halfSize * std::cos(angle),
                                  a_boundary.halfSize * std::sin(angle));
            }
        }
        if (a_square && Settings::GetSingleton()->minimapSnapshotLog) {
            static std::chrono::steady_clock::time_point lastCornerLog{};
            const auto now = std::chrono::steady_clock::now();
            if (now - lastCornerLog >= std::chrono::seconds(5)) {
                lastCornerLog = now;
                SKSE::log::info(
                    "MinimapSnapshot: Glance square corners start=({:.1f},{:.1f}),({:.1f},{:.1f}),({:.1f},{:.1f}),({:.1f},{:.1f})",
                    perimeter[0].pos.x, perimeter[0].pos.y,
                    perimeter[kCornerSegments + 1].pos.x,
                    perimeter[kCornerSegments + 1].pos.y,
                    perimeter[2 * (kCornerSegments + 1)].pos.x,
                    perimeter[2 * (kCornerSegments + 1)].pos.y,
                    perimeter[3 * (kCornerSegments + 1)].pos.x,
                    perimeter[3 * (kCornerSegments + 1)].pos.y);
            }
        }

        const GlanceTextureVertex center{ a_boundary.center, a_uvCenter };
        std::vector<GlanceTextureVertex> triangles;
        triangles.reserve(perimeter.size() * 9);
        std::vector<GlanceTextureVertex> polygon;
        std::vector<GlanceTextureVertex> clipped;
        polygon.reserve(8);
        clipped.reserve(8);
        for (std::size_t i = 0; i < perimeter.size(); ++i) {
            polygon.clear();
            polygon.push_back(center);
            polygon.push_back(perimeter[i]);
            polygon.push_back(perimeter[(i + 1) % perimeter.size()]);
            for (int edge = 0; edge < 4 && !polygon.empty(); ++edge) {
                const auto coordinate = [edge](const GlanceTextureVertex& a_vertex) {
                    return edge < 2 ? a_vertex.uv.x : a_vertex.uv.y;
                };
                const float limit = edge % 2 == 0 ? 0.0f : 1.0f;
                const auto inside = [&](const GlanceTextureVertex& a_vertex) {
                    return edge % 2 == 0 ? coordinate(a_vertex) >= limit
                                         : coordinate(a_vertex) <= limit;
                };
                clipped.clear();
                auto previous = polygon.back();
                bool previousInside = inside(previous);
                for (const auto& current : polygon) {
                    const bool currentInside = inside(current);
                    if (previousInside != currentInside) {
                        const float t = (limit - coordinate(previous)) /
                                        (coordinate(current) - coordinate(previous));
                        clipped.push_back({
                            ImVec2(previous.pos.x + t * (current.pos.x - previous.pos.x),
                                   previous.pos.y + t * (current.pos.y - previous.pos.y)),
                            ImVec2(previous.uv.x + t * (current.uv.x - previous.uv.x),
                                   previous.uv.y + t * (current.uv.y - previous.uv.y))
                        });
                    }
                    if (currentInside) clipped.push_back(current);
                    previous = current;
                    previousInside = currentInside;
                }
                polygon.swap(clipped);
            }
            for (std::size_t vertex = 1; vertex + 1 < polygon.size(); ++vertex) {
                triangles.push_back(polygon[0]);
                triangles.push_back(polygon[vertex]);
                triangles.push_back(polygon[vertex + 1]);
            }
        }
        if (triangles.empty()) return false;

        a_dl->PushTextureID(reinterpret_cast<ImTextureID>(a_texture));
        a_dl->PrimReserve(static_cast<int>(triangles.size()), static_cast<int>(triangles.size()));
        for (std::size_t i = 0; i < triangles.size(); i += 3) {
            const unsigned int first = a_dl->_VtxCurrentIdx;
            a_dl->PrimWriteIdx(static_cast<ImDrawIdx>(first));
            a_dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + 1));
            a_dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + 2));
            for (std::size_t j = 0; j < 3; ++j) {
                const auto& vertex = triangles[i + j];
                a_dl->PrimWriteVtx(vertex.pos,
                                   ImVec2(std::clamp(vertex.uv.x, 0.0f, 1.0f),
                                          std::clamp(vertex.uv.y, 0.0f, 1.0f)),
                                   a_color);
            }
        }
        a_dl->PopTextureID();
        return true;
    }

    bool TrailHeadNearPlayer(const std::vector<PathTracker::Segment>& a_segments,
                             const RE::NiPoint3& a_player) {
        if (a_segments.empty() || a_segments.back().empty()) return false;
        const auto& head = a_segments.back().back();
        const float dx = a_player.x - head.x;
        const float dy = a_player.y - head.y;
        const float dz = a_player.z - head.z;
        return (dx * dx + dy * dy + dz * dz) < (250.0f * 250.0f);
    }

    // Crossfade helper: scales a color's alpha by a, used to fade every Glance/
    // Inspect draw call during the ~150ms overlay swap.
    ImU32 FadeCol(ImU32 c, float a) {
        const auto ca = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * a);
        return (c & ~IM_COL32_A_MASK) | (ca << IM_COL32_A_SHIFT);
    }

    float TrackedTextWidth(ImFont* a_font, float a_size, const char* a_text, float a_tracking) {
        float width = 0.0f;
        int count = 0;
        for (const char* p = a_text; *p;) {
            unsigned int cp = 0;
            const int len = ImTextCharFromUtf8(&cp, p, nullptr);
            if (len <= 0) break;
            width += a_font->CalcTextSizeA(a_size, FLT_MAX, 0.0f, p, p + len).x;
            p += len;
            ++count;
        }
        return width + a_tracking * static_cast<float>((std::max)(0, count - 1));
    }

    std::vector<std::string> WrapBannerLines(ImFont* a_font, float a_size, const std::string& a_text,
                                             float a_tracking, float a_maxWidth) {
        std::vector<std::string> lines;
        std::string line;
        std::size_t start = 0;
        while (start <= a_text.size()) {
            std::size_t end = a_text.find(' ', start);
            if (end == std::string::npos) end = a_text.size();
            const std::string word = a_text.substr(start, end - start);
            const std::string joined = line.empty() ? word : line + " " + word;
            if (!line.empty() && TrackedTextWidth(a_font, a_size, joined.c_str(), a_tracking) > a_maxWidth) {
                lines.push_back(line);
                line = word;
            } else {
                line = joined;
            }
            start = end + 1;
        }
        if (!line.empty() || lines.empty()) lines.push_back(line);
        return lines;
    }

    void DrawBannerText(ImDrawList* dl, ImFont* a_font, float a_size, ImVec2 a_pos, const char* a_text,
                        float a_tracking, ImU32 a_color, float a_alpha) {
        const float d = UIScale::Px(1.0f);
        const ImVec2 shadow[] = { { 0.0f, d }, { d, d * 1.5f } };
        const ImU32 shadowCol[] = { FadeCol(IM_COL32(0, 0, 0, 150), a_alpha), FadeCol(IM_COL32(0, 0, 0, 70), a_alpha) };
        const ImU32 textCol = FadeCol(a_color, a_alpha);
        float x = a_pos.x;
        for (const char* p = a_text; *p;) {
            unsigned int cp = 0;
            const int len = ImTextCharFromUtf8(&cp, p, nullptr);
            if (len <= 0) break;
            for (int s = 0; s < 2; ++s) {
                dl->AddText(a_font, a_size, ImVec2(x + shadow[s].x, a_pos.y + shadow[s].y), shadowCol[s], p, p + len);
            }
            dl->AddText(a_font, a_size, ImVec2(x, a_pos.y), textCol, p, p + len);
            x += a_font->CalcTextSizeA(a_size, FLT_MAX, 0.0f, p, p + len).x + a_tracking;
            p += len;
        }
    }

    void DrawFadingRule(ImDrawList* dl, float a_centerX, float a_y, float a_width, ImU32 a_color, float a_alpha) {
        const float half = a_width * 0.5f;
        const float h = (std::max)(1.0f, std::round(UIScale::Px(1.0f)));
        const float y = std::round(a_y);
        const ImU32 solid = FadeCol(a_color, a_alpha * 0.8f);
        const ImU32 clear = FadeCol(a_color, 0.0f);
        dl->AddRectFilledMultiColor(ImVec2(a_centerX - half, y), ImVec2(a_centerX, y + h), clear, solid, solid, clear);
        dl->AddRectFilledMultiColor(ImVec2(a_centerX, y), ImVec2(a_centerX + half, y + h), solid, clear, clear, solid);
    }

    void DrawRightFadingRule(ImDrawList* dl, float a_left, float a_y, float a_width, ImU32 a_color, float a_alpha) {
        const float h = (std::max)(1.0f, std::round(UIScale::Px(1.0f)));
        const float y = std::round(a_y);
        const ImU32 solid = FadeCol(a_color, a_alpha * 0.8f);
        const ImU32 clear = FadeCol(a_color, 0.0f);
        dl->AddRectFilledMultiColor(ImVec2(a_left, y), ImVec2(a_left + a_width, y + h), solid, clear, clear, solid);
    }

    ID3D11ShaderResourceView* DoorDestinationIcon(const EntityMarkerSource::EntityMarker& a_entity,
                                                  RE::FormID a_scope, ImU32& a_tint) {
        a_tint = 0;
        if (a_entity.subCategory != EntityMarkerSource::SubCategory::DoorLoad ||
            !Settings::GetSingleton()->navDoorDestinationIcons) return nullptr;
        PNGIIBridge::DoorIcon door;
        if (!PNGIIBridge::DoorDestinationIcon(a_entity.formID, a_scope, door)) return nullptr;
        if (door.rgb) a_tint = IM_COL32((door.rgb >> 16) & 0xFF, (door.rgb >> 8) & 0xFF, door.rgb & 0xFF, 255);
        return TextureManager::GetPackIcon(door.path);
    }

    ID3D11ShaderResourceView* LabelDoorIcon(const EntityMarkerSource::EntityMarker& a_door, RE::FormID a_scope,
                                            ImU32& a_tint) {
        ImU32 doorTint = 0;
        auto* icon = DoorDestinationIcon(a_door, a_scope, doorTint);
        if (doorTint) a_tint = doorTint;
        if (!icon) {
            if (const char* sub = EntityMarkerSource::IconNameFor(a_door.category, a_door.subCategory)) {
                icon = TextureManager::GetIconByName(sub);
            }
        }
        if (!icon) icon = TextureManager::GetIconByName(EntityMarkerSource::CategoryIconName(a_door.category));
        return icon;
    }

    void DrawQuestTargetIcon(ImDrawList* dl, ID3D11ShaderResourceView* srv,
                             float x, float y, float halfPx, float a_alpha) {
        if (!srv) return;
        const auto r = MapDraw::SnapIconRect(x, y, halfPx * 2.0f);
        srv = TextureManager::GetIconAtPixelSize(srv, static_cast<int>(r.max.x - r.min.x));
        dl->AddImage(reinterpret_cast<ImTextureID>(srv), r.min, r.max,
                     ImVec2(0, 0), ImVec2(1, 1), FadeCol(IM_COL32_WHITE, a_alpha));
    }

    float SmoothstepLocal(float t) { return t * t * (3.0f - 2.0f * t); }

    constexpr float kDefaultPlayerArrowSize = 26.0f;
    void DrawPlayerArrow(ImDrawList* dl, ImVec2 center, float angle, float retraceT, float a_alpha,
                         float a_size = kDefaultPlayerArrowSize) {
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const ImVec2 forward(s, -c);
        const ImVec2 right(c, s);
        const ImU32 fill = MapDraw::LerpColor(IM_COL32(255, 255, 255, 255), MapTheme::kRetraceArrow, retraceT);

        if (auto* srv = TextureManager::GetIconByName("player_arrow")) {
            const float half = UIScale::Px(a_size * 0.5f);
            srv = TextureManager::GetIconAtPixelSize(srv, static_cast<int>(half * 2.0f));
            auto corner = [&](float fx, float rx) {
                return ImVec2(center.x + forward.x * fx + right.x * rx, center.y + forward.y * fx + right.y * rx);
            };
            dl->AddImageQuad(reinterpret_cast<ImTextureID>(srv),
                             corner(half, -half), corner(half, half), corner(-half, half), corner(-half, -half),
                             ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), FadeCol(fill, a_alpha));
            return;
        }

        const float sizeRatio = a_size / kDefaultPlayerArrowSize;
        const float arrF12 = UIScale::Px(12.0f * sizeRatio);
        const float arrF10 = UIScale::Px(10.0f * sizeRatio);
        const float arrR8  = UIScale::Px(8.0f * sizeRatio);
        const float arrF4  = UIScale::Px(4.0f * sizeRatio);
        ImVec2 p1(center.x + forward.x * arrF12, center.y + forward.y * arrF12);
        ImVec2 p2(center.x - forward.x * arrF10 - right.x * arrR8, center.y - forward.y * arrF10 - right.y * arrR8);
        ImVec2 p3(center.x - forward.x * arrF4, center.y - forward.y * arrF4);
        ImVec2 p4(center.x - forward.x * arrF10 + right.x * arrR8, center.y - forward.y * arrF10 + right.y * arrR8);
        dl->AddQuadFilled(p1, p2, p3, p4, FadeCol(fill, a_alpha));
        dl->AddQuad(p1, p2, p3, p4, FadeCol(IM_COL32(0, 0, 0, 255), a_alpha), UIScale::Px(1.5f));
    }

    // 25 deg, also the look-at selection angle, so what is named matches what is drawn.
    constexpr float kViewConeHalf = 0.4363323f; // 25 deg
    // a_alpha: crossfade multiplier, default 1.0 so any other caller is unaffected.
    void DrawViewCone(ImDrawList* dl, const ImVec2& a_origin, float a_mapAngle, float a_radius,
                      float a_alpha = 1.0f) {
        // Screen polar angle of forward(sin a, -cos a) is a - pi/2.
        const float theta = a_mapAngle - 1.5707963f;
        dl->PathLineTo(a_origin);
        dl->PathArcTo(a_origin, a_radius, theta - kViewConeHalf, theta + kViewConeHalf, 16);
        dl->PathFillConvex(FadeCol(IM_COL32(255, 255, 255, 26), a_alpha));
        // Edge rays so the cone stays readable over bright map areas.
        const ImVec2 e1(a_origin.x + std::cos(theta - kViewConeHalf) * a_radius,
                        a_origin.y + std::sin(theta - kViewConeHalf) * a_radius);
        const ImVec2 e2(a_origin.x + std::cos(theta + kViewConeHalf) * a_radius,
                        a_origin.y + std::sin(theta + kViewConeHalf) * a_radius);
        dl->AddLine(a_origin, e1, FadeCol(IM_COL32(255, 255, 255, 60), a_alpha), UIScale::Px(1.0f));
        dl->AddLine(a_origin, e2, FadeCol(IM_COL32(255, 255, 255, 60), a_alpha), UIScale::Px(1.0f));
    }

    constexpr float kSearchedHolderAlpha = 0.5f;
    bool HolderLootAlpha(const EntityMarkerSource::EntityMarker& a_e, float& a_alpha) {
        using Cat = EntityMarkerSource::Category;
        if (a_e.category != Cat::Container && a_e.category != Cat::Corpse) return true;
        switch (LootBeamRenderer::GetHolderLoot(a_e.formID)) {
            case LootBeamRenderer::HolderLoot::Empty:    return false;
            case LootBeamRenderer::HolderLoot::Searched: a_alpha *= kSearchedHolderAlpha; break;
            default: break;
        }
        return true;
    }

    // Rim entries are selected where they are drawn, not on their true bearing.
    std::unordered_map<RE::FormID, float> s_rimOffsets;  // Eased rim spacing, radians of bearing

    const RimMarkerSource::Entry* PickLookAtMarker(const std::vector<RimMarkerSource::Entry>& a_entries,
                                                   const std::vector<const RimMarkerSource::Entry*>& a_priority,
                                                   const std::vector<const RimMarkerSource::Entry*>& a_nearDoors,
                                                   const RE::NiPoint3& a_player, float a_cameraAngle,
                                                   float a_range) {
        constexpr float kTieBand = 0.05235988f;
        constexpr float kSwitchBand = 0.08726646f;
        static RE::FormID current = 0;

        struct Candidate {
            const RimMarkerSource::Entry* entry;
            float offset;
            float dist;
        };
        std::vector<Candidate> inCone;
        float smallest = kViewConeHalf;
        const auto consider = [&](const RimMarkerSource::Entry& e, float a_maxDist, float a_drawnOffset) {
            if (e.name.empty()) return;
            const float dx = e.position.x - a_player.x;
            const float dy = e.position.y - a_player.y;
            const float dist = std::hypot(dx, dy);
            if (dist >= a_maxDist) return;
            const float offset = std::abs(std::remainder(std::atan2(dx, dy) + a_drawnOffset - a_cameraAngle, 6.2831853f));
            if (offset > kViewConeHalf) return;
            inCone.push_back({ &e, offset, dist });
            smallest = (std::min)(smallest, offset);
        };
        for (const auto& e : a_entries) {  // Past range: faded to nothing on the radar
            const auto it = s_rimOffsets.find(e.formID);
            consider(e, a_range, it != s_rimOffsets.end() ? it->second : 0.0f);
        }
        for (const auto* e : a_priority) {
            if (e) consider(*e, (std::numeric_limits<float>::max)(), 0.0f);
        }
        for (const auto* e : a_nearDoors) {
            if (e) consider(*e, EntityMarkerSource::kEntityRevealRadius, 0.0f);
        }

        const Candidate* best = nullptr;
        const Candidate* held = nullptr;
        for (const auto& c : inCone) {
            if (c.entry->formID == current) held = &c;
            if (c.offset > smallest + kTieBand) continue;
            if (!best || (c.entry->priority && !best->entry->priority) ||
                (c.entry->priority == best->entry->priority && c.dist < best->dist)) {
                best = &c;
            }
        }
        if (!best) return nullptr;
        if (held && held->offset <= best->offset + kSwitchBand &&
            (held->entry->priority || !best->entry->priority)) {
            return held->entry;
        }
        current = best->entry->formID;
        return best->entry;
    }

    struct NearbyCandidate {
        RE::FormID id;
        RE::NiPoint3 position;
        std::string name;
        const EntityMarkerSource::EntityMarker* entity;
        bool dimmed;
    };
    constexpr float kNearbyLabelUnits = 1050.0f;

    const NearbyCandidate* PickLookAtNearby(const std::vector<NearbyCandidate>& a_candidates,
                                            const RE::NiPoint3& a_player, float a_cameraAngle,
                                            RE::FormID& a_current) {
        constexpr float kTieBand = 0.05235988f;
        constexpr float kSwitchBand = 0.08726646f;
        RE::FormID& current = a_current;

        struct Candidate {
            const NearbyCandidate* entry;
            float offset;
            float dist;
        };
        std::vector<Candidate> inCone;
        float smallest = kViewConeHalf;
        for (const auto& c : a_candidates) {
            const float dx = c.position.x - a_player.x;
            const float dy = c.position.y - a_player.y;
            const float offset = std::abs(std::remainder(std::atan2(dx, dy) - a_cameraAngle, 6.2831853f));
            if (offset > kViewConeHalf) continue;
            inCone.push_back({ &c, offset, std::hypot(dx, dy) });
            smallest = (std::min)(smallest, offset);
        }

        const Candidate* best = nullptr;
        const Candidate* held = nullptr;
        for (const auto& c : inCone) {
            if (c.entry->id == current) held = &c;
            if (c.offset > smallest + kTieBand) continue;
            if (!best || c.dist < best->dist) best = &c;
        }
        if (!best) return nullptr;
        if (held && held->offset <= best->offset + kSwitchBand) return held->entry;
        current = best->entry->id;
        return best->entry;
    }

    template <class Map>
    const typename Map::mapped_type* PickLookAtEnemy(const Map& a_ghosts, const RE::NiPoint3& a_player,
                                                      float a_cameraAngle) {
        constexpr float kTieBand = 0.05235988f;
        constexpr float kSwitchBand = 0.08726646f;
        static RE::FormID current = 0;

        struct Candidate {
            RE::FormID id;
            const typename Map::mapped_type* ghost;
            float offset;
            float dist;
        };
        std::vector<Candidate> inCone;
        float smallest = kViewConeHalf;
        for (const auto& [id, g] : a_ghosts) {
            if (g.allegiance != ActorMarkerSource::ActorMarker::Allegiance::Hostile) continue;
            if (g.frozen || g.alpha <= 0.0f || g.name.empty()) continue;
            const float dx = g.position.x - a_player.x;
            const float dy = g.position.y - a_player.y;
            const float offset = std::abs(std::remainder(std::atan2(dx, dy) - a_cameraAngle, 6.2831853f));
            if (offset > kViewConeHalf) continue;
            inCone.push_back({ id, &g, offset, std::hypot(dx, dy) });
            smallest = (std::min)(smallest, offset);
        }

        const Candidate* best = nullptr;
        const Candidate* held = nullptr;
        for (const auto& c : inCone) {
            if (c.id == current) held = &c;
            if (c.offset > smallest + kTieBand) continue;
            if (!best || (c.ghost->engaged && !best->ghost->engaged) ||
                (c.ghost->engaged == best->ghost->engaged && c.dist < best->dist)) {
                best = &c;
            }
        }
        if (!best) return nullptr;
        if (held && held->offset <= best->offset + kSwitchBand &&
            (held->ghost->engaged || !best->ghost->engaged)) {
            return held->ghost;
        }
        current = best->id;
        return best->ghost;
    }

    std::string TruncateUtf8(const std::string& a_text, std::size_t a_maxBytes) {
        if (a_text.size() <= a_maxBytes) return a_text;
        std::size_t cut = a_maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(a_text[cut]) & 0xC0) == 0x80) --cut;
        return a_text.substr(0, cut) + "...";
    }

    struct InspectTarget {
        enum class Kind : std::uint8_t { Quest, Door, Pin, Location, Destination, Item };
        Kind kind;
        std::uint32_t markerID = 0;
        bool isDestination = false;
        ImVec2 screen;
    };

    struct FollowedQuest {
        RE::FormID refID = 0;
        RE::FormID spaceID = 0;
        float missingSeconds = 0.0f;
    };
    FollowedQuest s_followedQuest;

    void FollowQuestDestination(const std::vector<HUDMarkerHook::QuestMarker>& a_quests, RE::FormID a_spaceID) {
        constexpr float kMissingLimit = 3.0f;
        constexpr float kMoveStep = 300.0f;
        if (s_followedQuest.refID == 0) return;
        auto* markers = MarkerManager::GetSingleton();
        const auto dest = markers->GetVanillaDestination();
        if (!dest.active || dest.sourceFormID != s_followedQuest.refID) {
            s_followedQuest = {};
            return;
        }
        if (a_spaceID != s_followedQuest.spaceID) return;

        const auto it = std::ranges::find(a_quests, s_followedQuest.refID, &HUDMarkerHook::QuestMarker::refID);
        if (it == a_quests.end()) {
            s_followedQuest.missingSeconds += (std::min)(ImGui::GetIO().DeltaTime, 0.1f);
            if (s_followedQuest.missingSeconds < kMissingLimit) return;
            logger::info("[InspectRoute] quest marker {:08X} is gone, destination cleared", s_followedQuest.refID);
            markers->RemoveVanillaDestination();
            s_followedQuest = {};
            return;
        }
        s_followedQuest.missingSeconds = 0.0f;
        if (it->position.GetDistance(dest.position) < kMoveStep) return;
        markers->SetVanillaDestination(dest.name, dest.sourceFormID, dest.worldSpaceID, dest.cellID,
                                       it->position, dest.fromLocalDoor);
    }

    std::string QuestMarkerName(const std::vector<ActiveQuestRow>& a_rows, RE::FormID a_refID) {
        std::string misc;
        for (const auto& row : a_rows) {
            if (a_refID == 0 || std::ranges::find(row.compassRefIDs, a_refID) == row.compassRefIDs.end()) continue;
            if (!row.name.empty()) return TruncateUtf8(row.name, 48);
            if (misc.empty()) misc = TruncateUtf8(row.objectiveText, 48);
        }
        return misc;
    }

    void ToggleInspectRoute(const InspectTarget& a_target, const NearbyCandidate& a_item,
                            RE::FormID a_worldSpaceID, RE::FormID a_cellID) {
        using Kind = InspectTarget::Kind;
        auto* markers = MarkerManager::GetSingleton();
        logger::info("[InspectRoute] {} '{}' id={:08X} kind={} ws={:08X} cell={:08X} pos=({:.0f}, {:.0f}, {:.0f})",
                     a_target.isDestination ? "clear" : "set", a_item.name, a_item.id,
                     static_cast<int>(a_target.kind), a_worldSpaceID, a_cellID,
                     a_item.position.x, a_item.position.y, a_item.position.z);
        s_followedQuest = {};
        if (a_target.isDestination) {
            markers->ClearDestination();
            return;
        }
        if (a_target.kind == Kind::Pin) {
            markers->SetDestination(a_target.markerID, true);
            return;
        }
        const bool asLocalDoor = a_target.kind != Kind::Location;
        if (!markers->SetVanillaDestination(a_item.name, a_item.id, a_worldSpaceID, a_cellID,
                                            a_item.position, asLocalDoor)) return;
        if (a_target.kind == Kind::Quest) {
            s_followedQuest = { a_item.id, a_worldSpaceID ? a_worldSpaceID : a_cellID, 0.0f };
        }
    }

    bool s_controllerHints = false;

    std::string InspectKeyLabel(std::int32_t a_key, std::int32_t a_modifier, std::int32_t a_button) {
        if (s_controllerHints) {
            return a_button >= 266 ? std::string(InputHandler::DIKToKeyName(a_button)) : std::string();
        }
        return a_key >= 1 ? InputHandler::FormatHotkeyWithModifier(a_key, a_modifier) : std::string();
    }

    std::string InspectZoomHint() {
        if (!s_controllerHints) {
            return LocalizationManager::Format("Navigation.ZoomHint", LocalizationManager::Get("Navigation.MouseWheel"));
        }
        const auto* settings = Settings::GetSingleton();
        const auto buttonName = [](std::int32_t a_button) {
            return a_button >= 266 ? std::string(InputHandler::DIKToKeyName(a_button)) : std::string();
        };
        std::string buttons = buttonName(settings->controllerInspectZoomInButton);
        const std::string zoomOut = buttonName(settings->controllerInspectZoomOutButton);
        if (!buttons.empty() && !zoomOut.empty()) buttons += " / ";
        buttons += zoomOut;
        return buttons.empty() ? std::string() : LocalizationManager::Format("Navigation.ZoomHint", buttons);
    }

    std::string InspectRouteHint(bool a_isDestination) {
        const auto* settings = Settings::GetSingleton();
        const std::string routeKey = InspectKeyLabel(settings->navInspectRouteKey, settings->navInspectRouteModifier,
                                                     settings->controllerInspectRouteButton);
        if (routeKey.empty()) return {};
        return LocalizationManager::Format(a_isDestination ? "Navigation.ClearRouteHint" : "Navigation.RouteHint", routeKey);
    }

    using InspectView = MinimapRenderer::InspectView;

    std::string InspectViewName(InspectView a_view) {
        switch (a_view) {
            case InspectView::Containers:  return LocalizationManager::Get("Navigation.ViewContainers");
            case InspectView::Loot:        return LocalizationManager::Get("Navigation.ViewLoot");
            case InspectView::Corpses:     return LocalizationManager::Get("Navigation.ViewCorpses");
            case InspectView::Ingredients: return LocalizationManager::Get("Navigation.ViewIngredients");
            case InspectView::People:      return LocalizationManager::Get("Navigation.ViewPeople");
            default:                       return LocalizationManager::Get("Navigation.ViewDefault");
        }
    }

    bool IsInViewCategory(InspectView a_view, EntityMarkerSource::Category a_category) {
        using Cat = EntityMarkerSource::Category;
        switch (a_view) {
            case InspectView::Containers:  return a_category == Cat::Container;
            case InspectView::Loot:        return a_category == Cat::LooseLoot;
            case InspectView::Corpses:     return a_category == Cat::Corpse;
            case InspectView::Ingredients: return a_category == Cat::Ingredient;
            default:                       return false;
        }
    }

    std::string LockText(RE::FormID a_formID) {
        const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_formID);
        if (!ref) return {};
        switch (ref->GetLockLevel()) {
            case RE::LOCK_LEVEL::kVeryEasy:    return LocalizationManager::Get("Navigation.DetailLockNovice");
            case RE::LOCK_LEVEL::kEasy:        return LocalizationManager::Get("Navigation.DetailLockApprentice");
            case RE::LOCK_LEVEL::kAverage:     return LocalizationManager::Get("Navigation.DetailLockAdept");
            case RE::LOCK_LEVEL::kHard:        return LocalizationManager::Get("Navigation.DetailLockExpert");
            case RE::LOCK_LEVEL::kVeryHard:    return LocalizationManager::Get("Navigation.DetailLockMaster");
            case RE::LOCK_LEVEL::kRequiresKey: return LocalizationManager::Get("Navigation.DetailLockKey");
            default:                           return {};
        }
    }

    std::string InspectItemDetail(const EntityMarkerSource::EntityMarker& a_entity) {
        using Cat = EntityMarkerSource::Category;
        using Sub = EntityMarkerSource::SubCategory;
        if (a_entity.category == Cat::Container || a_entity.category == Cat::Corpse) {
            if (a_entity.category == Cat::Container) {
                auto lock = LockText(a_entity.formID);
                if (!lock.empty()) return lock;
            }
            const bool searched = LootBeamRenderer::GetHolderLoot(a_entity.formID) == LootBeamRenderer::HolderLoot::Searched;
            return LocalizationManager::Get(searched ? "Navigation.DetailSearched" : "Navigation.DetailNotOpened");
        }
        switch (a_entity.subCategory) {
            case Sub::LootWeapon:    return LocalizationManager::Get("Navigation.DetailWeapon");
            case Sub::LootAmmo:      return LocalizationManager::Get("Navigation.DetailAmmo");
            case Sub::LootArmor:     return LocalizationManager::Get("Navigation.DetailArmor");
            case Sub::LootGold:
            case Sub::LootCoinPurse: return LocalizationManager::Get("Navigation.DetailGold");
            case Sub::LootKey:       return LocalizationManager::Get("Navigation.DetailKey");
            case Sub::LootPotion:    return LocalizationManager::Get("Navigation.DetailPotion");
            case Sub::LootFood:      return LocalizationManager::Get("Navigation.DetailFood");
            case Sub::LootDrink:     return LocalizationManager::Get("Navigation.DetailDrink");
            case Sub::LootBook:      return LocalizationManager::Get("Navigation.DetailBook");
            case Sub::LootSpellTome: return LocalizationManager::Get("Navigation.DetailSpellTome");
            case Sub::LootSoulGem:   return LocalizationManager::Get("Navigation.DetailSoulGem");
            case Sub::LootScroll:    return LocalizationManager::Get("Navigation.DetailScroll");
            case Sub::LootOreVein:   return LocalizationManager::Get("Navigation.DetailOreVein");
            case Sub::IngrLoose:     return LocalizationManager::Get("Navigation.DetailIngredient");
            case Sub::IngrPlant:     return LocalizationManager::Get("Navigation.DetailPlant");
            default:                 return {};
        }
    }

    std::string AllegianceText(ActorMarkerSource::ActorMarker::Allegiance a_allegiance) {
        using Al = ActorMarkerSource::ActorMarker::Allegiance;
        switch (a_allegiance) {
            case Al::Ally:    return LocalizationManager::Get("Navigation.DetailAlly");
            case Al::Hostile: return LocalizationManager::Get("Navigation.DetailHostile");
            case Al::Animal:  return LocalizationManager::Get("Navigation.DetailWildlife");
            default:          return LocalizationManager::Get("Navigation.DetailNeutral");
        }
    }

    struct InspectViewHint {
        std::string name;
        std::string key;
    };

    float DrawInspectViewHeader(ImDrawList* dl, const std::string& a_title, const InspectViewHint& a_previous,
                                const InspectViewHint& a_next, float a_centerX, float a_top, float a_alpha) {
        const auto* settings = Settings::GetSingleton();
        ImFont* titleFont = FontManager::GetSingleton()->GetHeadingFont();
        if (!titleFont) titleFont = ImGui::GetFont();
        ImFont* bodyFont = ImGui::GetFont();
        const float titleSize = titleFont->LegacySize * UIScale::Font() * settings->titleScale;
        const float bodySize = bodyFont->LegacySize * UIScale::Font() * settings->bodyScale;
        const auto titleWidth = [&](const std::string& a_text) {
            return titleFont->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, a_text.c_str()).x;
        };
        const auto bodyWidth = [&](const std::string& a_text) {
            return bodyFont->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, a_text.c_str()).x;
        };

        constexpr int kWidestCount = 88;
        float titleW = titleWidth(a_title);
        float nameW = 0.0f;
        for (int i = 0; i < static_cast<int>(InspectView::Count); ++i) {
            const std::string name = InspectViewName(static_cast<InspectView>(i));
            titleW = (std::max)(titleW, titleWidth(LocalizationManager::Format("Navigation.ViewCount", name, kWidestCount)));
            nameW = (std::max)(nameW, bodyWidth(name));
        }
        const std::string previousKey = a_previous.key.empty() ? std::string() : "[" + a_previous.key + "]";
        const std::string nextKey = a_next.key.empty() ? std::string() : "[" + a_next.key + "]";
        const float keyW = (std::max)(bodyWidth(previousKey), bodyWidth(nextKey));
        const float keyGap = UIScale::Px(6.0f);
        const float sideGap = UIScale::Px(18.0f);

        const float pad = UIScale::Px(6.0f);
        const float bottom = a_top + pad * 2.0f + titleSize;
        const float titleHalf = titleW * 0.5f;
        const float solidHalf = titleHalf + sideGap + nameW + keyGap + keyW;
        const float clearHalf = solidHalf + UIScale::Px(60.0f);
        const ImU32 solid = FadeCol(IM_COL32(10, 9, 7, 208), a_alpha);
        const ImU32 clear = FadeCol(IM_COL32(10, 9, 7, 0), a_alpha);
        dl->AddRectFilledMultiColor(ImVec2(a_centerX - clearHalf, a_top), ImVec2(a_centerX - solidHalf, bottom),
                                    clear, solid, solid, clear);
        dl->AddRectFilled(ImVec2(a_centerX - solidHalf, a_top), ImVec2(a_centerX + solidHalf, bottom), solid);
        dl->AddRectFilledMultiColor(ImVec2(a_centerX + solidHalf, a_top), ImVec2(a_centerX + clearHalf, bottom),
                                    solid, clear, clear, solid);

        constexpr float kNoTracking = 0.0f;
        DrawBannerText(dl, titleFont, titleSize, ImVec2(a_centerX - titleWidth(a_title) * 0.5f, a_top + pad),
                       a_title.c_str(), kNoTracking, MapTheme::kHeaderText, a_alpha);
        const float sideY = a_top + pad + (titleSize - bodySize) * 0.5f;
        const auto sideText = [&](float a_x, const std::string& a_text, ImU32 a_color) {
            DrawBannerText(dl, bodyFont, bodySize, ImVec2(a_x, sideY), a_text.c_str(), kNoTracking, a_color, a_alpha);
        };
        if (!a_previous.name.empty()) {
            const float nameX = a_centerX - titleHalf - sideGap - bodyWidth(a_previous.name);
            sideText(nameX, a_previous.name, MapTheme::kMutedText);
            sideText(nameX - keyGap - bodyWidth(previousKey), previousKey, MapTheme::kBodyTextHover);
        }
        if (!a_next.name.empty()) {
            const float nameX = a_centerX + titleHalf + sideGap;
            sideText(nameX, a_next.name, MapTheme::kMutedText);
            sideText(nameX + bodyWidth(a_next.name) + keyGap, nextKey, MapTheme::kBodyTextHover);
        }
        return bottom;
    }

    void DrawInspectTarget(ImDrawList* dl, const InspectTarget& a_target, const std::string& a_name,
                           const std::string& hint, ImVec2 a_min, ImVec2 a_max, float a_alpha) {
        const auto* settings = Settings::GetSingleton();
        ImFont* font = ImGui::GetFont();
        const float titleSize = font->LegacySize * UIScale::Font() * settings->titleScale;
        const float bodySize = font->LegacySize * UIScale::Font() * settings->bodyScale;

        const auto iconSize = a_target.kind == InspectTarget::Kind::Item
            ? settings->navInspectEntityIconSize
            : (std::max)(settings->navInspectPinSize, settings->navInspectDoorIconSize);
        const float radius = UIScale::Px(iconSize * 0.5f + 5.0f);
        const float gap = radius + UIScale::Px(8.0f);
        const float textW = (std::max)(font->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, a_name.c_str()).x,
                                       font->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, hint.c_str()).x);
        const float stripW = textW + UIScale::Px(48.0f);
        const float pad = UIScale::Px(5.0f);
        const float height = titleSize + bodySize + pad * 2.0f;
        const bool left = a_target.screen.x + gap + stripW > a_max.x;
        const float nearX = a_target.screen.x + (left ? -gap : gap);
        const float farX = nearX + (left ? -stripW : stripW);
        const float top = std::clamp(a_target.screen.y - height * 0.5f, a_min.y, (std::max)(a_min.y, a_max.y - height));

        const ImU32 solid = FadeCol(IM_COL32(10, 9, 7, 225), a_alpha);
        const ImU32 clear = FadeCol(IM_COL32(10, 9, 7, 0), a_alpha);
        dl->AddRectFilledMultiColor(ImVec2((std::min)(nearX, farX), top), ImVec2((std::max)(nearX, farX), top + height),
                                    left ? clear : solid, left ? solid : clear, left ? solid : clear, left ? clear : solid);
        dl->AddCircle(a_target.screen, radius, FadeCol(IM_COL32(0, 0, 0, 170), a_alpha), 0, UIScale::Px(4.0f));
        dl->AddCircle(a_target.screen, radius, FadeCol(MapTheme::kHeaderText, a_alpha), 0, UIScale::Px(2.0f));

        const auto textX = [&](float a_size, const std::string& a_text) {
            if (!left) return nearX + UIScale::Px(6.0f);
            return nearX - UIScale::Px(6.0f) - font->CalcTextSizeA(a_size, FLT_MAX, 0.0f, a_text.c_str()).x;
        };
        constexpr float kNoTracking = 0.0f;
        DrawBannerText(dl, font, titleSize, ImVec2(textX(titleSize, a_name), top + pad), a_name.c_str(),
                       kNoTracking, MapTheme::kBodyTextHover, a_alpha);
        DrawBannerText(dl, font, bodySize, ImVec2(textX(bodySize, hint), top + pad + titleSize), hint.c_str(),
                       kNoTracking, MapTheme::kMutedText, a_alpha);
    }

    constexpr RE::FormID kDestinationFocusId = 0xFFFFFFFF;

    struct RimFocusAnim {
        RE::FormID current = 0;
        RE::FormID previous = 0;
        float currentT = 0.0f;
        float previousT = 0.0f;

        void Update(RE::FormID a_focus, float a_dt) {
            constexpr float kRampSeconds = 0.15f;
            if (a_focus != current) {
                previous = current;
                previousT = currentT;
                current = a_focus;
                currentT = 0.0f;
            }
            currentT = (std::min)(1.0f, currentT + a_dt / kRampSeconds);
            previousT = (std::max)(0.0f, previousT - a_dt / kRampSeconds);
        }

        float For(RE::FormID a_id) const {
            if (a_id == current) return currentT;
            return a_id == previous ? previousT : 0.0f;
        }
    };

    struct LabelRow {
        std::string title;
        std::string description;
        ID3D11ShaderResourceView* icon = nullptr;
        ImU32 iconTint = IM_COL32(255, 255, 255, 0);
        bool dimmed = false;
        bool sentence = false;
        bool moreCount = false;
    };

    struct RadarLabel {
        RE::FormID id = 0;
        std::string name;
        std::vector<LabelRow> rows;
        float alpha = 0.0f;

        bool Empty() const { return rows.empty() || rows.front().title.empty(); }

        void Update(RE::FormID a_id, const std::string& a_name, std::vector<LabelRow> a_rows, float a_dt) {
            constexpr float kFadeOutSeconds = 0.12f;
            constexpr float kFadeInSeconds = 0.18f;
            if (a_id != id || a_name != name) {
                alpha = Empty() ? 0.0f : alpha - a_dt / kFadeOutSeconds;
                if (alpha > 0.0f) return;
                alpha = 0.0f;
                id = a_id;
                name = a_name;
            } else {
                alpha = (std::min)(1.0f, alpha + a_dt / kFadeInSeconds);
            }
            rows = std::move(a_rows);
        }
    };

    struct LabelStackPlace {
        float centerX;
        float radarTop;
        float radarBottom;
        float maxTitleWidth;
        ImVec2 display;
    };

    struct RadarOutline {
        CardSurface::Shape shape;
        float rounding = -1.0f;

        const CardSurface::Shape& Keep(ImVec2 a_min, ImVec2 a_max, float a_rounding, float a_scale) {
            const bool same = rounding == a_rounding && shape.scale == a_scale && shape.min.x == a_min.x &&
                              shape.min.y == a_min.y && shape.max.x == a_max.x && shape.max.y == a_max.y;
            if (!same) Build(a_min, a_max, a_rounding, a_scale);
            return shape;
        }

    private:
        void Add(ImVec2 a_point, ImVec2 a_outward) {
            const float step = shape.points.empty() ? 0.0f
                : std::hypot(a_point.x - shape.points.back().x, a_point.y - shape.points.back().y) / shape.scale;
            shape.along.push_back(shape.along.empty() ? 0.0f : shape.along.back() + step);
            shape.points.push_back(a_point);
            shape.outward.push_back(a_outward);
        }

        void Build(ImVec2 a_min, ImVec2 a_max, float a_rounding, float a_scale) {
            constexpr int kArcSteps = 32;
            constexpr int kSideSteps = 24;
            shape = {};
            shape.min = shape.outlineMin = a_min;
            shape.max = shape.outlineMax = a_max;
            shape.scale = a_scale;
            rounding = a_rounding;
            const float r = a_rounding;
            const bool circle = a_max.x - a_min.x - 2.0f * r < 1.0f;
            const ImVec2 corners[4] = { { a_min.x + r, a_min.y + r }, { a_max.x - r, a_min.y + r },
                                        { a_max.x - r, a_max.y - r }, { a_min.x + r, a_max.y - r } };
            const ImVec2 sides[4] = { { 0.0f, -1.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f }, { -1.0f, 0.0f } };
            for (int c = 0; c < 4; ++c) {
                for (int s = 0; s < kArcSteps; ++s) {
                    const float angle = IM_PI + 0.5f * IM_PI * (static_cast<float>(c) + static_cast<float>(s) / kArcSteps);
                    const ImVec2 out(std::cos(angle), std::sin(angle));
                    Add(ImVec2(corners[c].x + out.x * r, corners[c].y + out.y * r), out);
                }
                if (circle) continue;
                const ImVec2 out = sides[c];
                const ImVec2 from = corners[c], to = corners[(c + 1) % 4];
                for (int s = 0; s < kSideSteps; ++s) {
                    const float t = static_cast<float>(s) / kSideSteps;
                    Add(ImVec2(from.x + (to.x - from.x) * t + out.x * r, from.y + (to.y - from.y) * t + out.y * r), out);
                }
            }
        }
    };

    void DrawGildedRing(ImDrawList* a_dl, const CardSurface::Shape& a_inner, const CardSurface::Shape& a_outer, ImU32 a_color, float a_alpha) {
        const ImVec4 user = ImGui::ColorConvertU32ToFloat4(a_color);
        const float height = (std::max)(1.0f, a_outer.max.y - a_outer.min.y);
        const auto grain = reinterpret_cast<ImTextureID>(TextureManager::GetIconByName("card_grain"));
        const std::size_t count = a_outer.points.size();
        CardSurface::Line inner, outer;
        inner.Resize(count);
        outer.Resize(count);
        inner.points = a_inner.points;
        outer.points = a_outer.points;
        const auto paint = [&](const auto& a_colorAt) {
            for (std::size_t i = 0; i < count; ++i) {
                inner.colours[i] = ImGui::ColorConvertFloat4ToU32(a_colorAt((inner.points[i].y - a_outer.min.y) / height));
                outer.colours[i] = ImGui::ColorConvertFloat4ToU32(a_colorAt((outer.points[i].y - a_outer.min.y) / height));
            }
        };
        const auto surface = [&](float a_down) {
            constexpr float kTopLight = 0.085f;
            const float light = kTopLight * (1.0f - a_down);
            return ImVec4((std::min)(1.0f, user.x + light), (std::min)(1.0f, user.y + light * 0.85f), (std::min)(1.0f, user.z + light * 0.6f), user.w);
        };
        if (grain) {
            paint([&](float a_down) { return CardSurface::SplitTone(surface(a_down)).fill; });
            CardSurface::DrawPlainBand(a_dl, inner, outer, true);
            paint([&](float a_down) { return CardSurface::SplitTone(surface(a_down)).grain; });
            a_dl->PushTexture(ImTextureRef(grain));
            CardSurface::DrawBand(a_dl, inner, outer, true, [&](ImVec2 a_pos) {
                return ImVec2((a_pos.x - a_outer.min.x) / (std::max)(1.0f, a_outer.max.x - a_outer.min.x), (a_pos.y - a_outer.min.y) / height);
            });
            a_dl->PopTexture();
        } else {
            paint(surface);
            CardSurface::DrawPlainBand(a_dl, inner, outer, true);
        }
        const ImVec4 gold = ImGui::ColorConvertU32ToFloat4(Settings::GetSingleton()->PanelGoldCol());
        paint([&](float a_down) {
            constexpr float kReach = 0.35f;
            const float away = a_down / kReach;
            return ImVec4(gold.x * 0.75f, gold.y * 0.60f, gold.z * 0.35f, 0.32f * a_alpha * std::exp(-away * away));
        });
        CardSurface::DrawPlainBand(a_dl, inner, outer, true);
    }

    void DrawRadarLabelCard(ImDrawList* a_dl, ImVec2 a_min, ImVec2 a_max, float a_alpha) {
        const auto* settings = Settings::GetSingleton();
        const PanelStyle::Look look{ Settings::PanelBg::Gilded, Settings::CollapsedStyle::Default, settings->BgCol(), settings->PanelGoldCol(), nullptr };
        PanelStyle::DrawOpenCard(a_dl, look, a_min, a_max, a_alpha, UIScale::Master());
    }

    void DrawLabelStack(ImDrawList* dl, const std::vector<LabelRow>& a_rows, const LabelStackPlace& a_place,
                        float a_labelScale, ImU32 a_titleColor, float a_alpha) {
        ImFont* headingFont = FontManager::GetSingleton()->GetHeadingFont();
        if (!headingFont) headingFont = ImGui::GetFont();
        ImFont* bodyFont = FontManager::GetSingleton()->GetBaseFont();
        if (!bodyFont) bodyFont = ImGui::GetFont();

        constexpr float kMinIconLabelScale = 0.85f;
        const float iconBase = headingFont->LegacySize * UIScale::Font() * (std::max)(a_labelScale, kMinIconLabelScale);
        const float bodySize = bodyFont->LegacySize * UIScale::Font() * a_labelScale;
        const float ruleGap = UIScale::Px(3.0f);
        const float rowGap = UIScale::Px(8.0f);
        const bool gilded = Settings::GetSingleton()->navGlanceLabelGilded;
        const bool singleLine = a_rows.size() == 1 && a_rows.front().description.empty();

        struct Measured {
            const LabelRow* row;
            ImFont* font;
            float titleSize;
            float tracking;
            std::string title;
            float titleW;
            ImVec2 desc;
            float textMid;
            float iconBox;
            float iconW;
            float iconOverhang;
            float height;
            float gapAbove;
        };
        std::vector<Measured> measured;
        measured.reserve(a_rows.size());
        float iconColumn = 0.0f;
        float textW = 0.0f;
        float totalH = 0.0f;
        for (const auto& row : a_rows) {
            Measured m{};
            m.row = &row;
            m.font = row.sentence ? bodyFont : headingFont;
            m.titleSize = row.sentence ? bodySize : headingFont->LegacySize * UIScale::Font() * a_labelScale;
            m.tracking = row.sentence ? 0.0f : m.titleSize * 0.08f;
            const auto lines = WrapBannerLines(m.font, m.titleSize, row.title, m.tracking, a_place.maxTitleWidth);
            m.title = lines.size() > 1 ? lines.front() + "..." : lines.front();
            m.titleW = TrackedTextWidth(m.font, m.titleSize, m.title.c_str(), m.tracking);
            if (!row.description.empty()) {
                m.desc = bodyFont->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, row.description.c_str());
            }
            m.textMid = m.titleSize * 0.5f;
            ImFontBaked* baked = m.font->GetFontBaked(m.titleSize);
            if (const ImFontGlyph* cap = baked->FindGlyph('H')) {
                float top = cap->Y0;
                if (row.sentence) {
                    if (const ImFontGlyph* smallX = baked->FindGlyph('x')) top = (cap->Y0 + smallX->Y0) * 0.5f;
                }
                m.textMid = (top + cap->Y1) * 0.5f * (m.titleSize / baked->Size);
            }
            float iconBottom = 0.0f;
            float halfIcon = 0.0f;
            if (row.icon) {
                constexpr float kChestArea = 0.65f;
                constexpr float kMaxGrow = 1.4f;
                const auto art = TextureManager::GetArtSize(row.icon);
                const float area = (std::max)(0.01f, art.width * art.height);
                m.iconBox = iconBase * std::clamp(std::sqrt(kChestArea / area), 1.0f, kMaxGrow);
                m.iconW = m.iconBox * art.width;
                halfIcon = m.iconBox * art.height * 0.5f;
                m.iconOverhang = (std::max)(0.0f, halfIcon - m.textMid);
                iconBottom = m.textMid + halfIcon;
            }
            const bool ruled = measured.empty();
            const float underTitle = ruled ? ruleGap * 2.0f + 1.0f : UIScale::Px(1.0f);
            m.height = m.iconOverhang + (std::max)(m.titleSize + underTitle + m.desc.y, iconBottom);
            if (gilded && singleLine) {
                const float half = (std::max)({ m.textMid, m.titleSize - m.textMid, halfIcon });
                m.iconOverhang = half - m.textMid;
                m.height = half * 2.0f;
            }
            iconColumn = (std::max)(iconColumn, m.iconW);
            textW = (std::max)({ textW, m.titleW, m.desc.x });
            m.gapAbove = measured.empty() ? 0.0f : row.moreCount ? rowGap * 0.5f : rowGap;
            totalH += m.gapAbove + m.height;
            measured.push_back(std::move(m));
        }

        const float iconGap = iconColumn > 0.0f ? UIScale::Px(7.0f) : 0.0f;
        const float totalW = iconColumn + iconGap + textW;
        const float padX = gilded ? UIScale::Px(14.0f) : 0.0f;
        const float padY = gilded ? UIScale::Px(10.0f) : 0.0f;
        const float left = std::floor(std::clamp(a_place.centerX - totalW * 0.5f, padX, (std::max)(padX, a_place.display.x - totalW - padX)));
        const float textX = std::round(left + iconColumn + iconGap);

        float y = a_place.radarBottom + padY;
        if (y + totalH + padY > a_place.display.y) y = a_place.radarTop - totalH - padY;
        if (gilded) {
            DrawRadarLabelCard(dl, ImVec2(left - padX, std::floor(y - padY)),
                               ImVec2(std::ceil(left + totalW + padX), std::ceil(y + totalH + padY)), a_alpha);
        }
        for (std::size_t i = 0; i < measured.size(); ++i) {
            const auto& m = measured[i];
            y += m.gapAbove;
            const float titleY = y + m.iconOverhang;
            if (m.row->icon) {
                const auto rect = MapDraw::SnapIconRect(left + iconColumn * 0.5f, titleY + m.textMid, m.iconBox);
                MapDraw::DrawPin(dl, (rect.min.x + rect.max.x) * 0.5f, (rect.min.y + rect.max.y) * 0.5f,
                                 0.0f, 1u, m.row->icon, (rect.max.x - rect.min.x) / 32.0f, m.row->iconTint,
                                 a_alpha * (m.row->dimmed ? 0.5f : 1.0f), UIScale::Master(),
                                 /*customPin=*/false);
            }
            DrawBannerText(dl, m.font, m.titleSize, ImVec2(textX, std::round(titleY)), m.title.c_str(),
                           m.tracking, m.row->moreCount ? MapTheme::kBodyText : a_titleColor,
                           a_alpha * (m.row->moreCount ? 0.75f : 1.0f));
            float descY = titleY + m.titleSize + UIScale::Px(1.0f);
            if (i == 0) {
                const float ruleY = titleY + m.titleSize + ruleGap;
                if (gilded) {
                    if (!singleLine) {
                        CardSurface::DrawBrushRule(dl, textX, left + totalW, ruleY,
                                                   MapDraw::WithAlpha(Settings::GetSingleton()->PanelGoldCol(), a_alpha), UIScale::Master());
                    }
                } else if (singleLine) {
                    DrawFadingRule(dl, left + totalW * 0.5f, ruleY, totalW + UIScale::Px(40.0f), a_titleColor, a_alpha);
                } else {
                    DrawRightFadingRule(dl, textX, ruleY, textW + UIScale::Px(20.0f), a_titleColor, a_alpha);
                }
                descY = ruleY + 1.0f + ruleGap;
            }
            if (!m.row->description.empty()) {
                float lineY = descY;
                std::size_t start = 0;
                const std::string& text = m.row->description;
                while (start <= text.size()) {
                    std::size_t end = text.find('\n', start);
                    if (end == std::string::npos) end = text.size();
                    DrawBannerText(dl, bodyFont, bodySize, ImVec2(textX, std::round(lineY)),
                                   text.substr(start, end - start).c_str(), 0.0f, MapTheme::kBodyText, a_alpha);
                    lineY += bodySize;
                    start = end + 1;
                }
            }
            y += m.height;
        }
    }

    void DrawViewCone(ImDrawList* dl, const MapDraw::RoundedRectBoundary& a_boundary, float a_mapAngle,
                      float a_alpha = 1.0f) {
        // Screen polar angle of forward(sin a, -cos a) is a - pi/2.
        const float theta = a_mapAngle - 1.5707963f;
        const ImVec2 origin = a_boundary.center;
        constexpr float kGlanceConeReach = 0.75f;
        constexpr float kFadeStart = 0.55f;
        constexpr int kSamples = 16;
        const ImVec2 uv = ImGui::GetDrawListSharedData()->TexUvWhitePixel;
        const ImU32 fill = FadeCol(IM_COL32(255, 255, 255, 26), a_alpha);
        const ImU32 clear = IM_COL32(255, 255, 255, 0);
        // One vertex-colored mesh fades the fill without another texture or pass.
        dl->PrimReserve(kSamples * 9, 1 + (kSamples + 1) * 2);
        const unsigned int base = dl->_VtxCurrentIdx;
        dl->PrimWriteVtx(origin, uv, fill);
        ImVec2 edges[2][3]{};
        for (int i = 0; i <= kSamples; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSamples);
            const float angle = (theta - kViewConeHalf) + t * (2.0f * kViewConeHalf);
            const ImVec2 rim = a_boundary.RayIntersection(angle, UIScale::Px(4.0f));
            const ImVec2 outer(origin.x + (rim.x - origin.x) * kGlanceConeReach,
                               origin.y + (rim.y - origin.y) * kGlanceConeReach);
            const ImVec2 inner(origin.x + (outer.x - origin.x) * kFadeStart,
                               origin.y + (outer.y - origin.y) * kFadeStart);
            dl->PrimWriteVtx(inner, uv, fill);
            dl->PrimWriteVtx(outer, uv, clear);
            if (i == 0 || i == kSamples) {
                const int edge = i == 0 ? 0 : 1;
                edges[edge][0] = origin;
                edges[edge][1] = inner;
                edges[edge][2] = outer;
            }
        }
        for (int i = 0; i < kSamples; ++i) {
            const unsigned int innerIdx = base + 1 + i * 2;
            const unsigned int nextInnerIdx = innerIdx + 2;
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(innerIdx));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(nextInnerIdx));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(innerIdx));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(innerIdx + 1));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(nextInnerIdx + 1));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(innerIdx));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(nextInnerIdx + 1));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(nextInnerIdx));
        }
        const ImU32 edgeColors[3] = {
            FadeCol(IM_COL32(255, 255, 255, 60), a_alpha),
            FadeCol(IM_COL32(255, 255, 255, 60), a_alpha),
            clear
        };
        for (const auto& edge : edges) {
            MapDraw::PolylineVertexColored(dl, edge, edgeColors, 3, UIScale::Px(1.0f));
        }
    }

    // Off-radar hostile, by value: ghosts can be erased between frames. Glance only.
    struct ThreatPoint {
        RE::FormID id;
        float bearing;
        float weight;   // arcBlend * ghost alpha, what this enemy adds to a drawn arc
        float dist;
        bool engaged;
        bool held;      // arcBlend >= 0.5, the hysteresis input
        bool offRadar;  // false while an enemy that just entered the radar drains out of its arc
    };

    struct ThreatArc {
        float start;
        float end;
        float count;
        float nearest;
        float engaged;
        float maxWeight;
    };

    // Groups by bearing gap, picks which groups are arcs, and splits at the 90 degree cap.
    // Membership uses the current count, not arcBlend, so groups can leave the hold state.
    void BuildThreatArcs(std::vector<ThreatPoint>& a_points, float a_mergeAngle, int a_minEnemies,
                         std::unordered_set<RE::FormID>& a_members, std::vector<ThreatArc>& a_arcs) {
        constexpr float kTwoPi = 6.2831853f;
        constexpr float kMaxSpan = 1.5707963f;      // 90 deg
        constexpr float kChunkGap = 0.02617994f;    // 1.5 deg
        if (a_points.empty()) return;

        for (auto& p : a_points) {
            p.bearing = std::fmod(p.bearing, kTwoPi);
            if (p.bearing < 0.0f) p.bearing += kTwoPi;
        }
        std::sort(a_points.begin(), a_points.end(),
                  [](const ThreatPoint& a, const ThreatPoint& b) { return a.bearing < b.bearing; });

        // Start after the largest gap so no group straddles the wrap.
        std::size_t first = 0;
        float largest = a_points.front().bearing + kTwoPi - a_points.back().bearing;
        for (std::size_t i = 1; i < a_points.size(); ++i) {
            const float gap = a_points[i].bearing - a_points[i - 1].bearing;
            if (gap > largest) {
                largest = gap;
                first = i;
            }
        }
        std::rotate(a_points.begin(), a_points.begin() + static_cast<std::ptrdiff_t>(first), a_points.end());
        for (std::size_t i = 1; i < a_points.size(); ++i) {
            if (a_points[i].bearing < a_points[0].bearing) a_points[i].bearing += kTwoPi;
        }

        const float mergeHalf = a_mergeAngle * 0.5f;
        const auto halfOf = [&](const ThreatPoint& p) { return mergeHalf * p.weight; };
        std::size_t groupBegin = 0;
        while (groupBegin < a_points.size()) {
            std::size_t groupEnd = groupBegin + 1;
            while (groupEnd < a_points.size() &&
                   a_points[groupEnd].bearing - a_points[groupEnd - 1].bearing <= a_mergeAngle) {
                ++groupEnd;
            }

            int count = 0;
            bool held = false;
            for (std::size_t i = groupBegin; i < groupEnd; ++i) {
                if (!a_points[i].offRadar) continue;
                ++count;
                held = held || a_points[i].held;
            }
            if (count >= a_minEnemies || (held && count >= (std::max)(2, a_minEnemies - 1))) {
                for (std::size_t i = groupBegin; i < groupEnd; ++i) {
                    if (a_points[i].offRadar) a_members.insert(a_points[i].id);
                }
            }

            const std::size_t firstArc = a_arcs.size();
            std::size_t chunkBegin = groupBegin;
            while (chunkBegin < groupEnd) {
                const auto& lead = a_points[chunkBegin];
                const float start = lead.bearing - halfOf(lead);
                ThreatArc arc{ start, lead.bearing + halfOf(lead), 0.0f, FLT_MAX, 0.0f, 0.0f };
                std::size_t chunkEnd = chunkBegin;
                while (chunkEnd < groupEnd) {
                    const auto& p = a_points[chunkEnd];
                    const float end = p.bearing + halfOf(p);
                    if (chunkEnd > chunkBegin && end - start > kMaxSpan) break;
                    arc.end = (std::max)(arc.end, end);
                    arc.count += p.weight;
                    arc.nearest = (std::min)(arc.nearest, p.dist);
                    if (p.engaged) arc.engaged = (std::max)(arc.engaged, p.weight);
                    arc.maxWeight = (std::max)(arc.maxWeight, p.weight);
                    ++chunkEnd;
                }
                if (chunkBegin > groupBegin) {
                    // Trim the shared end against the previous chunk so overlap never doubles alpha.
                    const float mid = (a_points[chunkBegin - 1].bearing + lead.bearing) * 0.5f;
                    a_arcs.back().end = (std::min)(a_arcs.back().end, mid - kChunkGap);
                    arc.start = (std::max)(arc.start, mid + kChunkGap);
                }
                a_arcs.push_back(arc);
                chunkBegin = chunkEnd;
            }
            // Only after trims, since a trim writes through a_arcs.back().
            a_arcs.erase(std::remove_if(a_arcs.begin() + static_cast<std::ptrdiff_t>(firstArc), a_arcs.end(),
                                        [](const ThreatArc& a) { return a.maxWeight < 0.01f; }),
                         a_arcs.end());
            groupBegin = groupEnd;
        }
    }

    // RayIntersection follows circle, edge and corner alike, so there is no shape branch.
    // No pulse: DrawGlance already pulses the rim red in combat.
    void DrawThreatArcs(ImDrawList* dl, const MapDraw::RoundedRectBoundary& a_boundary,
                        const std::vector<ThreatArc>& a_arcs, float a_glanceRange, float a_hostileRange,
                        float a_trackExtent, float a_alpha) {
        constexpr float kSampleStep = 0.06981317f;  // 4 deg
        constexpr float kTaperBand = 0.35f;
        // Under about 30 deg the arc reads as a straight bar.
        constexpr float kMinSpan = 0.5235988f;
        constexpr float kInnerGlowAlpha = 0.35f;
        const ImVec2 uv = ImGui::GetDrawListSharedData()->TexUvWhitePixel;
        const float nearGlow = UIScale::Px(3.0f);
        const float farGlow = UIScale::Px(12.0f);
        for (const auto& arc : a_arcs) {
            if (arc.end <= arc.start) continue;
            const float mid = (arc.start + arc.end) * 0.5f;
            const float halfSpan = (std::max)((arc.end - arc.start) * 0.5f, kMinSpan * 0.5f * arc.maxWeight);
            const float arcStart = mid - halfSpan;
            const float span = 2.0f * halfSpan;

            const float proximity = 1.0f - std::clamp((arc.nearest - a_glanceRange) /
                (std::max)(1.0f, a_hostileRange - a_glanceRange), 0.0f, 1.0f);
            const float strength = std::clamp(0.35f + 0.12f * (arc.count - 1.0f) + 0.35f * proximity, 0.35f, 1.0f) *
                arc.maxWeight;
            const float thickness = UIScale::Px(std::clamp(1.5f + 0.25f * (arc.count - 1.0f), 2.0f, 3.0f));
            const float outerExtent = a_trackExtent - thickness * 0.5f;
            const ImU32 base = MapDraw::LerpColor(MapTheme::kActorHostileIdle, MapTheme::kActorHostile,
                                                  std::clamp(arc.engaged, 0.0f, 1.0f));
            const ImU32 clear = MapDraw::WithAlpha(base, 0.0f);

            const int samples = std::clamp(static_cast<int>(span / kSampleStep), 8, 24);
            dl->PrimReserve((samples - 1) * 18, samples * 4);
            const unsigned int vtxBase = dl->_VtxCurrentIdx;
            for (int i = 0; i < samples; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(samples - 1);
                const float angle = arcStart + t * span;
                const float taper = (std::min)(1.0f, (std::min)(t, 1.0f - t) / kTaperBand);
                const ImU32 col = FadeCol(base, a_alpha * strength * taper);
                const ImU32 glowCol = FadeCol(base, a_alpha * strength * taper * kInnerGlowAlpha);
                dl->PrimWriteVtx(a_boundary.RayIntersection(angle, outerExtent), uv, col);
                dl->PrimWriteVtx(a_boundary.RayIntersection(angle, outerExtent + thickness), uv, col);
                dl->PrimWriteVtx(a_boundary.RayIntersection(angle, outerExtent + thickness + nearGlow), uv, glowCol);
                dl->PrimWriteVtx(a_boundary.RayIntersection(angle, outerExtent + thickness + farGlow), uv, clear);
            }
            for (int i = 0; i < samples - 1; ++i) {
                for (unsigned int band = 0; band < 3; ++band) {
                    const unsigned int a = vtxBase + static_cast<unsigned int>(i) * 4 + band;
                    const unsigned int b = a + 4;
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(a));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 1));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(b + 1));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(a));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(b + 1));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(b));
                }
            }
        }
    }

    using MinimapSnapshotTransition::ProjectWithSnapshot;

    // Engine constants from LocalMapHudSpike
    static constexpr std::size_t kCullingOffset = 0x40;
    static constexpr std::size_t kBlockSize = 0x30500;
    static constexpr std::size_t kCameraOffsetFromMenu = 0x302a0;

    using CtorFn   = void*(*)(void*);                 // SE 16092 / AE 16333  LocalMapCullingProcess ctor
    using RenderFn = void (*)(void*);                 // SE 16094 / AE 16335  the snapshot
    using CamBeginFn  = void (*)(void*);              // SE 16086 / AE 16327
    using CamTargetFn = void (*)(void*, const float*); // SE 16087 / AE 16328
    using CamBoundsFn = void (*)(void*, const float*, const float*); // SE 16090 / AE 16331
    using CamApplyFn  = void (*)(void*, float);       // SE 16089 / AE 16330
    using CamFrustumFn = void (*)(void*, float, float); // SE 16091 / AE 16332  ortho frustum dims
    using InitNodeFn   = void (*)(void*);              // SE 16095 / AE 16336  culling NiNode + flags

    using MenuBlockCtorFn = void (*)(void*);
    static REL::Relocation<MenuBlockCtorFn> g_menuBlockCtor{ REL::RelocationID(52076, 52964) };

    static REL::Relocation<CtorFn>       g_ctor      { REL::RelocationID(16092, 16333) };
    static REL::Relocation<RenderFn>     g_render    { REL::RelocationID(16094, 16335) };
    static REL::Relocation<CamBeginFn>   g_camBegin  { REL::RelocationID(16086, 16327) };
    static REL::Relocation<CamTargetFn>  g_camTarget { REL::RelocationID(16087, 16328) };
    static REL::Relocation<CamBoundsFn>  g_camBounds { REL::RelocationID(16090, 16331) };
    static REL::Relocation<CamApplyFn>   g_camApply  { REL::RelocationID(16089, 16330) };
    static REL::Relocation<CamFrustumFn> g_camFrustum{ REL::RelocationID(16091, 16332) };
    static REL::Relocation<InitNodeFn>   g_initNode  { REL::RelocationID(16095, 16336) };

    class ScopedTreeSwitchState
    {
    public:
        ScopedTreeSwitchState()
        {
            const auto started = std::chrono::steady_clock::now();
            _treeManager = RE::BSTreeManager::GetSingleton();
            if (_treeManager) {
                RE::BSSpinLockGuard locker(_treeManager->treeLock);
                _scanned = _treeManager->loadedTrees.size();
                _savedStates.reserve(_scanned);

                for (const auto& tree : _treeManager->loadedTrees) {
                    if (!tree) {
                        continue;
                    }

                    auto* switchNode = *reinterpret_cast<RE::NiSwitchNode**>(
                        reinterpret_cast<std::uintptr_t>(tree.get()) + 0x180);
                    if (switchNode) {
                        _savedStates.emplace_back(
                            RE::NiPointer<RE::NiSwitchNode>{ switchNode },
                            switchNode->index);
                    }
                }
            }
            _captureMs = ElapsedMs(started);
        }

        ~ScopedTreeSwitchState()
        {
            Restore();
        }

        ScopedTreeSwitchState(const ScopedTreeSwitchState&) = delete;
        ScopedTreeSwitchState& operator=(const ScopedTreeSwitchState&) = delete;

        void Restore()
        {
            if (_restoreAttempted) {
                return;
            }
            _restoreAttempted = true;

            const auto started = std::chrono::steady_clock::now();
            if (_treeManager && !_savedStates.empty()) {
                RE::BSSpinLockGuard locker(_treeManager->treeLock);
                for (const auto& [switchNode, originalIndex] : _savedStates) {
                    if (switchNode) {
                        if (switchNode->index != originalIndex) {
                            ++_changed;
                        }
                        switchNode->index = originalIndex;
                        if (switchNode->index == originalIndex) {
                            ++_restored;
                        }
                    }
                }
            }
            _restoreMs = ElapsedMs(started);
        }

        [[nodiscard]] std::size_t Scanned() const { return _scanned; }
        [[nodiscard]] std::size_t Saved() const { return _savedStates.size(); }
        [[nodiscard]] std::size_t Changed() const { return _changed; }
        [[nodiscard]] std::size_t Restored() const { return _restored; }
        [[nodiscard]] float CaptureMs() const { return _captureMs; }
        [[nodiscard]] float RestoreMs() const { return _restoreMs; }

    private:
        static float ElapsedMs(std::chrono::steady_clock::time_point a_started)
        {
            return std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - a_started).count();
        }

        RE::BSTreeManager* _treeManager{ nullptr };
        std::vector<std::pair<RE::NiPointer<RE::NiSwitchNode>, std::int32_t>> _savedStates;
        std::size_t _scanned{ 0 };
        std::size_t _changed{ 0 };
        std::size_t _restored{ 0 };
        float _captureMs{ 0.0f };
        float _restoreMs{ 0.0f };
        bool _restoreAttempted{ false };
    };

    static std::uint8_t* g_block      = nullptr;  // LocalMapMenu base
    static bool          g_constructed = false;

    static void* CullingBase() { return g_block + kCullingOffset; }
    static void* CameraBase()  { return g_block + kCameraOffsetFromMenu; }

    // PreDisplay only, after the engine render. Never read back from Present:
    // the engine's immediate context belongs to the rendering path here.
    void LogSnapshotPixels(ID3D11ShaderResourceView* srv, std::uint32_t cellID) {
        if (!Settings::GetSingleton()->minimapSnapshotLog || !srv) return;
        static std::chrono::steady_clock::time_point last{};
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::seconds(10)) return;
        last = now;
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D11Resource> resource;
        srv->GetResource(resource.GetAddressOf());
        ComPtr<ID3D11Texture2D> texture;
        if (!resource || FAILED(resource.As(&texture))) {
            SKSE::log::info("MinimapSnapshot: pixels UNKNOWN cell={:08X}, SRV has no Texture2D", cellID);
            return;
        }
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        SKSE::log::info("MinimapSnapshot: texture cell={:08X} srv={} size={}x{} format={} samples={} mips={} array={} bind={:#x}",
            cellID, static_cast<void*>(srv), desc.Width, desc.Height, static_cast<int>(desc.Format),
            desc.SampleDesc.Count, desc.MipLevels, desc.ArraySize, desc.BindFlags);
        const bool rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        const bool bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        if ((!rgba && !bgra) || desc.SampleDesc.Count != 1 || desc.ArraySize != 1) {
            SKSE::log::info("MinimapSnapshot: pixels UNKNOWN, unsupported readback format/layout");
            return;
        }
        ComPtr<ID3D11Device> device;
        texture->GetDevice(device.GetAddressOf());
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(context.GetAddressOf());
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf());
        if (FAILED(hr)) {
            SKSE::log::info("MinimapSnapshot: pixels UNKNOWN, staging creation failed hr={:#x}", static_cast<std::uint32_t>(hr));
            return;
        }
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        // Diagnostic-only synchronous readback: Map waits for the copy so an
        // uncompleted GPU render is never mistaken for a blank texture.
        hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            SKSE::log::info("MinimapSnapshot: pixels UNKNOWN, Map failed hr={:#x} deviceRemoved={:#x}",
                static_cast<std::uint32_t>(hr), static_cast<std::uint32_t>(device->GetDeviceRemovedReason()));
            return;
        }
        unsigned rgbMin = 255, rgbMax = 0, alphaMin = 255, alphaMax = 0;
        std::uint64_t black = 0, transparent = 0, different = 0;
        const auto* first = static_cast<const unsigned char*>(mapped.pData);
        for (UINT y = 0; y < desc.Height; ++y) {
            const auto* row = first + static_cast<size_t>(y) * mapped.RowPitch;
            for (UINT x = 0; x < desc.Width; ++x) {
                const auto* pixel = row + static_cast<size_t>(x) * 4;
                for (int c = 0; c < 3; ++c) {
                    rgbMin = std::min(rgbMin, static_cast<unsigned>(pixel[c]));
                    rgbMax = std::max(rgbMax, static_cast<unsigned>(pixel[c]));
                }
                alphaMin = std::min(alphaMin, static_cast<unsigned>(pixel[3]));
                alphaMax = std::max(alphaMax, static_cast<unsigned>(pixel[3]));
                black += pixel[0] <= 3 && pixel[1] <= 3 && pixel[2] <= 3;
                transparent += pixel[3] <= 3;
                different += std::memcmp(pixel, first, 4) != 0;
            }
        }
        context->Unmap(staging.Get(), 0);
        const double total = static_cast<double>(desc.Width) * desc.Height;
        SKSE::log::info("MinimapSnapshot: pixels cell={:08X} rgbRange={}-{} alphaRange={}-{} nearBlack={:.2f}% nearTransparent={:.2f}% uniform={} readbackMs={:.2f}; content statistics do not prove geometry or on-screen visibility",
            cellID, rgbMin, rgbMax, alphaMin, alphaMax, 100.0 * black / total,
            100.0 * transparent / total, different == 0,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - now).count());
    }

    // Texture allocation metadata alone cannot establish whether pixels were written.
    void LogTextureDesc(ID3D11ShaderResourceView* a_srv) {
        if (!a_srv) {
            SKSE::log::warn("MinimapRenderer: DIAG srv null, no texture desc");
            return;
        }
        ID3D11Resource* res = nullptr;
        a_srv->GetResource(&res);
        if (!res) {
            SKSE::log::warn("MinimapRenderer: DIAG srv has no resource");
            return;
        }
        ID3D11Texture2D* tex = nullptr;
        res->QueryInterface(IID_PPV_ARGS(&tex));
        if (tex) {
            D3D11_TEXTURE2D_DESC desc{};
            tex->GetDesc(&desc);
            SKSE::log::debug("MinimapRenderer: DIAG texture {}x{} format={} usage={} bind={:#x}",
                desc.Width, desc.Height, static_cast<int>(desc.Format),
                static_cast<int>(desc.Usage), desc.BindFlags);
            tex->Release();
        }
        res->Release();
    }

    static void EnsureConstructed() {
        if (g_constructed) return;
        g_block = static_cast<std::uint8_t*>(RE::malloc(kBlockSize));
        if (!g_block) {
            SKSE::log::error("MinimapRenderer: malloc({:#x}) failed", kBlockSize);
            return;
        }
        std::memset(g_block, 0, kBlockSize);
        g_menuBlockCtor(g_block);
        g_initNode(CullingBase());
        g_camFrustum(CameraBase(), 4000.0f, 2250.0f);  // vanilla constants, 16:9
        g_constructed = true;
        SKSE::log::info("MinimapRenderer: menu block constructed + node/frustum init");
    }
}

bool MinimapRenderer::CanOpenControllerInspect() {
    if (MenuUtils::ShouldBlockOverlay() || PartySheetState::ShouldHideOverlay() ||
        SettingsMenu::IsVisible()) {
        return false;
    }

    auto* settings = Settings::GetSingleton();
    if (settings->hideInBeastForm && BeastForm::IsBeastForm()) {
        return false;
    }

    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* cell = player ? player->GetParentCell() : nullptr;
    if (!cell) {
        return false;
    }

    return cell->IsExteriorCell() ? settings->navInspectExteriorVisible
                                  : settings->navInspectInteriorVisible;
}

MinimapRenderer::NavigationFrame MinimapRenderer::BuildFrame() {
    NavigationFrame f;
    if (MenuUtils::ShouldBlockOverlay()) {
        _inspectToggleActive.store(false);
        CloseControllerInspect();
        return f;
    }

    if (Settings::GetSingleton()->hideInBeastForm && BeastForm::IsBeastForm()) {
        _inspectToggleActive.store(false);
        CloseControllerInspect();
        return f;
    }

    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) return f;

    auto* cell = player->GetParentCell();
    if (!cell) return f;

    auto* ws = player->GetWorldspace();
    f.isExterior = cell->IsExteriorCell();
    auto* navSettings = Settings::GetSingleton();
    const bool anyVisible = f.isExterior
        ? ((navSettings->navGlanceExteriorVisible && _glanceVisible.load()) || navSettings->navInspectExteriorVisible)
        : ((navSettings->navGlanceInteriorVisible && _glanceVisible.load()) || navSettings->navInspectInteriorVisible);
    if (f.isExterior && !ws) return f;
    if (!anyVisible) return f;
    f.worldSpaceID = f.isExterior ? ws->GetFormID() : 0;

    f.valid = true;
    f.cellID = cell->GetFormID();
    // Title text for the Inspect overlay. Resolved here, not in the draw path,
    // so the Present thread never walks forms.
    if (f.isExterior) {
        const char* n = nullptr;
        if (auto* loc = player->GetCurrentLocation()) n = loc->GetFullName();
        if ((!n || !*n) && ws) n = ws->GetFullName();
        f.locationName = (n && *n) ? n : "";
    } else {
        const char* n = cell->GetFullName();
        f.locationName = (n && *n) ? n : "";
    }
    f.playerPos = player->GetPosition();
    {
        const auto now = std::chrono::steady_clock::now();
        if (std::abs(f.playerPos.z - _lastPlayerZ) > kHeightMoveStep) {
            _lastPlayerZ = f.playerPos.z;
            _playerZMovedAt = now;
        }
        f.playerHeightSettled = now - _playerZMovedAt > kHeightSettleTime && !player->IsInMidair();
    }
    f.playerAngle = player->data.angle.z;
    f.cameraAngle = f.playerAngle;
    if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
        const auto& r = cam->cameraRoot->world.rotate;
        f.cameraAngle = std::atan2(r.entry[0][1], r.entry[1][1]);
    }
    f.segments = (!f.isExterior && navSettings->enablePathTracking)
        ? PathTracker::GetSingleton()->GetSegments(f.cellID)
        : decltype(f.segments){};
    f.markers = MarkerManager::GetSingleton()->GetMarkers();

    f.questTargets = HUDMarkerHook::GetQuestMarkers();

    const bool inspectVisibleHere = f.isExterior ? navSettings->navInspectExteriorVisible : navSettings->navInspectInteriorVisible;
    bool keyboardInspectActive = false;
    if (navSettings->navInspectActivation == 1) {
        keyboardInspectActive = _inspectToggleActive.load();
    } else {
        const bool ctrlHeld = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        // Hotkeys store DIK; GetAsyncKeyState needs a VK. 0 back = unbound, or a
        // mouse/gamepad bind this poll cannot see, so treat it as not pressed.
        const int inspectVk = InputHandler::DIKToVK(Settings::GetSingleton()->navInspectKey);
        keyboardInspectActive = !ctrlHeld && inspectVk != 0 &&
                                (GetAsyncKeyState(inspectVk) & 0x8000) != 0;
    }
    const bool controllerInspectActive = _controllerInspectActive.load();
    f.inspectHeld = !SettingsMenu::IsVisible() && inspectVisibleHere &&
                    (keyboardInspectActive || controllerInspectActive);
    if (f.inspectHeld) s_controllerHints = controllerInspectActive;
    return f;
}

void MinimapRenderer::Draw() {
    MinimapSnapshotTransition::BeginFrame();
    if (PartySheetState::ShouldHideOverlay()) {
        _inspectShown.store(false);
        _interiorInspectShown.store(false);
        _inspectToggleActive.store(false);
        CloseControllerInspect();
        _inspectWasHeld = false;
        _toggleWasDown = false;
        return;
    }

    const auto frame = [this] {
        NavPerf::CpuScope buildCpu(NavPerf::Stage::BuildFrame);
        return BuildFrame();
    }();
    if (Settings::GetSingleton()->minimapSnapshotLog) {
        static std::chrono::steady_clock::time_point lastDiag{};
        const auto now = std::chrono::steady_clock::now();
        if (now - lastDiag >= std::chrono::seconds(5)) {
            lastDiag = now;
            auto ui = RE::UI::GetSingleton();
            bool hudPresent = false, offscreen = false;
            if (ui) {
                if (auto hud = ui->GetMenu(RE::HUDMenu::MENU_NAME)) {
                    hudPresent = true;
                    offscreen = hud->RendersOffscreenTargets();
                }
            }
            SKSE::log::info("MinimapSnapshot: Draw heartbeat frameValid={} cell={:08X} pending={} hud={} offscreenFlag={} refreshEnabled={}",
                frame.valid, frame.cellID, _refreshPending.load(), hudPresent, offscreen,
                Settings::GetSingleton()->navRefreshOnInspect);
        }
    }
    _inspectShown.store(frame.valid && frame.inspectHeld);
    _interiorInspectShown.store(frame.valid && frame.inspectHeld && !frame.isExterior);
    if (!frame.valid) {
        _inspectWasHeld = false;
        return;
    }

    {
        const std::uint32_t space = frame.isExterior ? frame.worldSpaceID : frame.cellID;
        if (space != _lastDrawnSpace || frame.isExterior != _lastDrawnExterior) {
            // Test BEFORE assigning: _lastDrawnSpace == 0 means nothing has been drawn
            // yet, i.e. this is the first draw rather than a real transition.
            const bool firstEverDraw = _lastDrawnSpace == 0;
            _lastDrawnSpace = space;
            _lastDrawnExterior = frame.isExterior;
            _spaceEnteredAt = std::chrono::steady_clock::now();
            if (!firstEverDraw) {
                _glanceFade = 0.0f;
                _spaceFadeHold = true;
            }
        }
    }

    FollowQuestDestination(frame.questTargets, frame.isExterior ? frame.worldSpaceID : frame.cellID);

    const bool inspectEdge = frame.inspectHeld && !_inspectWasHeld;
    if (inspectEdge) {
        _inspectRouteRequested.store(false);
        _inspectCategoryStep.store(0);
        _inspectView = InspectView::Default;
        _inspectViewFade = 1.0f;
    }
    const bool inspectReleased = !frame.inspectHeld && _inspectWasHeld;
    _inspectWasHeld = frame.inspectHeld;

    const bool glanceVisibleHere = _glanceVisible.load() &&
        (frame.isExterior ? Settings::GetSingleton()->navGlanceExteriorVisible
                          : Settings::GetSingleton()->navGlanceInteriorVisible);
    if (inspectReleased) _glanceReframePending = true;
    if (frame.inspectHeld) _glanceReframePending = false;
    if (_glanceReframePending && _inspectFade <= 0.0f) {
        _glanceReframePending = false;
        if (glanceVisibleHere && Settings::GetSingleton()->navRefreshOnInspect) {
        RequestSnapshotRefresh(frame, "glance reframe after inspect");
        }
    }

    if (!_inspectModeInited) {
        _inspectMode.store(Settings::GetSingleton()->navInspectDefaultMode == 1
                               ? InspectViewMode::Radar
                               : InspectViewMode::Cover);
        _inspectModeInited = true;
    }

    const bool controllerModeToggleRequested = _controllerModeToggleRequested.exchange(false);
    if (frame.isExterior) {
        if (frame.inspectHeld && _inspectMode.load() != InspectViewMode::Radar) {
            _inspectMode.store(InspectViewMode::Radar);
            RequestSnapshotRefresh(frame, "exterior forces radar mode");
        }
        _toggleWasDown = false;
    } else if (frame.inspectHeld) {
        const int toggleVk =
            InputHandler::DIKToVK(Settings::GetSingleton()->navInspectModeToggleKey);
        const bool toggleDown = toggleVk != 0 && (GetAsyncKeyState(toggleVk) & 0x8000) != 0;
        if ((toggleDown && !_toggleWasDown) || controllerModeToggleRequested) {
            const auto cur = _inspectMode.load();
            _inspectMode.store(cur == InspectViewMode::Cover ? InspectViewMode::Radar
                                                             : InspectViewMode::Cover);
            RequestSnapshotRefresh(frame, "inspect mode toggle");
        }
        _toggleWasDown = toggleDown;
    } else {
        _toggleWasDown = false;
    }

    {
        constexpr float kZoomStep = 1.15f;
        constexpr float kZoomMin = 1000.0f;
        constexpr float kZoomMax = 20000.0f;
        const float setting = Settings::GetSingleton()->navInspectRadarRangeUnits;
        if (_inspectZoomBase != setting) {
            _inspectZoomBase = setting;
            _inspectZoomUnits.store(0.0f);
        }
        const int steps = _inspectZoomSteps.exchange(0);
        if (steps != 0 && _inspectShown.load()) {
            const float zoomed = InspectRadarRange() * std::pow(kZoomStep, static_cast<float>(steps));
            _inspectZoomUnits.store(std::clamp(zoomed, kZoomMin, kZoomMax));
            RequestSnapshotRefresh(frame, "inspect zoom");
        }
    }

    if (frame.inspectHeld) {
        const int markVk = InputHandler::DIKToVK(Settings::GetSingleton()->navQuickMarkKey);
        const bool markDown = markVk != 0 && (GetAsyncKeyState(markVk) & 0x8000) != 0;
        const bool controllerQuickMarkRequested = _controllerQuickMarkRequested.exchange(false);
        if ((markDown && !_quickMarkWasDown) || controllerQuickMarkRequested) {
            const auto now = std::chrono::steady_clock::now();
            const auto sinceLast = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - _lastQuickMarkTime).count();
            if (sinceLast > 500) {
                if (frame.isExterior) {
                    const std::uint32_t assignedId = MarkerManager::GetSingleton()->AddAutoNamedMarker(
                        frame.worldSpaceID, frame.cellID, frame.playerPos,
                        0, AutoName::Custom, 0, MarkerOrigin::InspectQuickMark);
                    if (assignedId == 0) {
                        SKSE::log::warn("MinimapRenderer: quick mark placement rejected by MarkerManager");
                    } else {
                        _lastQuickMarkTime = now;
                        // Toast text is built here, not in the draw path: exterior
                        // marks carry no number, interior ones do.
                        _quickMarkToastText = LocalizationManager::Get("Navigation.MarkerAdded");
                        _quickMarkToastTime = now;
                        SKSE::log::info("MinimapRenderer: quick mark placed (exterior, default pin) id={} worldSpace={:08X} cell={:08X}",
                            assignedId, frame.worldSpaceID, frame.cellID);
                    }
                } else {
                    std::uint32_t maxN = 0;
                    for (const auto& m : MarkerManager::GetSingleton()->GetUserMarkers()) {
                        const bool sameScope = m.worldSpaceID == 0 && m.cellID == frame.cellID;
                        if (sameScope && m.iconType >= MapDraw::kQuickMarkBase) {
                            maxN = std::max(maxN, m.iconType - MapDraw::kQuickMarkBase + 1);
                        }
                    }
                    const std::uint32_t number = maxN + 1;
                    const std::uint32_t assignedId = MarkerManager::GetSingleton()->AddAutoNamedMarker(
                        frame.worldSpaceID, frame.cellID, frame.playerPos,
                        MapDraw::kQuickMarkBase + number - 1,
                        AutoName::QuickMark, number, MarkerOrigin::InspectQuickMark);
                    if (assignedId == 0) {
                        SKSE::log::warn("MinimapRenderer: numbered quick mark placement rejected by MarkerManager");
                    } else {
                        _lastQuickMarkTime = now;
                        _quickMarkToastText = LocalizationManager::Format(
                            "Navigation.MarkerAddedNumbered", std::to_string(number));
                        _quickMarkToastTime = now;
                        SKSE::log::info("MinimapRenderer: quick mark placed number={} id={} worldSpace={:08X} cell={:08X}",
                            number, assignedId, frame.worldSpaceID, frame.cellID);
                    }
                }
            }
        }
        _quickMarkWasDown = markDown;
    } else {
        _quickMarkWasDown = false;
    }

    if (!Settings::GetSingleton()->navRefreshOnInspect) {
        if (inspectEdge) {
            std::lock_guard<std::mutex> lock(_snapshotMutex);
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            if (renderer) {
                _snapshot.srv = reinterpret_cast<ID3D11ShaderResourceView*>(
                    renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGET::kLOCAL_MAP].SRV);
                _snapshot.valid = _snapshot.srv != nullptr;
                _snapshot.image.reset();
                _snapshot.stale = false;
                _snapshot.cellID = frame.cellID;
                _snapshot.takenAt = std::chrono::steady_clock::now();
            }
            SKSE::log::debug("MinimapRenderer: DIAG frozen-texture mode, srv={}",
                static_cast<void*>(_snapshot.srv));
            LogTextureDesc(_snapshot.srv);
        }
    } else if (inspectEdge) {
        RequestSnapshotRefresh(frame, "inspect edge");
    } else if (frame.inspectHeld) {
        SnapshotProjection snap;
        {
            std::lock_guard<std::mutex> lock(_snapshotMutex);
            snap = _snapshot;
        }
        if (SnapshotIsStale(snap, frame, _spaceEnteredAt)) {
            RequestSnapshotRefresh(frame, "inspect stale");
        }
    } else if (glanceVisibleHere) {
        SnapshotProjection snap;
        {
            std::lock_guard<std::mutex> lock(_snapshotMutex);
            snap = _snapshot;
        }
        if (SnapshotIsStale(snap, frame, _spaceEnteredAt)) {
            RequestSnapshotRefresh(frame, "glance stale");
        }
    }

    {
        if (_spaceFadeHold) {
            SnapshotProjection snap;
            {
                std::lock_guard<std::mutex> lock(_snapshotMutex);
                snap = _snapshot;
            }
            // Same space test the backdrop gate uses. Release only when the new
            // snapshot has actually arrived for THIS space.
            const bool sameSpace = frame.isExterior
                ? (snap.isExterior && snap.worldSpaceID == frame.worldSpaceID)
                : (!snap.isExterior && snap.cellID == frame.cellID);
            if (snap.valid && snap.srv && sameSpace) {
                _spaceFadeHold = false;
            } else {
                const auto held = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - _spaceEnteredAt).count();
                if (held > kSpaceFadeMaxHoldMs) _spaceFadeHold = false;
            }
        }
    }

    constexpr float kFadeSeconds = 0.15f;
    constexpr float kSpaceFadeSeconds = 0.35f;
    const float dt = ImGui::GetIO().DeltaTime;
    const float rate = std::clamp((kFadeSeconds > 1e-4f) ? (dt / kFadeSeconds) : 1.0f, 0.0f, 1.0f);
    const float glanceRate = _glanceFade < 1.0f && !frame.inspectHeld && !_spaceFadeHold
        ? std::clamp(dt / kSpaceFadeSeconds, 0.0f, 1.0f)
        : rate;
    // Held at 0 until the new space's snapshot lands (see the transition block above).
    const float glanceTarget = (frame.inspectHeld || _spaceFadeHold) ? 0.0f : 1.0f;
    const float inspectTarget = frame.inspectHeld ? 1.0f : 0.0f;
    const float glanceStep = std::clamp(glanceTarget - _glanceFade, -glanceRate, glanceRate);
    const float inspectStep = std::clamp(inspectTarget - _inspectFade, -rate, rate);
    _glanceFade = std::clamp(_glanceFade + glanceStep, 0.0f, 1.0f);
    _inspectFade = std::clamp(_inspectFade + inspectStep, 0.0f, 1.0f);

    const float glanceAlpha = SmoothstepLocal(_glanceFade);
    const float inspectAlpha = SmoothstepLocal(_inspectFade);

    if (!Settings::GetSingleton()->enablePathTracking) {
        _retraceFade = 0.0f;
    } else {
        constexpr float kRetraceFadeSeconds = 0.25f;
        const float retraceRate = std::clamp((kRetraceFadeSeconds > 1e-4f) ? (dt / kRetraceFadeSeconds) : 1.0f, 0.0f, 1.0f);
        const float retraceTarget = PathTracker::GetSingleton()->GetRecentRevisits(0.6f).empty() ? 0.0f : 1.0f;
        const float retraceStep = std::clamp(retraceTarget - _retraceFade, -retraceRate, retraceRate);
        _retraceFade = std::clamp(_retraceFade + retraceStep, 0.0f, 1.0f);
    }

    {
        const float now = static_cast<float>(ImGui::GetTime());
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (player && player->IsInCombat()) _lastCombatTime = now;
        const float combatTarget = (now - _lastCombatTime < 1.5f) ? 1.0f : 0.0f;
        constexpr float kCombatFadeSeconds = 0.5f;
        const float combatRate = std::clamp(dt / kCombatFadeSeconds, 0.0f, 1.0f);
        const float combatStep = std::clamp(combatTarget - _combatFade, -combatRate, combatRate);
        _combatFade = std::clamp(_combatFade + combatStep, 0.0f, 1.0f);
        const bool hideRim = Settings::GetSingleton()->navRimMarkersHideInCombat && (now - _lastCombatTime < 3.0f);
        const float rimTarget = hideRim ? 0.0f : 1.0f;
        const float rimStep = std::clamp(rimTarget - _rimCombatFade, -combatRate, combatRate);
        _rimCombatFade = std::clamp(_rimCombatFade + rimStep, 0.0f, 1.0f);
    }

    {
        NavPerf::CpuScope actorsCpu(NavPerf::Stage::Actors);

    CollectActorsIfDue(frame);
    MergeActorGhosts();
    }

    if (frame.isExterior && (glanceVisibleHere || frame.inspectHeld) && Settings::GetSingleton()->navRimMarkersEnabled) {
        RimMarkerSource::RequestUpdateIfDue();
    }

    const unsigned snapshotViews = ((glanceVisibleHere && glanceAlpha > 0.0f) ? 1u : 0u) |
        ((inspectAlpha > 0.0f) ? 2u : 0u);
    {
        std::lock_guard<std::mutex> lock(_snapshotMutex);
        MinimapSnapshotTransition::Prepare(_snapshot, frame, snapshotViews);
    }
    NavPerf::NoteViews(snapshotViews & 1u, snapshotViews & 2u);
    if (glanceVisibleHere && glanceAlpha > 0.0f) {
        NavPerf::CpuScope glanceCpu(NavPerf::Stage::Glance);
        ImGuiRenderer::BeginSmallIconSampler(ImGui::GetBackgroundDrawList());
        DrawGlance(frame, glanceAlpha);
        ImGuiRenderer::EndSmallIconSampler(ImGui::GetBackgroundDrawList());
    }
    if (inspectAlpha > 0.0f) {
        NavPerf::CpuScope inspectCpu(NavPerf::Stage::Inspect);
        DrawInspect(frame, inspectAlpha);
    }
}

void MinimapRenderer::MergeActorGhosts() {
    const auto now = std::chrono::steady_clock::now();

    const bool newScan = _lastActorScanAt != _lastMergedScanAt;
    if (newScan) {
        _lastMergedScanAt = _lastActorScanAt;
        for (const auto& a : _lastActorScan) {
            auto& ghost = _actorGhosts[a.formID];   // inserts default if new
            ghost.position   = a.position;
            ghost.allegiance = a.allegiance;
            ghost.engaged    = a.engaged;
            ghost.name       = a.name;
            ghost.level      = a.level;
            ghost.isDragon   = a.isDragon;
            ghost.lastSeen   = now;
            ghost.frozen     = false;
        }
    }

    auto* player = RE::PlayerCharacter::GetSingleton();
    const RE::NiPoint3 playerPos = player ? player->GetPosition() : RE::NiPoint3();
    // Radius hoisted out of the loop: Settings lookup + r*r once per frame,
    // not once per ghost.
    auto* st = Settings::GetSingleton();
    const float r = st ? st->navActorProximityUnits : ActorMarkerSource::kActorProximityRadius;
    const float r2 = r * r;
    const float hostileR = ActorMarkerSource::EnemyRange(false);
    const float hostileR2 = hostileR * hostileR;
    const float dragonR = ActorMarkerSource::EnemyRange(true);
    const float dragonR2 = dragonR * dragonR;
    for (auto& [formID, ghost] : _actorGhosts) {
        if (ghost.frozen) continue;
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(formID);
        if (actor && actor->Is3DLoaded() && !actor->IsDead()) {
            const auto pos = actor->GetPosition();
            if (player) {
                const float dx = pos.x - playerPos.x;
                const float dy = pos.y - playerPos.y;
                const bool hostile = ghost.allegiance == ActorMarkerSource::ActorMarker::Allegiance::Hostile;
                const float enemyR2 = ghost.isDragon ? dragonR2 : hostileR2;
                if (dx * dx + dy * dy > (hostile ? enemyR2 : r2)) {
                    ghost.frozen   = true;
                    ghost.lastSeen = now;
                    continue;
                }
            }
            ghost.position = pos;
        } else {
            ghost.frozen   = true;
            ghost.lastSeen = now;
        }
    }

    if (newScan) {
        std::unordered_set<RE::FormID> seenThisScan;
        seenThisScan.reserve(_lastActorScan.size());
        for (const auto& a : _lastActorScan) seenThisScan.insert(a.formID);
        for (auto& [formID, ghost] : _actorGhosts) {
            if (seenThisScan.count(formID)) continue;
            if (!ghost.frozen) {
                ghost.frozen   = true;
                ghost.lastSeen = now;
            }
        }
    }

    constexpr float kActorFadeInSeconds  = 0.3f;
    constexpr float kActorFadeOutSeconds = 1.0f;
    float dt = std::chrono::duration<float>(now - _lastGhostTick).count();
    _lastGhostTick = now;
    dt = std::clamp(dt, 0.0f, 0.1f);  // first call / menu stall: don't jump the fade
    for (auto it = _actorGhosts.begin(); it != _actorGhosts.end(); ) {
        auto& ghost = it->second;
        if (ghost.frozen) {
            ghost.alpha -= dt / kActorFadeOutSeconds;
            if (ghost.alpha <= 0.0f) { it = _actorGhosts.erase(it); continue; }
        } else {
            ghost.alpha = std::min(ghost.alpha + dt / kActorFadeInSeconds, 1.0f);
        }
        ++it;
    }

}

void MinimapRenderer::CollectActorsIfDue(const NavigationFrame& a_frame) {
    auto* navSettings = Settings::GetSingleton();
    if (!navSettings->navActorAnyVisible() && !a_frame.inspectHeld) return;

    const auto now = std::chrono::steady_clock::now();
    if (_lastActorScanAt.time_since_epoch().count() != 0 &&
        std::chrono::duration<float>(now - _lastActorScanAt).count() < kActorScanSeconds) {
        return;
    }

    if (auto* ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
        return;
    }

    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || !player->GetParentCell()) return;

    NavPerf::Laps scanLaps("actors", "scan");

    if (a_frame.isExterior) {
        _lastActorScan = ActorMarkerSource::Collect(
            player, std::max(navSettings->navActorProximityUnits, ActorMarkerSource::EnemyRange(true)),
            a_frame.playerPos);
    } else if (auto* cell = player->GetParentCell()) {
        _lastActorScan = ActorMarkerSource::Collect(cell, a_frame.playerPos);
    } else {
        _lastActorScan.clear();
    }
    _lastActorScanAt = now;
    NavPerf::Count("actorsScanned", static_cast<int>(_lastActorScan.size()));
}

void MinimapRenderer::RequestSnapshotRefresh(const NavigationFrame& a_frame, const char* a_reason) {
    // Hard gate here, not only in Draw(). Exterior Inspect mode coercion and future
    // callers can request before Draw reaches the frozen-texture branch.
    if (!Settings::GetSingleton()->navRefreshOnInspect) {
        _refreshPending.store(false);
        return;
    }

    // Log only on the false->true edge so a stuck pending flag doesn't spam per frame.
    if (!_refreshPending.exchange(true)) {
        if (Settings::GetSingleton()->minimapSnapshotLog)
            SKSE::log::info("MinimapSnapshot: refresh requested reason={} cell={:08X}", a_reason, a_frame.cellID);
    }

    if (auto ui = RE::UI::GetSingleton()) {
        if (auto hud = ui->GetMenu(RE::HUDMenu::MENU_NAME)) {
            hud->menuFlags.set(RE::UI_MENU_FLAGS::kRendersOffscreenTargets);
        }
    }
}

// Small HUD radar for Glance mode.
void MinimapRenderer::DrawGlance(const NavigationFrame& f, float a_alpha) {
    NavPerf::Laps perfLaps("glance", "lettersLabel");
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    auto* settings = Settings::GetSingleton();
    // Live radius, not a fixed constant: driven by the Glance Size slider (navGlanceSize).
    const float kGlanceRadius = UIScale::Px(settings->navGlanceSize * 0.5f);
    const float glanceScale = kGlanceRadius / settings->navGlanceRange(f.isExterior);

    const char* cardinalText[4] = {};
    float cardinalFontSize = 0.0f;
    float cardinalHalfDiag = 0.0f;
    float cardinalRing = 0.0f;
    const float cardinalGap = UIScale::Px(3.0f + static_cast<float>(settings->navGlanceCardinalOffset));
    if (settings->navGlanceShowCardinals) {
        // Static: Get() returns by value and the draw needs stable c_str()s.
        static std::string labels[4];
        labels[0] = LocalizationManager::Get("Navigation.CardinalN");
        labels[1] = LocalizationManager::Get("Navigation.CardinalE");
        labels[2] = LocalizationManager::Get("Navigation.CardinalS");
        labels[3] = LocalizationManager::Get("Navigation.CardinalW");
        cardinalFontSize = ImGui::GetFont()->LegacySize * UIScale::Font() *
            std::clamp(settings->bodyScale, 0.5f, 3.0f);
        for (int i = 0; i < 4; ++i) {
            cardinalText[i] = labels[i].c_str();
            const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(cardinalFontSize, FLT_MAX, 0.0f, cardinalText[i]);
            cardinalHalfDiag = (std::max)(cardinalHalfDiag, 0.5f * std::hypot(sz.x, sz.y));
        }
        cardinalRing = cardinalGap + 2.0f * cardinalHalfDiag;
    }

    // Rim icons sit outside the rim, enemies inside, so they never overlap. Negative extent grows the boundary.
    const float kGlanceRimMarkerInset = -UIScale::Px(static_cast<float>(settings->navGlancePinSize) * 0.5f + 2.0f +
                                                     static_cast<float>(settings->navGlanceRimIconOffset));
    const float rimMarkerEdge = (std::max)(0.0f, kGlanceRimMarkerInset);
    // 10 px past the icon's outer edge.
    const float rimBandWidth = UIScale::Px(static_cast<float>(settings->navGlancePinSize + 12 +
                                                              settings->navGlanceRimIconOffset));
    const bool showRimBand = settings->navGlanceRimBand && rimBandWidth > 0.0f;
    // The band counts here so the screen clamp and the label below the radar clear it too.
    const float rimIconRing = (std::max)(showRimBand ? rimBandWidth : 0.0f,
                                         UIScale::Px(static_cast<float>(settings->navGlancePinSize + 2 +
                                                                        (std::max)(0, settings->navGlanceRimIconOffset))));
    const float bandRing = (std::max)(cardinalRing, rimIconRing);

    // disc fully off-screen, inset by the outer band so letters and icons stay visible.
    const auto axisMax = [&](float a_disp) {
        return (std::max)(bandRing, a_disp - 2.0f * kGlanceRadius - bandRing);
    };
    const float maxX = axisMax(disp.x);
    const float maxY = axisMax(disp.y);
    // Settings sliders read these as their max (see GlanceBounds.h).
    GlanceBounds::maxPosX.store(static_cast<int>(std::floor(maxX)));
    GlanceBounds::maxPosY.store(static_cast<int>(std::floor(maxY)));
    const float posX = std::clamp(static_cast<float>(settings->navGlancePosX), bandRing, maxX);
    const float posY = std::clamp(static_cast<float>(settings->navGlancePosY), bandRing, maxY);
    const ImVec2 center(posX + kGlanceRadius, posY + kGlanceRadius);

    const float kGlanceSquareRounding = UIScale::Px(10.0f);
    const float halfSize = kGlanceRadius;
    const bool square = settings->navGlanceShape == 1;
    const bool followCamera = settings->navGlanceOrientation == 1;
    const MapDraw::RoundedRectBoundary boundary{
        center,
        halfSize,
        square ? kGlanceSquareRounding : halfSize
    };

    // The engine snapshot contains transparent pixels. Keep the same strong
    // backfill opacity as Inspect so both surfaces composite consistently.
    const ImU32 bgFill = FadeCol(IM_COL32(10, 12, 14, 230), a_alpha);
    static RadarOutline s_radarEdge;
    const float edgeOut = showRimBand ? rimBandWidth : 0.0f;
    const CardSurface::Shape* gildedEdge = nullptr;
    if (settings->navGlanceGilded) {
        gildedEdge = &s_radarEdge.Keep(ImVec2(boundary.Min().x - edgeOut, boundary.Min().y - edgeOut),
                                       ImVec2(boundary.Max().x + edgeOut, boundary.Max().y + edgeOut),
                                       square ? boundary.rounding : halfSize + edgeOut, UIScale::Master());
        if (settings->bgShadow) CardSurface::DrawSoftShadow(dl, *gildedEdge, a_alpha);
    }
    if (showRimBand && gildedEdge) {
        static RadarOutline s_ringInside;
        const ImU32 ringCol = FadeCol(IM_COL32(settings->navGlanceRimBandR, settings->navGlanceRimBandG,
                                               settings->navGlanceRimBandB, settings->navGlanceRimBandA), a_alpha);
        DrawGildedRing(dl, s_ringInside.Keep(boundary.Min(), boundary.Max(), boundary.rounding, UIScale::Master()),
                       *gildedEdge, ringCol, a_alpha);
    } else if (showRimBand) {
        // A stroke, since a fill would show through the disc's transparent pixels.
        const ImU32 bandCol = FadeCol(IM_COL32(settings->navGlanceRimBandR, settings->navGlanceRimBandG,
                                               settings->navGlanceRimBandB, settings->navGlanceRimBandA), a_alpha);
        const ImU32 bandEdge = FadeCol(IM_COL32(settings->navGlanceBorderR, settings->navGlanceBorderG,
                                                settings->navGlanceBorderB, 110), a_alpha);
        const float edgeW = UIScale::Px(1.0f);
        const float midOffset = rimBandWidth * 0.5f;
        if (square) {
            const ImVec2 outerMin(boundary.Min().x - rimBandWidth, boundary.Min().y - rimBandWidth);
            const ImVec2 outerMax(boundary.Max().x + rimBandWidth, boundary.Max().y + rimBandWidth);
            // Ring fill keeps the outer corner at the map's rounding; a thick AddRect breaks the corners.
            const float r = boundary.rounding;
            constexpr int kArcSegs = 8;
            constexpr int kPts = 4 * (kArcSegs + 1);
            ImVec2 outerPts[kPts];
            ImVec2 innerPts[kPts];
            const ImVec2 inMin = boundary.Min();
            const ImVec2 inMax = boundary.Max();
            const ImVec2 outC[4] = { { outerMin.x + r, outerMin.y + r }, { outerMax.x - r, outerMin.y + r },
                                     { outerMax.x - r, outerMax.y - r }, { outerMin.x + r, outerMax.y - r } };
            const ImVec2 inC[4] = { { inMin.x + r, inMin.y + r }, { inMax.x - r, inMin.y + r },
                                    { inMax.x - r, inMax.y - r }, { inMin.x + r, inMax.y - r } };
            const float startAng[4] = { IM_PI, 1.5f * IM_PI, 0.0f, 0.5f * IM_PI };
            for (int c = 0; c < 4; ++c) {
                for (int s = 0; s <= kArcSegs; ++s) {
                    const float a = startAng[c] + 0.5f * IM_PI * static_cast<float>(s) / kArcSegs;
                    const ImVec2 d(std::cos(a) * r, std::sin(a) * r);
                    outerPts[c * (kArcSegs + 1) + s] = ImVec2(outC[c].x + d.x, outC[c].y + d.y);
                    innerPts[c * (kArcSegs + 1) + s] = ImVec2(inC[c].x + d.x, inC[c].y + d.y);
                }
            }
            const ImVec2 uv = dl->_Data->TexUvWhitePixel;
            dl->PrimReserve(kPts * 6, kPts * 4);
            for (int i = 0; i < kPts; ++i) {
                const int j = (i + 1) % kPts;
                dl->PrimQuadUV(outerPts[i], outerPts[j], innerPts[j], innerPts[i], uv, uv, uv, uv, bandCol);
            }
            dl->AddRect(outerMin, outerMax, bandEdge, r, edgeW);
        } else {
            dl->AddCircle(center, halfSize + midOffset, bandCol, 96, rimBandWidth);
            dl->AddCircle(center, halfSize + rimBandWidth, bandEdge, 96, edgeW);
        }
    }
    if (square) {
        dl->AddRectFilled(boundary.Min(), boundary.Max(), bgFill, boundary.rounding);
    } else {
        dl->AddCircleFilled(center, halfSize, bgFill, 64);
    }

    perfLaps.Mark("setup");

    SnapshotProjection snap;
    {
        std::lock_guard<std::mutex> lock(_snapshotMutex);
        snap = _snapshot;
    }
    {
        const char* backdropResult = "invalid snapshot";
        ImVec2 diagUV0{}, diagUV1{};
        const bool snapSameSpace = f.isExterior
            ? (snap.isExterior && snap.worldSpaceID == f.worldSpaceID)
            : (!snap.isExterior && snap.cellID == f.cellID);
        if (snap.valid) backdropResult = !snap.srv ? "missing SRV" : !snapSameSpace ? "wrong space" : "projection failed";
        if (snap.valid && snap.srv && snapSameSpace) {
            const float glanceWorldRadius = settings->navGlanceRange(f.isExterior);

            // UV center = player world pos projected into the snapshot's 0..1 UV box.
            ImVec2 uvCenter;
            const bool haveCenter = ProjectWithSnapshot(
                snap, f.playerPos, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), uvCenter);
            RE::NiPoint3 edgeWorldX = f.playerPos;
            edgeWorldX.x += glanceWorldRadius;
            RE::NiPoint3 edgeWorldY = f.playerPos;
            edgeWorldY.y += glanceWorldRadius;
            ImVec2 uvEdgeX, uvEdgeY;
            const bool haveEdgeX = ProjectWithSnapshot(
                snap, edgeWorldX, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), uvEdgeX);
            const bool haveEdgeY = ProjectWithSnapshot(
                snap, edgeWorldY, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), uvEdgeY);

            if (haveCenter && haveEdgeX && haveEdgeY) {
                backdropResult = "degenerate or nonfinite crop extent";
                // A, B = UV images of the two equal-length orthogonal world
                // vectors = columns of the world->UV rotation+scale map.
                const float Ax = uvEdgeX.x - uvCenter.x;
                const float Ay = uvEdgeX.y - uvCenter.y;
                const float Bx = uvEdgeY.x - uvCenter.x;
                const float By = uvEdgeY.y - uvCenter.y;
                // Per-axis half-extent that covers glanceWorldRadius in every
                // world direction. Zero-north reduces to |Ax| / |By|.
                const float uHalf = std::sqrt(Ax * Ax + Bx * Bx);
                const float vHalf = std::sqrt(Ay * Ay + By * By);
                if (uHalf > 1e-4f && vHalf > 1e-4f) {
                    // Clamp the crop to [0,1] per axis. Near a cell edge this leaves
                    // the player off-center rather than sampling outside the texture.
                    ImVec2 uv0(uvCenter.x - uHalf, uvCenter.y - vHalf);
                    ImVec2 uv1(uvCenter.x + uHalf, uvCenter.y + vHalf);
                    uv0.x = std::clamp(uv0.x, 0.0f, 1.0f);
                    uv0.y = std::clamp(uv0.y, 0.0f, 1.0f);
                    uv1.x = std::clamp(uv1.x, 0.0f, 1.0f);
                    uv1.y = std::clamp(uv1.y, 0.0f, 1.0f);
                    diagUV0 = uv0;
                    diagUV1 = uv1;
                    backdropResult = (uv1.x > uv0.x && uv1.y > uv0.y)
                        ? "image submitted" : "image submitted with empty or nonfinite crop";

                    auto* easeDraw = MinimapSnapshotTransition::BeginDraw(dl, snap);
                    auto* imageSRV = MinimapSnapshotTransition::DrawSRV(snap);
                    if (followCamera) {
                        const float c = std::cos(f.cameraAngle);
                        const float s = std::sin(f.cameraAngle);
                        const ImVec2 uvRight((c * Ax - s * Bx) / kGlanceRadius,
                                             (c * Ay - s * By) / kGlanceRadius);
                        const ImVec2 uvDown((-s * Ax - c * Bx) / kGlanceRadius,
                                            (-s * Ay - c * By) / kGlanceRadius);
                        if (!DrawRotatedGlanceBackdrop(
                                dl, boundary, square, uvCenter, uvRight, uvDown,
                                imageSRV, FadeCol(MapDraw::kGlanceBackdropTint, a_alpha))) {
                            backdropResult = "outside snapshot UV";
                        }
                    } else {
                        dl->AddImageRounded(reinterpret_cast<ImTextureID>(imageSRV),
                                            boundary.Min(), boundary.Max(), uv0, uv1,
                                            FadeCol(MapDraw::kGlanceBackdropTint, a_alpha),
                                             boundary.rounding, ImDrawFlags_RoundCornersAll);
                    }
                    MinimapSnapshotTransition::EndDraw(dl, easeDraw);

                    if (!_glanceBackdropActive) {
                        _glanceBackdropActive = true;
                        SKSE::log::info(
                            "MinimapRenderer: Glance backdrop active. worldRadius={} uvCenter=({:.3f},{:.3f}) uHalf={:.3f} vHalf={:.3f} uv=({:.3f},{:.3f})-({:.3f},{:.3f})",
                            glanceWorldRadius, uvCenter.x, uvCenter.y, uHalf, vHalf,
                            uv0.x, uv0.y, uv1.x, uv1.y);
                    }
                }
            }
        } else {
            _glanceBackdropActive = false;
        }
        if (settings->minimapSnapshotLog) {
            static std::chrono::steady_clock::time_point lastDiag{};
            const auto now = std::chrono::steady_clock::now();
            if (now - lastDiag >= std::chrono::seconds(5)) {
                lastDiag = now;
                SKSE::log::info("MinimapSnapshot: Glance result={} currentCell={:08X} snapshotCell={:08X} currentWorld={:08X} snapshotWorld={:08X} srv={} alpha={} uv=({},{})-({},{}) pending={}",
                    backdropResult, f.cellID, snap.cellID, f.worldSpaceID, snap.worldSpaceID,
                    static_cast<void*>(snap.srv), a_alpha, diagUV0.x, diagUV0.y, diagUV1.x, diagUV1.y, _refreshPending.load());
            }
        }
    }

    perfLaps.Mark("backdrop");

    const bool glanceBackdropShown = snap.valid && snap.srv &&
        (f.isExterior ? (snap.isExterior && snap.worldSpaceID == f.worldSpaceID)
                      : (!snap.isExterior && snap.cellID == f.cellID));
    const float glanceNorthRot = glanceBackdropShown ? snap.northRot : 0.0f;
    const float glanceRotation = followCamera ? f.cameraAngle : glanceNorthRot;
    AutomationTelemetry::Radar(f.playerPos, a_alpha, center, kGlanceRadius, glanceScale, glanceRotation);

    // Combat pulse: rim lerps gold->red on _combatFade, red breathes with a
    // ~1.4s sine and thickens slightly so it reads without being loud.
    {
        const float combatT = SmoothstepLocal(_combatFade);
        const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.5f);
        const float redT = combatT * (0.45f + 0.55f * pulse);
        // Radar border color is the lerp base; combat drives it to red.
        const ImU32 rimCol = MapDraw::LerpColor(IM_COL32(settings->navGlanceBorderR, settings->navGlanceBorderG,
                                                         settings->navGlanceBorderB, settings->navGlanceBorderA),
                                                MapTheme::kCombatBorder, redT);
        const float rimW = UIScale::Px(1.5f + 1.0f * combatT * pulse);
        if (gildedEdge) CardSurface::DrawGildedEdge(dl, *gildedEdge, FadeCol(settings->PanelGoldCol(), a_alpha));
        const float rimAlpha = showRimBand || gildedEdge ? a_alpha * combatT : a_alpha;
        if (square) {
            dl->AddRect(boundary.Min(), boundary.Max(), FadeCol(rimCol, rimAlpha), boundary.rounding, rimW);
        } else {
            dl->AddCircle(center, halfSize, FadeCol(rimCol, rimAlpha), 64, rimW);
        }
    }

    perfLaps.Mark("rimSetup");

    std::vector<std::vector<ImVec2>> visibleSegments;
    std::vector<std::vector<float>> visibleSegmentZ;
    const bool showTrail = settings->enablePathTracking && settings->navGlanceShowTrail;
    if (showTrail) {
        visibleSegments.reserve(f.segments.size());
        visibleSegmentZ.reserve(f.segments.size());
        for (const auto& seg : f.segments) {
            std::vector<ImVec2> pts;
            std::vector<float>  ptsZ;
            pts.reserve(seg.size());
            ptsZ.reserve(seg.size());
            for (const auto& p : seg) {
                ImVec2 rp = WorldToGlance(p, f.playerPos, glanceScale, glanceRotation);
                pts.emplace_back(center.x + rp.x, center.y + rp.y);
                ptsZ.push_back(p.z);
            }
            if (!pts.empty()) {
                visibleSegments.push_back(std::move(pts));
                visibleSegmentZ.push_back(std::move(ptsZ));
            }
        }
    }
    if (showTrail) {
        MapDraw::DrawPathTrail(dl, visibleSegments,
                               TrailHeadNearPlayer(f.segments, f.playerPos),
                               PathTracker::GetSingleton()->IsTracking(),
                               center, halfSize,
                               0.0f, true, nullptr,
                               0,
                               a_alpha,
                               &visibleSegmentZ, f.playerPos.z,
                               &boundary);
    }

    perfLaps.Mark("trail");
    if (settings->navRouteEnabled && settings->navRouteShowRadar) {
        const auto route = NavRoute::GetRoute();
        auto* radarWorld = f.isExterior ? RE::TESForm::LookupByID<RE::TESWorldSpace>(f.worldSpaceID) : nullptr;
        const RE::FormID radarSpace = f.isExterior ? f.worldSpaceID : f.cellID;
        if (route.spaceID == radarSpace && route.points.size() >= 2) {
            const auto perfStart = std::chrono::steady_clock::now();
            auto toRadar = [&](const std::vector<RE::NiPoint3>& a_world, std::vector<ImVec2>& a_pts, std::vector<float>& a_arcs, float& a_arc) {
                for (std::size_t i = 0; i < a_world.size(); ++i) {
                    if (i > 0) a_arc += std::hypot(a_world[i].x - a_world[i - 1].x, a_world[i].y - a_world[i - 1].y);
                    const ImVec2 rp = WorldToGlance(a_world[i], f.playerPos, glanceScale, glanceRotation);
                    a_pts.emplace_back(center.x + rp.x, center.y + rp.y);
                    a_arcs.push_back(a_arc);
                }
            };
            float arc = 0.0f;
            std::vector<ImVec2> pts, restPts;
            std::vector<float> arcs, restArcs;
            toRadar(route.points, pts, arcs, arc);
            toRadar(NavRoute::RestPoints(route, radarWorld), restPts, restArcs, arc);

            MapDraw::RouteTrailStyle style;
            style.line = FadeCol(IM_COL32(settings->navRouteColorR, settings->navRouteColorG, settings->navRouteColorB, settings->navRouteColorA), a_alpha);
            style.glow = FadeCol(IM_COL32(settings->navRouteGlowR, settings->navRouteGlowG, settings->navRouteGlowB, settings->navRouteGlowA), a_alpha);
            style.chevron = FadeCol(IM_COL32(settings->navRouteChevronR, settings->navRouteChevronG, settings->navRouteChevronB, settings->navRouteChevronA), a_alpha);
            const float width = UIScale::Px(settings->navRouteThickness);
            const float timeNow = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const float clipRadius = square ? 1e9f : halfSize;
            const float routeEndArc = arc;
            dl->PushClipRect(boundary.Min(), boundary.Max(), true);
            for (const auto& run : ClipRouteToCircle(pts, arcs, center, clipRadius)) {
                MapDraw::DrawRouteTrail(dl, run.pts, run.arcs, {}, {}, style, width, UIScale::Master(), timeNow, routeEndArc, "glanceRoute");
            }
            for (const auto& run : ClipRouteToCircle(restPts, restArcs, center, clipRadius)) {
                MapDraw::DrawRouteTrail(dl, {}, {}, run.pts, run.arcs, style, width, UIScale::Master(), timeNow, routeEndArc, "glanceRoute");
            }
            dl->PopClipRect();

            if (settings->navRouteLog) {
                static double perfSum = 0.0, perfWorst = 0.0;
                static int perfFrames = 0;
                const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - perfStart).count();
                perfSum += us;
                perfWorst = (std::max)(perfWorst, us);
                if (++perfFrames >= 300) {
                    SKSE::log::info("[NavRoute] radar draw over 300 frames: mean={:.1f}us worst={:.1f}us points={} rest={}",
                                    perfSum / perfFrames, perfWorst, pts.size(), restPts.size());
                    perfSum = perfWorst = 0.0;
                    perfFrames = 0;
                }
            }
        }
    }

    perfLaps.Mark("route");

    const bool glanceSnapSameSpace = f.isExterior
        ? (snap.isExterior && snap.worldSpaceID == f.worldSpaceID)
        : (!snap.isExterior && snap.cellID == f.cellID);
    const auto& entityVisuals = MinimapEntityTransition::Update(snap, f);
    perfLaps.Mark("entityFade");
    const bool perfOn = NavPerf::Enabled();
    using PerfClock = std::chrono::steady_clock;
    double iconLookupMs = 0.0, iconDrawMs = 0.0;
    int entitiesDrawn = 0;
    std::vector<ID3D11ShaderResourceView*> iconsUsed;
    if (snap.valid && glanceSnapSameSpace) {
        auto* s = Settings::GetSingleton();
        if (s->GlanceAnyEntity()) {
            const float iconSz = UIScale::Px(static_cast<float>(s->navGlanceEntityIconSize));
            const float sizeScale = iconSz / 7.0f;
            const float half = iconSz * 0.5f;
            const float fxPad = MapDraw::IconFxBoundaryExtent(iconSz, iconSz);
            const float entityExtent = std::hypot(half + fxPad, half + fxPad);
            for (const auto& visual : entityVisuals) {
                const auto& e = visual.marker;
                if (!e.discovered) continue;  // proximity fog: never seen it yet
                if (!s->GlanceSubEnabled(e.category, e.subCategory)) continue;  // flat per-view subtype gate
                float lootAlpha = 1.0f;
                if (!HolderLootAlpha(e, lootAlpha)) continue;

                ImVec2 rp = WorldToGlance(e.position, f.playerPos, glanceScale, glanceRotation);
                const ImVec2 projected(center.x + rp.x, center.y + rp.y);
                if (!boundary.Contains(projected, entityExtent)) continue;  // off-radar: don't draw
                const float edgeAlpha = e.category == EntityMarkerSource::Category::Door ? 1.0f :
                    MinimapEntityTransition::EdgeAlpha(boundary, projected, entityExtent, UIScale::Px(12.0f));
                const float entityAlpha = a_alpha * visual.alpha * edgeAlpha * lootAlpha;
                if (entityAlpha <= 0.0f) continue;
                ImVec2 g = projected;

                const auto lookupStart = perfOn ? PerfClock::now() : PerfClock::time_point{};
                ImU32 doorTint = 0;
                ID3D11ShaderResourceView* icon = DoorDestinationIcon(e, snap.isExterior ? snap.worldSpaceID : snap.cellID, doorTint);
                const bool doorDest = icon != nullptr;
                if (const char* sub = EntityMarkerSource::IconNameFor(e.category, e.subCategory); !icon && sub)
                    icon = TextureManager::GetIconByName(sub);
                if (!icon)
                    icon = TextureManager::GetIconByName(EntityMarkerSource::CategoryIconName(e.category));
                if (perfOn) {
                    iconLookupMs += std::chrono::duration<double, std::milli>(PerfClock::now() - lookupStart).count();
                    ++entitiesDrawn;
                    if (icon && std::find(iconsUsed.begin(), iconsUsed.end(), icon) == iconsUsed.end())
                        iconsUsed.push_back(icon);
                }
                if (icon) {
                    const auto drawStart = perfOn ? PerfClock::now() : PerfClock::time_point{};
                    const float side = doorDest ? UIScale::Px(static_cast<float>(s->navGlanceDoorIconSize)) : iconSz;
                    MapDraw::DrawEntityIconBadge(dl, icon, g, side, entityAlpha,
                                                 e.category != EntityMarkerSource::Category::Door, doorTint);
                    if (perfOn)
                        iconDrawMs += std::chrono::duration<double, std::milli>(PerfClock::now() - drawStart).count();
                    continue;
                }

                // Fallback: PNG missing/failed to load, draw the old vector glyph.
                using Cat = EntityMarkerSource::Category;
                switch (e.category) {
                    case Cat::Corpse: {
                        // White X, ~70% of Inspect (arm 4 -> 3, stroke 2 -> 1.5).
                        const float arm = 3.0f * sizeScale;
                        dl->AddLine(ImVec2(g.x - arm, g.y - arm), ImVec2(g.x + arm, g.y + arm), FadeCol(MapTheme::kEntityCorpse, entityAlpha), UIScale::Px(1.5f));
                        dl->AddLine(ImVec2(g.x - arm, g.y + arm), ImVec2(g.x + arm, g.y - arm), FadeCol(MapTheme::kEntityCorpse, entityAlpha), UIScale::Px(1.5f));
                        break;
                    }
                    case Cat::Door: {
                        // Tan vertical rounded rect, ~70% (5x9 -> 3.5x6.5).
                        const float hw = 1.75f * sizeScale, hh = 3.25f * sizeScale;
                        dl->AddRectFilled(ImVec2(g.x - hw, g.y - hh), ImVec2(g.x + hw, g.y + hh),
                                          FadeCol(MapTheme::kEntityDoor, entityAlpha), UIScale::Px(1.0f));
                        break;
                    }
                    case Cat::Container: {
                        // Orange square, ~70% (7 -> 5), filled + outline.
                        const float hs = 2.5f * sizeScale;
                        dl->AddRectFilled(ImVec2(g.x - hs, g.y - hs), ImVec2(g.x + hs, g.y + hs),
                                          FadeCol(MapTheme::kEntityContainer, entityAlpha));
                        dl->AddRect(ImVec2(g.x - hs, g.y - hs), ImVec2(g.x + hs, g.y + hs),
                                    FadeCol(IM_COL32(20, 15, 5, 235), entityAlpha));
                        break;
                    }
                    case Cat::LooseLoot: {
                        // Orange dot, ~70% (4 -> 3).
                        MapDraw::DrawDotFx(dl, g, 3.0f * sizeScale, FadeCol(MapTheme::kEntityLoot, entityAlpha));
                        break;
                    }
                    case Cat::Ingredient: {
                        // Green dot, matches the loot dot's ~70% scale.
                        MapDraw::DrawDotFx(dl, g, 3.0f * sizeScale, FadeCol(MapTheme::kEntityIngredient, entityAlpha));
                        break;
                    }
                }
            }
        }
    }

    if (perfOn && entitiesDrawn > 0) {
        NavPerf::AddPart("glance", "entityIconLookup", iconLookupMs);
        NavPerf::AddPart("glance", "entityIconDraw", iconDrawMs);
        NavPerf::Count("glanceEntitiesDrawn", entitiesDrawn);
        NavPerf::Count("glanceEntityIcons", static_cast<int>(iconsUsed.size()));
    }
    perfLaps.Mark("entities");
    struct RimEnemy {
        RE::FormID id;
        RE::NiPoint3 position;
        ImVec2 at;
        ImU32 color;
    };
    std::vector<RimEnemy> rimEnemies;
    std::vector<ThreatArc> rimEnemyArcs;
    const float rimEnemyRadius = UIScale::Px(static_cast<float>(settings->navGlanceActorDotSize));
    const float rimEnemyExtent = rimEnemyRadius + UIScale::Px(1.5f - static_cast<float>(settings->navGlanceHostileTrackOffset));
    const bool enemiesShareTrack = std::abs(rimEnemyExtent - kGlanceRimMarkerInset) <
        rimEnemyRadius + UIScale::Px(static_cast<float>(settings->navGlancePinSize) * 0.5f);

    if (Settings::GetSingleton()->navActorAnyVisible()) {
        auto* s = Settings::GetSingleton();
        const float actorDotRadius = UIScale::Px(static_cast<float>(s->navGlanceActorDotSize));
        const float actorExtent = actorDotRadius + UIScale::Px(1.5f);
        const float hostileExtent = rimEnemyExtent;
        using Al = ActorMarkerSource::ActorMarker::Allegiance;

        // Threat arcs: a crowded off-radar group becomes one arc, smaller groups stay dots.
        std::unordered_set<RE::FormID> arcMembers;
        std::vector<ThreatArc> threatArcs;
        const bool arcsOn = s->navActorHostileArcs && s->navActorShowHostile && s->navActorHostilesOnRim;
        if (arcsOn) {
            std::vector<ThreatPoint> threats;
            for (const auto& [formID, ghost] : _actorGhosts) {
                if (Al::Hostile != ghost.allegiance || ghost.alpha <= 0.0f) continue;
                const ImVec2 rp = WorldToGlance(ghost.position, f.playerPos, glanceScale, glanceRotation);
                const bool offRadar = !boundary.Contains(ImVec2(center.x + rp.x, center.y + rp.y), hostileExtent);
                if (!offRadar && ghost.arcBlend <= 0.0f) continue;
                threats.push_back({ formID, std::atan2(rp.y, rp.x), ghost.arcBlend * ghost.alpha,
                                    std::hypot(ghost.position.x - f.playerPos.x, ghost.position.y - f.playerPos.y),
                                    ghost.engaged, ghost.arcBlend >= 0.5f, offRadar });
            }
            BuildThreatArcs(threats, static_cast<float>(s->navActorHostileArcMergeAngle) * 0.01745329f,
                            s->navActorHostileArcMinEnemies, arcMembers, threatArcs);
        }
        const float arcBlendStep = ImGui::GetIO().DeltaTime / 0.25f;

        // Thin ring through the dot centers, so the track and an arc's curve are visible.
        if (s->navActorShowHostile && s->navActorHostilesOnRim) {
            constexpr float kTrackRingAlpha = 0.3f;
            const ImU32 ringCol = FadeCol(IM_COL32(s->navGlanceBorderR, s->navGlanceBorderG,
                                                   s->navGlanceBorderB, s->navGlanceBorderA), a_alpha * kTrackRingAlpha);
            const float ringHalf = (std::max)(1.0f, halfSize - hostileExtent);
            if (square) {
                const float ringRound = (std::max)(0.0f, boundary.rounding - hostileExtent);
                dl->AddRect(ImVec2(center.x - ringHalf, center.y - ringHalf), ImVec2(center.x + ringHalf, center.y + ringHalf),
                            ringCol, ringRound, UIScale::Px(1.0f));
            } else {
                dl->AddCircle(center, ringHalf, ringCol, 64, UIScale::Px(1.0f));
            }
        }

        for (auto& [formID, ghost] : _actorGhosts) {
            if (Al::Ally == ghost.allegiance && !s->navActorShowAlly) continue;
            if (Al::Hostile == ghost.allegiance && !s->navActorShowHostile) continue;
            if (Al::Neutral == ghost.allegiance && !s->navActorShowNeutral) continue;
            if (Al::Animal == ghost.allegiance && !s->navActorShowAnimal) continue;

            ghost.arcBlend = std::clamp(ghost.arcBlend + (arcMembers.count(formID) ? arcBlendStep : -arcBlendStep),
                                        0.0f, 1.0f);

            ImVec2 rp = WorldToGlance(ghost.position, f.playerPos, glanceScale, glanceRotation);
            const ImVec2 projected(center.x + rp.x, center.y + rp.y);
            ImVec2 g = projected;
            bool onTrack = false;
            const float extent = Al::Hostile == ghost.allegiance ? hostileExtent : actorExtent;
            if (!boundary.Contains(projected, extent)) {
                // Enemies hold the inner track until Enemy Range fades them; same extent as the test.
                if (Al::Hostile != ghost.allegiance || !s->navActorHostilesOnRim) continue;
                g = boundary.ClampFromCenter(projected, extent);
                onTrack = true;
            }
            const float dotAlpha = a_alpha * ghost.alpha * (1.0f - ghost.arcBlend);
            if (dotAlpha <= 0.0f) continue;

            const ImU32 col = Al::Ally == ghost.allegiance ? MapTheme::kActorAlly
                             : Al::Hostile == ghost.allegiance ? (ghost.engaged ? MapTheme::kActorHostile : MapTheme::kActorHostileIdle)
                             : Al::Animal == ghost.allegiance ? MapTheme::kActorAnimal
                             : MapTheme::kActorNeutral;
            if (onTrack && enemiesShareTrack) {
                rimEnemies.push_back({ formID, ghost.position, g, FadeCol(col, dotAlpha) });
                continue;
            }
            // ghost.alpha carries fade-in AND fade-out (merge fade machine).
            MapDraw::DrawDotFx(dl, g, actorDotRadius, FadeCol(col, dotAlpha));
        }
        if (enemiesShareTrack) {
            rimEnemyArcs = std::move(threatArcs);
        } else {
            DrawThreatArcs(dl, boundary, threatArcs, settings->navGlanceRange(f.isExterior), s->navHostileRangeUnits(),
                       hostileExtent, a_alpha);
        }
    }

    perfLaps.Mark("actors");
    auto* directQuestSrv = TextureManager::GetIconByName("activemarker");
    auto* doorQuestSrv = TextureManager::GetIconByName("active");
    const auto questSrvFor = [&](bool a_isDoor) {
        return a_isDoor ? doorQuestSrv : (directQuestSrv ? directQuestSrv : doorQuestSrv);
    };
    const int maxQuest = settings->navMaxQuestMarkers;
    std::vector<QuestDrawCandidate> questCandidates;
    if (maxQuest > 0 && (directQuestSrv || doorQuestSrv)) {
        questCandidates.reserve(f.questTargets.size());
        for (std::size_t i = 0; i < f.questTargets.size(); ++i) {
            const auto& quest = f.questTargets[i];
            if (!questSrvFor(quest.isDoor)) continue;
            const ImVec2 rp = WorldToGlance(quest.position, f.playerPos, glanceScale, glanceRotation);
            const ImVec2 projected(center.x + rp.x, center.y + rp.y);
            const bool inView = boundary.Contains(projected, rimMarkerEdge);
            const ImVec2 drawPos = inView
                ? projected
                : boundary.ClampFromCenter(projected, kGlanceRimMarkerInset);
            const float dx = quest.position.x - f.playerPos.x;
            const float dy = quest.position.y - f.playerPos.y;
            questCandidates.push_back({ &quest, drawPos, dx * dx + dy * dy, i, inView });
        }
        std::sort(questCandidates.begin(), questCandidates.end());
        if (questCandidates.size() > static_cast<std::size_t>(maxQuest)) {
            questCandidates.erase(questCandidates.begin() + maxQuest, questCandidates.end());
        }
    }

    perfLaps.Mark("questPick");

    static RimFocusAnim s_rimFocus;
    static RadarLabel s_radarLabel;
    const float labelDt = ImGui::GetIO().DeltaTime;
    RE::FormID labelId = 0;
    std::string labelName = f.locationName;
    std::string labelText = f.locationName;
    std::string labelSubtitle;
    std::vector<LabelRow> labelMoreRows;
    std::string focusDistance;
    ID3D11ShaderResourceView* labelIcon = nullptr;
    ImU32 labelIconTint = IM_COL32(255, 255, 255, 0);
    bool labelDimmed = false;
    bool labelIsObjective = false;

    const auto rim = (f.isExterior && settings->navRimMarkersEnabled) ? RimMarkerSource::Get() : nullptr;
    const bool rimValid = rim && rim->worldSpaceID == f.worldSpaceID;
    const bool rimHidden = settings->navRimMarkersHideInCombat && _rimCombatFade < 1.0f;
    static const std::vector<RimMarkerSource::Entry> kNoRimEntries;

    RimMarkerSource::Entry destination;
    std::vector<RimMarkerSource::Entry> questEntries;
    std::vector<std::vector<LabelRow>> questMoreRows;
    std::vector<RimMarkerSource::Entry> doorEntries;
    std::vector<const EntityMarkerSource::EntityMarker*> doorMarkers;
    std::vector<const RimMarkerSource::Entry*> priorityEntries;
    const RimMarkerSource::Entry* look = nullptr;
    if (settings->navGlanceShowLabel) {
        std::shared_ptr<const std::vector<ActiveQuestRow>> radarRows;
        if (maxQuest > 0 && !f.questTargets.empty()) {
            QuestTracker::GetSingleton()->RequestRadarRefresh();
            radarRows = QuestTracker::GetSingleton()->GetRadarRows();
        }
        const auto matchRows = [&](RE::FormID a_refID) {
            std::vector<const ActiveQuestRow*> matches;
            if (!radarRows || a_refID == 0) return matches;
            for (const auto& row : *radarRows) {
                if (std::ranges::find(row.compassRefIDs, a_refID) == row.compassRefIDs.end()) continue;
                const bool listed = !row.isMiscellaneous && std::ranges::any_of(matches, [&](const ActiveQuestRow* m) {
                    return !m->isMiscellaneous && m->questID == row.questID;
                });
                if (!listed) matches.push_back(&row);
            }
            return matches;
        };

        const auto objectiveLines = [&](RE::FormID a_refID, RE::FormID a_questID) {
            constexpr std::size_t kMaxLines = 2;
            std::vector<std::string> lead;
            std::vector<std::string> passing;
            for (const auto& row : *radarRows) {
                if (row.isMiscellaneous || row.questID != a_questID || row.objectiveText.empty()) continue;
                if (std::ranges::find(row.compassRefIDs, a_refID) == row.compassRefIDs.end()) continue;
                const bool isLead = std::ranges::find(row.leadRefIDs, a_refID) != row.leadRefIDs.end();
                auto& lines = isLead ? lead : passing;
                std::string line = TruncateUtf8(row.objectiveText, 48);
                if (std::ranges::find(lines, line) == lines.end()) lines.push_back(std::move(line));
            }
            const auto& lines = lead.empty() ? passing : lead;
            std::string text;
            for (std::size_t i = 0; i < lines.size() && i < kMaxLines; ++i) {
                if (i > 0) text += '\n';
                text += lines[i];
            }
            return text;
        };

        if (settings->questRowLog && radarRows) {
            static std::unordered_map<RE::FormID, int> lastMatches;
            if (lastMatches.size() > 256) lastMatches.clear();
            for (const auto& marker : f.questTargets) {
                const auto rows = matchRows(marker.refID);
                const int matches = static_cast<int>(rows.size());
                const auto it = lastMatches.find(marker.refID);
                if (it == lastMatches.end() || it->second != matches) {
                    lastMatches[marker.refID] = matches;
                    std::string objectives = rows.empty() ? std::string() : objectiveLines(marker.refID, rows.front()->questID);
                    std::ranges::replace(objectives, '\n', '|');
                    logger::info("[QuestLabel] marker ref={:08X} door={} matches={} objectives=\"{}\"",
                                 marker.refID, marker.isDoor, matches, objectives);
                }
            }
        }

        auto* playerWorld = f.isExterior ? RE::TESForm::LookupByID<RE::TESWorldSpace>(f.worldSpaceID) : nullptr;
        const bool hasDestination = std::ranges::any_of(f.markers, [&](const MapMarker& m) {
            const bool sameSpace = f.isExterior ? CompassHook::WorldMatches(playerWorld, m.worldSpaceID)
                                                : (m.worldSpaceID == 0 && m.cellID == f.cellID);
            if (!m.isDestination || !sameSpace) return false;
            destination.position = m.position;
            destination.formID = kDestinationFocusId;
            destination.name = ResolveMarkerName(m);
            destination.priority = true;
            return true;
        });

        if (radarRows) {
            questEntries.reserve(questCandidates.size());
            for (const auto& c : questCandidates) {
                std::vector<LabelRow> rows;
                for (const auto* match : matchRows(c.marker->refID)) {
                    LabelRow row;
                    row.sentence = match->name.empty();
                    row.title = TruncateUtf8(row.sentence ? match->objectiveText : match->name, 48);
                    if (row.title.empty()) continue;
                    if (!row.sentence) row.description = objectiveLines(c.marker->refID, match->questID);
                    row.icon = questSrvFor(c.marker->isDoor);
                    rows.push_back(std::move(row));
                }
                if (rows.empty()) continue;
                constexpr std::size_t kMaxQuestRows = 2;
                if (rows.size() > kMaxQuestRows) {
                    const std::size_t hidden = rows.size() - kMaxQuestRows;
                    rows.resize(kMaxQuestRows);
                    LabelRow more;
                    more.title = LocalizationManager::Format("StatCard.More", hidden);
                    more.sentence = true;
                    more.moreCount = true;
                    rows.push_back(std::move(more));
                }
                RimMarkerSource::Entry e;
                e.position = c.marker->position;
                e.formID = c.marker->refID;
                e.name = rows.front().title;
                e.subtitle = rows.front().description;
                e.priority = true;
                e.questIcon = c.marker->isDoor ? 2 : 1;
                e.sentence = rows.front().sentence;
                questEntries.push_back(std::move(e));
                rows.erase(rows.begin());
                questMoreRows.push_back(std::move(rows));
            }
        }
        if (hasDestination) priorityEntries.push_back(&destination);
        for (const auto& e : questEntries) priorityEntries.push_back(&e);

        if (snap.valid && glanceSnapSameSpace) {
            for (const auto& visual : entityVisuals) {
                const auto& e = visual.marker;
                if (e.subCategory != EntityMarkerSource::SubCategory::DoorLoad || !e.discovered ||
                    e.destName.empty() || !settings->GlanceSubEnabled(e.category, e.subCategory)) continue;
                RimMarkerSource::Entry door;
                door.position = e.position;
                door.formID = e.formID;
                door.name = e.destName;
                door.priority = true;
                doorEntries.push_back(std::move(door));
                doorMarkers.push_back(&e);
            }
        }
        std::vector<const RimMarkerSource::Entry*> nearDoors;
        nearDoors.reserve(doorEntries.size());
        for (const auto& e : doorEntries) nearDoors.push_back(&e);

        look = PickLookAtMarker(rimValid && !rimHidden ? rim->entries : kNoRimEntries, priorityEntries, nearDoors,
                                f.playerPos, f.cameraAngle, settings->navRimMarkerRange);
    }
    if (look) {
        labelId = look->formID;
        labelName = look->undiscovered ? LocalizationManager::Get("Navigation.Undiscovered") : look->name;
        const auto doorIt = std::ranges::find_if(doorEntries, [&](const auto& d) { return &d == look; });
        const EntityMarkerSource::EntityMarker* lookDoor =
            doorIt != doorEntries.end() ? doorMarkers[static_cast<std::size_t>(doorIt - doorEntries.begin())] : nullptr;
        labelIcon = !settings->navGlanceLabelShowIcon ? nullptr
            : lookDoor ? LabelDoorIcon(*lookDoor, snap.isExterior ? snap.worldSpaceID : snap.cellID, labelIconTint)
            : look->questIcon ? questSrvFor(look->questIcon == 2)
            : look == &destination ? TextureManager::GetIconByName("destination")
                                   : RimMarkerIcon(*look);
        if (!lookDoor && !look->questIcon && look != &destination && look->pngiiColor) {
            const std::uint32_t rgb = look->pngiiColor;
            labelIconTint = IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255);
        }
        labelDimmed = look->dimmed;
        labelIsObjective = look->sentence;
        labelSubtitle = look->subtitle;
        const auto questIt = std::ranges::find_if(questEntries, [&](const auto& q) { return &q == look; });
        if (questIt != questEntries.end()) {
            const auto index = static_cast<std::size_t>(questIt - questEntries.begin());
            labelMoreRows = questMoreRows[index];
            if (!labelIcon) for (auto& row : labelMoreRows) row.icon = nullptr;
        }
        constexpr float kMinDistanceUnits = 350.0f;
        const float dist = std::hypot(look->position.x - f.playerPos.x, look->position.y - f.playerPos.y);
        if (settings->navGlanceLabelShowDistance && dist >= kMinDistanceUnits) {
            float walk = dist;
            bool estimate = false;
            const bool walking = NavRoute::GetWalkingDistance(look->position, walk, estimate);
            focusDistance = (estimate ? "~" : "") +
                            HoverImageRenderer::FormatMarkerDistance(walking ? walk : dist, settings->navGlanceLabelDistanceUnits);
        }
        labelText = focusDistance.empty() || followCamera
            ? labelName
            : std::format("{}, {}", labelName, focusDistance);
    }
    const bool inCombat = static_cast<float>(ImGui::GetTime()) - _lastCombatTime < 1.5f;
    if (!look && !f.isExterior && !inCombat && settings->navGlanceShowLabel && settings->navGlanceLabelNearbyIndoors &&
        snap.valid && glanceSnapSameSpace) {
        using Al = ActorMarkerSource::ActorMarker::Allegiance;
        const auto inReach = [&](const RE::NiPoint3& a_pos) {
            return std::hypot(a_pos.x - f.playerPos.x, a_pos.y - f.playerPos.y) < kNearbyLabelUnits;
        };
        const auto nameOf = [](RE::FormID a_id) -> std::string {
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
            const char* name = ref ? ref->GetDisplayFullName() : nullptr;
            return name ? name : "";
        };
        std::vector<NearbyCandidate> nearby;
        std::vector<NearbyCandidate> nearbyActors;
        for (const auto& visual : entityVisuals) {
            const auto& e = visual.marker;
            if (!e.discovered || visual.alpha <= 0.0f || e.category == EntityMarkerSource::Category::Door) continue;
            if (!settings->GlanceSubEnabled(e.category, e.subCategory) || !inReach(e.position)) continue;
            float lootAlpha = 1.0f;
            if (!HolderLootAlpha(e, lootAlpha)) continue;
            auto name = nameOf(e.formID);
            if (!name.empty()) nearby.push_back({ e.formID, e.position, std::move(name), &e, lootAlpha < 1.0f });
        }
        for (const auto& [id, g] : _actorGhosts) {
            if (g.frozen || g.alpha <= 0.0f || !inReach(g.position)) continue;
            if ((Al::Ally == g.allegiance && !settings->navActorShowAlly) ||
                (Al::Hostile == g.allegiance && !settings->navActorShowHostile) ||
                (Al::Neutral == g.allegiance && !settings->navActorShowNeutral) ||
                (Al::Animal == g.allegiance && !settings->navActorShowAnimal)) continue;
            auto name = nameOf(id);
            if (Al::Hostile == g.allegiance && !name.empty())
                name = std::format("{}, {} {}", name, LocalizationManager::Get("Navigation.LevelAbbrev"), g.level);
            if (!name.empty()) nearbyActors.push_back({ id, g.position, std::move(name), nullptr, false });
        }
        static RE::FormID currentEntity = 0;
        static RE::FormID currentActor = 0;
        const auto* pick = PickLookAtNearby(nearby, f.playerPos, f.cameraAngle, currentEntity);
        if (!pick) pick = PickLookAtNearby(nearbyActors, f.playerPos, f.cameraAngle, currentActor);
        if (pick) {
            labelId = pick->id;
            labelName = pick->name;
            labelText = pick->name;
            labelDimmed = pick->dimmed;
            if (settings->navGlanceLabelShowIcon && pick->entity) {
                const auto& e = *pick->entity;
                if (const char* sub = EntityMarkerSource::IconNameFor(e.category, e.subCategory))
                    labelIcon = TextureManager::GetIconByName(sub);
                if (!labelIcon)
                    labelIcon = TextureManager::GetIconByName(EntityMarkerSource::CategoryIconName(e.category));
            }
        }
    }
    bool enemyLabel = false;
    if (settings->navGlanceShowLabel && settings->navGlanceLabelCombatEnemy &&
        settings->navActorShowHostile &&
        static_cast<float>(ImGui::GetTime()) - _lastCombatTime < 1.5f) {
        if (const auto* enemy = PickLookAtEnemy(_actorGhosts, f.playerPos, f.cameraAngle)) {
            enemyLabel = true;
            labelId = 0xFFFFFFFEu;
            labelName = std::format("{}, {} {}", enemy->name, LocalizationManager::Get("Navigation.LevelAbbrev"), enemy->level);
            labelText = labelName;
            labelIcon = nullptr;
            labelSubtitle.clear();
            labelMoreRows.clear();
            focusDistance.clear();
            labelIsObjective = false;
            labelDimmed = false;
            look = nullptr;
        }
    }
    if (settings->rimMarkerLog && labelId != s_rimFocus.current) {
        logger::info("RimMarkers: focus {:08X} '{}'", labelId, look ? look->name : (enemyLabel ? labelName : ""));
    }
    s_rimFocus.Update(labelId, labelDt);

    if (rimValid) {
        constexpr float kRimUndiscoveredAlpha = 0.5f;
        constexpr float kRimRangeFadeBand = 0.25f;  // Outer quarter of range, so arrivals ease in
        const float pinDiameter = UIScale::Px(static_cast<float>(settings->navGlancePinSize));
        const float pinScale = pinDiameter / (2.0f * MapDraw::kPinRadius);
        const float range = settings->navRimMarkerRange;
        const auto* rimLook = look && !look->priority ? look : nullptr;

        // Rim spacing, in world bearing so turning the camera never reshuffles the result.
        // Solved from true bearings each frame, then eased. Present thread only.
        struct RimSlot {
            RE::FormID id;
            float bearing;
            float angle;
            bool enemy;
        };
        std::vector<RimSlot> rimSlots;
        rimSlots.reserve(rim->entries.size());
        for (const auto& e : rim->entries) {
            const float dx = e.position.x - f.playerPos.x;
            const float dy = e.position.y - f.playerPos.y;
            if (_rimCombatFade <= 0.0f || std::hypot(dx, dy) >= range) continue;
            const ImVec2 rp = WorldToGlance(e.position, f.playerPos, glanceScale, glanceRotation);
            if (boundary.Contains(ImVec2(center.x + rp.x, center.y + rp.y), rimMarkerEdge)) continue;
            const float bearing = std::atan2(dx, dy);
            rimSlots.push_back({ e.formID, bearing, bearing, false });
        }
        if (!rimSlots.empty()) {
            for (const auto& enemy : rimEnemies) {
                const float bearing = std::atan2(enemy.position.x - f.playerPos.x, enemy.position.y - f.playerPos.y);
                rimSlots.push_back({ enemy.id, bearing, bearing, true });
            }
        }
        std::ranges::sort(rimSlots, [](const RimSlot& a, const RimSlot& b) {
            return a.bearing != b.bearing ? a.bearing < b.bearing : a.id < b.id;
        });
        const auto rimSlotCount = rimSlots.size();
        std::unordered_map<RE::FormID, float> rimTargets;
        if (rimSlotCount > 1) {
            constexpr float kTwoPi = 6.2831853f;
            constexpr int kRelaxPasses = 12;  // Each pass only moves neighbours, so a tight stack needs several
            // Face centres are the tightest spot on a square, so this radius holds for both shapes.
            const float rimRadius = (std::max)(1.0f, kGlanceRadius - kGlanceRimMarkerInset);
            const float minGap = (std::min)(1.05f * pinDiameter / rimRadius,
                                            kTwoPi / static_cast<float>(rimSlotCount));
            // Independent of focus: selection reads the drawn position.
            const auto separate = [&](RimSlot& a_low, RimSlot& a_high, float a_wrap) {
                const float overlap = minGap - (a_high.angle + a_wrap - a_low.angle);
                if (overlap <= 0.0f || (a_low.enemy && a_high.enemy)) return;
                const float lowShare = a_low.enemy ? 0.0f : a_high.enemy ? 1.0f : 0.5f;
                a_low.angle -= overlap * lowShare;
                a_high.angle += overlap * (1.0f - lowShare);
            };
            for (int pass = 0; pass < kRelaxPasses; ++pass) {
                for (std::size_t i = 0; i + 1 < rimSlotCount; ++i) separate(rimSlots[i], rimSlots[i + 1], 0.0f);
                separate(rimSlots.back(), rimSlots.front(), kTwoPi);
            }
        }
        for (const auto& slot : rimSlots) {
            if (!slot.enemy) rimTargets[slot.id] = slot.angle - slot.bearing;
        }
        std::erase_if(s_rimOffsets, [&](const auto& a_kv) { return !rimTargets.contains(a_kv.first); });
        constexpr float kRimEaseRate = 10.0f;
        const float rimEase = 1.0f - std::exp(-kRimEaseRate * labelDt);
        for (const auto& [id, target] : rimTargets) {
            auto& offset = s_rimOffsets[id];  // A new arrival starts at 0: its true bearing
            offset += (target - offset) * rimEase;
        }
        if (settings->rimMarkerLog) {
            static float nextSpacingLog = 0.0f;
            const float now = static_cast<float>(ImGui::GetTime());
            if (now >= nextSpacingLog) {
                nextSpacingLog = now + 5.0f;
                float maxOffset = 0.0f;
                for (const auto& [id, offset] : s_rimOffsets) maxOffset = (std::max)(maxOffset, std::abs(offset));
                logger::info("RimMarkers: spacing onRim={} maxOffsetDeg={:.1f}", rimSlotCount, maxOffset * 57.29578f);
            }
        }

        const auto drawRimMarker = [&](const RimMarkerSource::Entry& e) {
            const float dist = std::hypot(e.position.x - f.playerPos.x, e.position.y - f.playerPos.y);
            const float edge = std::clamp((range - dist) / (range * kRimRangeFadeBand), 0.0f, 1.0f);
            const float focusT = s_rimFocus.For(e.formID);
            const float dim = e.dimmed ? kRimUndiscoveredAlpha + (1.0f - kRimUndiscoveredAlpha) * focusT : 1.0f;
            const float alpha = a_alpha * edge * dim * _rimCombatFade;
            if (alpha <= 0.0f) return;
            const ImVec2 rp = WorldToGlance(e.position, f.playerPos, glanceScale, glanceRotation);
            const ImVec2 projected(center.x + rp.x, center.y + rp.y);
            ImVec2 drawPos = boundary.Contains(projected, rimMarkerEdge)
                ? projected
                : boundary.ClampFromCenter(projected, kGlanceRimMarkerInset);
            float drawnOffset = 0.0f;
            if (const auto it = s_rimOffsets.find(e.formID); it != s_rimOffsets.end()) {
                drawPos = boundary.RayIntersection(std::atan2(rp.y, rp.x) + it->second, kGlanceRimMarkerInset);
                drawnOffset = it->second;
            }
            // Full inside the view cone, faintest behind. Never culled: hiding the compass relies on it.
            // Weighted in over the disc's outer 20% so markers reaching the rim do not pop.
            constexpr float kSideEnd = 2.0943951f;  // 120 deg
            constexpr float kSideScale = 0.75f;
            constexpr float kSideAlpha = 0.5f;
            constexpr float kRearAlpha = 0.25f;
            const float viewOffset = std::abs(std::remainder(
                std::atan2(e.position.x - f.playerPos.x, e.position.y - f.playerPos.y) + drawnOffset - f.cameraAngle,
                6.2831853f));
            const float sideT = std::clamp((viewOffset - kViewConeHalf) / (kSideEnd - kViewConeHalf), 0.0f, 1.0f);
            const float rearT = std::clamp((viewOffset - kSideEnd) / (3.1415927f - kSideEnd), 0.0f, 1.0f);
            const float lensAlpha = 1.0f + (kSideAlpha - 1.0f) * sideT + (kRearAlpha - kSideAlpha) * rearT;
            const float lensScale = 1.0f + (kSideScale - 1.0f) * sideT;
            const float rimWeight = std::clamp((std::hypot(rp.x, rp.y) / kGlanceRadius - 0.8f) / 0.2f, 0.0f, 1.0f);
            const float lens = rimWeight * (1.0f - focusT);
            const float drawAlpha = alpha * (1.0f + (lensAlpha - 1.0f) * lens);
            const float drawScale = pinScale * (1.0f + (lensScale - 1.0f) * lens);
            auto* icon = RimMarkerIcon(e);
            if (!icon && !e.logLabel.empty()) {
                static std::unordered_set<RE::FormID> logged;
                if (logged.insert(e.formID).second) {
                    logger::info("RimMarkers: no icon {} packPath='{}'", e.logLabel, e.packPath);
                }
            }
            const std::uint32_t rgb = e.pngiiColor;
            const ImU32 tint = rgb ? IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255)
                                   : IM_COL32(255, 255, 255, 0);
            MapDraw::DrawPin(dl, drawPos.x, drawPos.y, focusT, 1u, icon, drawScale,
                             tint, drawAlpha, UIScale::Master(),
                             /*customPin=*/false);
        };
        for (const auto& e : rim->entries) {
            if (!rimLook || e.formID != rimLook->formID) drawRimMarker(e);
        }
        if (rimLook) drawRimMarker(*rimLook);
    }
    for (const auto& enemy : rimEnemies) MapDraw::DrawDotFx(dl, enemy.at, rimEnemyRadius, enemy.color);
    DrawThreatArcs(dl, boundary, rimEnemyArcs, settings->navGlanceRange(f.isExterior), settings->navHostileRangeUnits(),
                   rimEnemyExtent, a_alpha);

    perfLaps.Mark("rimMarkersLabel");

    for (const MapMarker* mp : CollectVisibleMarkers(f.markers, f.isExterior,
                                                     f.worldSpaceID, f.cellID, f.playerPos,
                                                     true)) {
        const MapMarker& m = *mp;
        ImVec2 rp = WorldToGlance(m.position, f.playerPos, glanceScale, glanceRotation);
        const float pinDiameter = UIScale::Px(static_cast<float>(Settings::GetSingleton()->navGlancePinSize));
        const float pinScale = pinDiameter / (2.0f * MapDraw::kPinRadius);
        const std::uint32_t drawIconType = m.isDestination ? 0u : m.iconType;
        auto* pinSrv = m.isDestination ? TextureManager::GetIconByName("destination")
                                       : TextureManager::GetCategoryIcon(m.iconType);

        const ImVec2 projected(center.x + rp.x, center.y + rp.y);
        const ImVec2 drawPos = boundary.Contains(projected, rimMarkerEdge)
            ? projected
            : boundary.ClampFromCenter(projected, kGlanceRimMarkerInset);

        AutomationTelemetry::RadarMarker(m.id, m.position, projected, drawPos);
        const float focusT = m.isDestination && labelId == kDestinationFocusId ? s_rimFocus.For(labelId) : 0.0f;
        MapDraw::DrawPin(dl, drawPos.x, drawPos.y, focusT, drawIconType, pinSrv,
                         pinScale, Settings::GetSingleton()->PinTintCol(), a_alpha, UIScale::Master());
        if (m.isDestination) {
            const float timeSec = std::chrono::duration<float>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            MapDraw::DrawDestinationRing(dl, drawPos.x, drawPos.y, timeSec, false, UIScale::Master());
        }
    }

    perfLaps.Mark("customMarkers");

    // The engine frame distinguishes direct targets from retargeted load doors.
    // Same WorldToGlance + edge-clamp as custom markers.
    if (!questCandidates.empty()) {
        const float questHalf = UIScale::Px(20.0f * settings->navGlancePinSize / (2.0f * MapDraw::kPinRadius));
        // On-radar targets take the limited slots before rim-clamped targets.
        // Within each group, the nearest targets win; ties keep compass order.
        for (std::size_t i = questCandidates.size(); i > 0; --i) {
            const auto& candidate = questCandidates[i - 1];
            const RE::FormID refID = candidate.marker->refID;
            const float questFocusT = labelId != 0 && labelId == refID ? s_rimFocus.For(refID) : 0.0f;
            DrawQuestTargetIcon(dl, questSrvFor(candidate.marker->isDoor), candidate.screenPos.x,
                                candidate.screenPos.y, questHalf * (1.0f + 0.3f * questFocusT), a_alpha);
        }
    }

    perfLaps.Mark("questIcons");

    // Camera view cone under the arrow. Follow Camera keeps it at 12 o'clock.
    const float coneAngle = followCamera ? 0.0f : f.cameraAngle - glanceNorthRot;
    DrawViewCone(dl, boundary, coneAngle, a_alpha);

    // Draw player arrow using existing MinimapRenderer player-angle math.
    const float arrowAngle = followCamera
        ? f.playerAngle - f.cameraAngle
        : f.playerAngle - glanceNorthRot;
    DrawPlayerArrow(dl, center, arrowAngle, SmoothstepLocal(_retraceFade), a_alpha,
                    static_cast<float>(settings->navGlancePlayerArrowSize));

    perfLaps.Mark("coneArrow");
    const bool showDistance = followCamera && look && !focusDistance.empty();
    ImFont* distFont = nullptr;
    float distSize = 0.0f;
    float distFocus = 0.0f;
    ImVec2 distDims{};
    ImVec2 distPos{};
    if (showDistance) {
        distFont = FontManager::GetSingleton()->GetHeadingFont();
        if (!distFont) distFont = ImGui::GetFont();
        distSize = distFont->LegacySize * UIScale::Font() *
            std::clamp(settings->navGlanceLabelScale, 0.5f, 3.0f) * 0.85f;
        distDims = distFont->CalcTextSizeA(distSize, FLT_MAX, 0.0f, focusDistance.c_str());
        const ImVec2 rp = WorldToGlance(look->position, f.playerPos, glanceScale, glanceRotation);
        const ImVec2 projected(center.x + rp.x, center.y + rp.y);
        const ImVec2 iconPos = boundary.Contains(projected, rimMarkerEdge)
            ? projected
            : boundary.ClampFromCenter(projected, kGlanceRimMarkerInset);
        const float iconHalf = 1.3f * UIScale::Px(20.0f * settings->navGlancePinSize / (2.0f * MapDraw::kPinRadius));
        distPos.x = std::clamp(iconPos.x - distDims.x * 0.5f, 0.0f, (std::max)(0.0f, disp.x - distDims.x));
        distPos.y = (std::max)(0.0f, iconPos.y - iconHalf - distDims.y);
        distFocus = s_rimFocus.For(labelId);
    }

    if (settings->navGlanceShowCardinals) {
        constexpr float kDirs[4][2] = { { 0.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, -1.0f }, { -1.0f, 0.0f } };
        for (int i = 0; i < 4; ++i) {
            RE::NiPoint3 probe = f.playerPos;
            probe.x += kDirs[i][0];
            probe.y += kDirs[i][1];
            const ImVec2 v = WorldToGlance(probe, f.playerPos, 1.0f, glanceRotation);
            const ImVec2 at = boundary.RayIntersection(std::atan2(v.y, v.x),
                                                       -(cardinalGap + cardinalHalfDiag));
            const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(cardinalFontSize, FLT_MAX, 0.0f, cardinalText[i]);
            const ImVec2 tpos(at.x - sz.x * 0.5f, at.y - sz.y * 0.5f);
            float letterAlpha = a_alpha;
            if (showDistance) {
                const float gapX = std::abs(at.x - (distPos.x + distDims.x * 0.5f)) - (sz.x + distDims.x) * 0.5f;
                const float gapY = std::abs(at.y - (distPos.y + distDims.y * 0.5f)) - (sz.y + distDims.y) * 0.5f;
                const float covered = std::clamp(1.0f - (std::max)(gapX, gapY) / UIScale::Px(6.0f), 0.0f, 1.0f);
                letterAlpha *= 1.0f - covered * distFocus;
            }
            dl->AddText(ImGui::GetFont(), cardinalFontSize,
                        ImVec2(tpos.x + UIScale::Px(1.0f), tpos.y + UIScale::Px(1.0f)),
                        FadeCol(IM_COL32(0, 0, 0, 200), letterAlpha), cardinalText[i]);
            // North keeps the title colour so it reads first at a glance.
            dl->AddText(ImGui::GetFont(), cardinalFontSize, tpos,
                        FadeCol(i == 0 ? MapTheme::kHeaderText : MapTheme::kBodyText, letterAlpha),
                        cardinalText[i]);
        }
    }

    if (settings->navGlanceShowLabel) {
        std::vector<LabelRow> rows{ { std::move(labelText), std::move(labelSubtitle), labelIcon, labelIconTint,
                                      labelDimmed, labelIsObjective } };
        std::ranges::move(labelMoreRows, std::back_inserter(rows));
        s_radarLabel.Update(labelId, labelName, std::move(rows), labelDt);
    }
    if (showDistance) {
        const float distAlpha = a_alpha * distFocus;
        dl->AddText(distFont, distSize, ImVec2(distPos.x + UIScale::Px(1.0f), distPos.y + UIScale::Px(1.0f)),
                    FadeCol(IM_COL32(0, 0, 0, 200), distAlpha), focusDistance.c_str());
        dl->AddText(distFont, distSize, distPos,
                    FadeCol(MapTheme::kHeaderText, distAlpha), focusDistance.c_str());
    }

    if (settings->navGlanceShowLabel && !s_radarLabel.Empty()) {
        const float labelRing = (std::max)(rimIconRing, settings->navGlanceShowCardinals
            ? cardinalRing + UIScale::Px(static_cast<float>((std::max)(0, -settings->navGlanceCardinalOffset)))
            : 0.0f);
        const float reach = halfSize + labelRing + UIScale::Px(4.0f);
        const LabelStackPlace place{ center.x, center.y - reach, center.y + reach, halfSize * 3.0f, disp };
        const ImU32 titleColor = IM_COL32(settings->navGlanceLabelColorR, settings->navGlanceLabelColorG,
                                          settings->navGlanceLabelColorB, 255);
        DrawLabelStack(dl, s_radarLabel.rows, place, std::clamp(settings->navGlanceLabelScale, 0.5f, 3.0f),
                       titleColor, a_alpha * s_radarLabel.alpha);
        }
}

namespace {
    bool InspectFollowsCamera() { return Settings::GetSingleton()->navInspectOrientation == 1; }

    float TurningCaptureSide(float a_viewWidth, float a_aspect) { return std::hypot(a_viewWidth, a_viewWidth / a_aspect); }

    struct MapPlacement {
        ImVec2 min, size, pivot;
        float  turnCos = 1.0f, turnSin = 0.0f;

        ImVec2 Turn(ImVec2 a_at) const {
            const float x = a_at.x - pivot.x, y = a_at.y - pivot.y;
            return { pivot.x + x * turnCos + y * turnSin, pivot.y - x * turnSin + y * turnCos };
        }
        };

    bool PlaceAroundPlayer(const MinimapRenderer::SnapshotProjection& a_snap, const RE::NiPoint3& a_player, float a_pixelsPerUnit,
                           float a_turn, MapPlacement& a_out) {
        constexpr float kProbe = 128.0f;
        const auto toUV = [&](float a_x, float a_y, ImVec2& a_uv) {
            return ProjectWithSnapshot(a_snap, { a_player.x + a_x, a_player.y + a_y, a_player.z }, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), a_uv);
        };
        ImVec2 at, east, north;
        if (!toUV(0.0f, 0.0f, at) || !toUV(kProbe, 0.0f, east) || !toUV(0.0f, kProbe, north)) return false;
        const float uPerUnit = std::hypot(east.x - at.x, north.x - at.x) / kProbe;
        const float vPerUnit = std::hypot(east.y - at.y, north.y - at.y) / kProbe;
        if (!std::isfinite(uPerUnit) || !std::isfinite(vPerUnit) || uPerUnit <= 0.0f || vPerUnit <= 0.0f) return false;
        a_out.size    = ImVec2(a_pixelsPerUnit / uPerUnit, a_pixelsPerUnit / vPerUnit);
        a_out.min     = ImVec2(a_out.pivot.x - at.x * a_out.size.x, a_out.pivot.y - at.y * a_out.size.y);
        a_out.turnCos = std::cos(a_turn);
        a_out.turnSin = std::sin(a_turn);
        return true;
            }

    const CardSurface::Shape& InspectFrameShape(ImVec2 a_min, ImVec2 a_max) {
        static CardSurface::Shape shape;
        return CardSurface::KeepShape(shape, a_min, a_max, { a_min, { a_max.x, a_min.y }, a_max, { a_min.x, a_max.y } }, UIScale::Master());
        }

    void DrawInspectFrame(ImDrawList* a_dl, ImVec2 a_min, ImVec2 a_max, float a_alpha) {
        const ImU32 gold = Settings::GetSingleton()->PanelGoldCol();
        CardSurface::DrawGildedEdge(a_dl, InspectFrameShape(a_min, a_max), MapDraw::WithAlpha(gold, a_alpha));
        for (const ImVec2 corner : { a_min, ImVec2(a_max.x, a_min.y), a_max, ImVec2(a_min.x, a_max.y) })
            PanelStyle::DrawGoldGem(a_dl, corner, gold, a_alpha, UIScale::Master());
    }
}

// Large local-map overlay for Inspect mode.
void MinimapRenderer::DrawInspect(const NavigationFrame& f, float a_alpha) {
    NavPerf::Laps perfLaps("inspect", "badgeTitle");
    SnapshotProjection snap;
    {
        std::lock_guard<std::mutex> lock(_snapshotMutex);
        snap = _snapshot;
    }

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    float pct = Settings::GetSingleton()->navInspectSizePct / 100.0f;

    const float boxW = disp.x * pct;
    const float boxH = disp.y * pct;
    const float overlayAspect = (boxH > 1e-3f) ? (boxW / boxH) : (16.0f / 9.0f);
    _overlayAspect.store(overlayAspect);
    ImVec2 uv0(0.0f, 0.0f);
    ImVec2 uv1(1.0f, 1.0f);

    const ImVec2 min((disp.x - boxW) * 0.5f, (disp.y - boxH) * 0.5f);
    const ImVec2 max(min.x + boxW, min.y + boxH);

    const float panelAlpha = a_alpha * Settings::GetSingleton()->navInspectOpacity;
    const bool gildedFrame = Settings::GetSingleton()->navInspectGilded;
    if (gildedFrame) {
        if (Settings::GetSingleton()->bgShadow) CardSurface::DrawSoftShadow(dl, InspectFrameShape(min, max), panelAlpha);
    }
    dl->AddRectFilled(min, max, FadeCol(IM_COL32(8, 9, 10, 255), panelAlpha), UIScale::Px(MapTheme::kPanelRounding));
    if (!gildedFrame) {
        dl->AddRect(min, max, FadeCol(Settings::GetSingleton()->BorderCol(), panelAlpha), UIScale::Px(MapTheme::kPanelRounding), UIScale::Px(MapTheme::kPanelBorderW));
    }

    ImVec2 scroll(0.0f, 0.0f);
    constexpr int kRadarFraming = 3;
    if (snap.valid && snap.framing == kRadarFraming) {
        ImVec2 uvNow, uvAtCapture;
        if (ProjectWithSnapshot(snap, f.playerPos, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), uvNow) &&
            ProjectWithSnapshot(snap, snap.playerPos, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), uvAtCapture)) {
            scroll = ImVec2((uvAtCapture.x - uvNow.x) * boxW, (uvAtCapture.y - uvNow.y) * boxH);
        }
    }
    MapPlacement placement;
    placement.min   = ImVec2(min.x + scroll.x, min.y + scroll.y);
    placement.size  = ImVec2(boxW, boxH);
    placement.pivot = ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);

    const bool radarView = _inspectMode.load() == InspectViewMode::Radar || snap.framing == kRadarFraming;
    const bool turning   = InspectFollowsCamera() && radarView && snap.valid &&
                           PlaceAroundPlayer(snap, f.playerPos, boxW / InspectRadarRange(), f.cameraAngle - snap.northRot, placement);
    const float upAngle = turning ? f.cameraAngle : snap.northRot;
    const auto  projectOnMap = [&](const RE::NiPoint3& a_world, ImVec2& a_at) {
        if (!ProjectWithSnapshot(snap, a_world, placement.min, placement.size, a_at)) return false;
        a_at = placement.Turn(a_at);
        return true;
    };

    if (snap.valid && snap.srv) {
        const ImU32 tint = snap.stale ? IM_COL32(255, 255, 255, 150) : IM_COL32_WHITE;
        dl->PushClipRect(min, max, true);
        auto* easeDraw = MinimapSnapshotTransition::BeginDraw(dl, snap);
        const ImVec2 imageMin = placement.min, imageMax(imageMin.x + placement.size.x, imageMin.y + placement.size.y);
        dl->AddImageQuad(reinterpret_cast<ImTextureID>(MinimapSnapshotTransition::DrawSRV(snap)),
                         placement.Turn(imageMin), placement.Turn(ImVec2(imageMax.x, imageMin.y)),
                         placement.Turn(imageMax), placement.Turn(ImVec2(imageMin.x, imageMax.y)),
                         uv0, ImVec2(uv1.x, uv0.y), uv1, ImVec2(uv0.x, uv1.y), FadeCol(tint, a_alpha));
        MinimapSnapshotTransition::EndDraw(dl, easeDraw);
        dl->PopClipRect();
    }
    if (Settings::GetSingleton()->minimapSnapshotLog) {
        static std::chrono::steady_clock::time_point lastDiag{};
        const auto now = std::chrono::steady_clock::now();
        if (now - lastDiag >= std::chrono::seconds(5)) {
            lastDiag = now;
            SKSE::log::info("MinimapSnapshot: Inspect result={} cell={:08X} srv={} stale={} alpha={} uv=({},{})-({},{})",
                !snap.valid ? "invalid snapshot" : !snap.srv ? "missing SRV" : "image submitted",
                snap.cellID, static_cast<void*>(snap.srv), snap.stale, a_alpha, uv0.x, uv0.y, uv1.x, uv1.y);
        }
    }

    const bool routeRequested = _inspectRouteRequested.exchange(false) && _inspectView == InspectView::Default;
    const int queuedStep = _inspectCategoryStep.exchange(0);
    const int categoryStep = f.inspectHeld ? queuedStep : 0;
    float toastTop = min.y + UIScale::Px(16.0f);

    perfLaps.Mark("setupBackdrop");

    if (snap.valid) {
        const auto onVisibleMap = [&](const RE::NiPoint3& a_pos) {
            ImVec2 at;
            return projectOnMap(a_pos, at) &&
                   at.x >= min.x && at.x <= max.x && at.y >= min.y && at.y <= max.y;
        };
        const auto countInView = [&](InspectView a_view) {
            if (a_view == InspectView::People) {
                return std::ranges::count_if(_actorGhosts, [&](const auto& a_entry) {
                    return !a_entry.second.frozen && onVisibleMap(a_entry.second.position);
                });
            }
            return std::ranges::count_if(snap.entities, [&](const auto& e) {
                float unusedAlpha = 1.0f;
                return e.discovered && IsInViewCategory(a_view, e.category) && onVisibleMap(e.position) &&
                       HolderLootAlpha(e, unusedAlpha);
            });
        };
        const auto viewBeside = [&](InspectView a_view, int a_step) {
            constexpr int kViewCount = static_cast<int>(InspectView::Count);
            int index = static_cast<int>(a_view);
            do {
                index = (index + a_step + kViewCount) % kViewCount;
            } while (index != static_cast<int>(InspectView::Default) && countInView(static_cast<InspectView>(index)) == 0);
            return static_cast<InspectView>(index);
        };

        const InspectView steppedView = categoryStep != 0 ? viewBeside(_inspectView, categoryStep) : _inspectView;
        if (steppedView != _inspectView) {
            _inspectView = steppedView;
            _inspectViewFade = _inspectView == InspectView::Default ? 1.0f : 0.0f;
        }
        constexpr float kViewFadeSeconds = 0.15f;
        _inspectViewFade = (std::min)(1.0f, _inspectViewFade + ImGui::GetIO().DeltaTime / kViewFadeSeconds);
        const bool categoryView = _inspectView != InspectView::Default;
        std::vector<std::vector<ImVec2>> visibleSegments;
        std::vector<std::vector<float>> visibleSegmentZ;
        const bool showTrail = Settings::GetSingleton()->enablePathTracking &&
                               Settings::GetSingleton()->navInspectShowTrail;
        if (showTrail) {
            visibleSegments.reserve(f.segments.size());
            visibleSegmentZ.reserve(f.segments.size());
            for (const auto& seg : f.segments) {
                std::vector<ImVec2> pts;
                std::vector<float>  ptsZ;
                pts.reserve(seg.size());
                ptsZ.reserve(seg.size());
                for (const auto& p : seg) {
                    ImVec2 screen;
                    if (projectOnMap(p, screen)) {
                        pts.push_back(screen);
                        ptsZ.push_back(p.z);
                    }
                }
                if (!pts.empty()) {
                    visibleSegments.push_back(std::move(pts));
                    visibleSegmentZ.push_back(std::move(ptsZ));
                }
            }
        }
        if (showTrail) {
            dl->PushClipRect(min, max, true);
            MapDraw::DrawPathTrail(dl, visibleSegments,
                                   TrailHeadNearPlayer(f.segments, f.playerPos),
                                   PathTracker::GetSingleton()->IsTracking(),
                                   ImVec2(0.0f, 0.0f), 0.0f,
                                   f.playerAngle - upAngle, true,
                                   nullptr, 0, a_alpha,
                                   &visibleSegmentZ, f.playerPos.z);
            dl->PopClipRect();
        }

        perfLaps.Mark("trail");
        if (const auto* routeSettings = Settings::GetSingleton(); routeSettings->navRouteEnabled && routeSettings->navRouteShowInspect) {
            const auto route = NavRoute::GetRoute();
            const RE::FormID routeSpace = f.isExterior ? f.worldSpaceID : f.cellID;
            if (route.spaceID == routeSpace && route.points.size() >= 2) {
                std::vector<ImVec2> routePts;
                routePts.reserve(route.points.size());
                std::vector<float> routeArcs;
                float arc = 0.0f;
                for (std::size_t i = 0; i < route.points.size(); ++i) {
                    const auto& p = route.points[i];
                    if (i > 0) arc += std::hypot(p.x - route.points[i - 1].x, p.y - route.points[i - 1].y);
                    ImVec2 screen;
                    if (projectOnMap(p, screen)) {
                        routePts.push_back(screen);
                        routeArcs.push_back(arc);
                    }
                }
                MapDraw::RouteTrailStyle routeStyle;
                routeStyle.line = FadeCol(IM_COL32(routeSettings->navRouteColorR, routeSettings->navRouteColorG,
                                                   routeSettings->navRouteColorB, routeSettings->navRouteColorA), a_alpha);
                routeStyle.glow = FadeCol(IM_COL32(routeSettings->navRouteGlowR, routeSettings->navRouteGlowG,
                                                   routeSettings->navRouteGlowB, routeSettings->navRouteGlowA), a_alpha);
                routeStyle.chevron = FadeCol(IM_COL32(routeSettings->navRouteChevronR, routeSettings->navRouteChevronG,
                                                      routeSettings->navRouteChevronB, routeSettings->navRouteChevronA), a_alpha);
                const float routeWidth = UIScale::Px(routeSettings->navRouteThickness);
                std::vector<ImVec2> restPts;
                std::vector<float> restArcs;
                auto* inspectWorld = f.isExterior ? RE::TESForm::LookupByID<RE::TESWorldSpace>(f.worldSpaceID) : nullptr;
                if (!routePts.empty()) {
                    const auto rest = NavRoute::RestPoints(route, inspectWorld);
                    for (std::size_t i = 0; i < rest.size(); ++i) {
                        if (i > 0) arc += std::hypot(rest[i].x - rest[i - 1].x, rest[i].y - rest[i - 1].y);
                        ImVec2 screen;
                        if (projectOnMap(rest[i], screen)) {
                            restPts.push_back(screen);
                            restArcs.push_back(arc);
                        }
                    }
                }
                const float timeNow = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count();
                dl->PushClipRect(min, max, true);
                MapDraw::DrawRouteTrail(dl, routePts, routeArcs, restPts, restArcs, routeStyle, routeWidth, UIScale::Master(), timeNow, MapDraw::kOwnEndArc, "inspectRoute");
                std::vector<ImVec2> leadPts;
                std::vector<float> leadArcs;
                for (std::size_t i = 0; i < route.lead.size(); ++i) {
                    ImVec2 screen;
                    if (projectOnMap(route.lead[i], screen)) {
                        leadPts.push_back(screen);
                        leadArcs.push_back(i == 0 ? 0.0f : std::hypot(route.lead[i].x - route.lead[0].x, route.lead[i].y - route.lead[0].y));
                    }
                }
                if (leadPts.size() >= 2) {
                    MapDraw::DrawRouteTrail(dl, {}, {}, leadPts, leadArcs, routeStyle, routeWidth, UIScale::Master(), timeNow, MapDraw::kOwnEndArc, "inspectRoute");
                }
                dl->PopClipRect();
            }
        }

        perfLaps.Mark("route");

        {
            auto* s = Settings::GetSingleton();
            if (categoryView || s->InspectAnyEntity()) {
                // Icon box side length in screen px, user-configurable
                // (Settings::navInspectEntityIconSize, 10-80 in SettingsMenu).
                const float half = UIScale::Px(static_cast<float>(s->navInspectEntityIconSize) * 0.5f);

                dl->PushClipRect(min, max, true);
                for (const auto& e : snap.entities) {
                    if (!e.discovered) continue;  // proximity fog: never seen it yet
                    using Cat = EntityMarkerSource::Category;
                    const bool inCategory = IsInViewCategory(_inspectView, e.category);
                    if (categoryView && !inCategory && e.category != Cat::Door) continue;
                    if (!inCategory && !s->InspectSubEnabled(e.category, e.subCategory)) continue;
                    constexpr float kFadedDoorAlpha = 0.4f;
                    float entityAlpha = !categoryView ? a_alpha
                        : inCategory ? a_alpha * _inspectViewFade : a_alpha * kFadedDoorAlpha;
                    if (!HolderLootAlpha(e, entityAlpha)) continue;

                    ImVec2 g;
                    if (!projectOnMap(e.position, g)) continue;

                    ImU32 doorTint = 0;
                    ID3D11ShaderResourceView* icon = DoorDestinationIcon(e, snap.isExterior ? snap.worldSpaceID : snap.cellID, doorTint);
                    const bool doorDest = icon != nullptr;
                    if (const char* sub = EntityMarkerSource::IconNameFor(e.category, e.subCategory); !icon && sub)
                        icon = TextureManager::GetIconByName(sub);
                    if (!icon)
                        icon = TextureManager::GetIconByName(EntityMarkerSource::CategoryIconName(e.category));
                    if (icon) {
                        const float side = doorDest ? UIScale::Px(static_cast<float>(s->navInspectDoorIconSize)) : half * 2.0f;
                        MapDraw::DrawEntityIconBadge(dl, icon, g, side, entityAlpha,
                                                     e.category != Cat::Door, doorTint);
                        continue;
                    }

                    // Fallback: PNG missing/failed to load, draw the old vector glyph.
                    switch (e.category) {
                        case Cat::Corpse: {
                            // White X, two 2px strokes.
                            const float arm = UIScale::Px(4.0f);
                            const float stroke = UIScale::Px(2.0f);
                            dl->AddLine(ImVec2(g.x - arm, g.y - arm), ImVec2(g.x + arm, g.y + arm), FadeCol(MapTheme::kEntityCorpse, entityAlpha), stroke);
                            dl->AddLine(ImVec2(g.x - arm, g.y + arm), ImVec2(g.x + arm, g.y - arm), FadeCol(MapTheme::kEntityCorpse, entityAlpha), stroke);
                            break;
                        }
                        case Cat::Door: {
                            // Tan vertical rounded rect 5x9.
                            const float hw = UIScale::Px(2.5f), hh = UIScale::Px(4.5f);
                            dl->AddRectFilled(ImVec2(g.x - hw, g.y - hh), ImVec2(g.x + hw, g.y + hh),
                                              FadeCol(MapTheme::kEntityDoor, entityAlpha), UIScale::Px(1.5f));
                            break;
                        }
                        case Cat::Container: {
                            // Orange 7px square, filled + outline.
                            const float hs = UIScale::Px(3.5f);
                            dl->AddRectFilled(ImVec2(g.x - hs, g.y - hs), ImVec2(g.x + hs, g.y + hs),
                                              FadeCol(MapTheme::kEntityContainer, entityAlpha));
                            dl->AddRect(ImVec2(g.x - hs, g.y - hs), ImVec2(g.x + hs, g.y + hs),
                                        FadeCol(IM_COL32(20, 15, 5, 235), entityAlpha));
                            break;
                        }
                        case Cat::LooseLoot: {
                            MapDraw::DrawDotFx(dl, g, UIScale::Px(4.0f), FadeCol(MapTheme::kEntityLoot, entityAlpha));
                            break;
                        }
                        case Cat::Ingredient: {
                            MapDraw::DrawDotFx(dl, g, UIScale::Px(4.0f), FadeCol(MapTheme::kEntityIngredient, entityAlpha));
                            break;
                        }
                    }
                }
                dl->PopClipRect();
            }
        }

        perfLaps.Mark("entities");
        const bool peopleView = _inspectView == InspectView::People;
        if (peopleView || (!categoryView && Settings::GetSingleton()->navActorAnyVisible())) {
            auto* s = Settings::GetSingleton();
            const float actorDotRadius = UIScale::Px(static_cast<float>(s->navInspectActorDotSize));
            dl->PushClipRect(min, max, true);
            for (const auto& [formID, ghost] : _actorGhosts) {
                using Al = ActorMarkerSource::ActorMarker::Allegiance;
                if (!peopleView && Al::Ally == ghost.allegiance && !s->navActorShowAlly) continue;
                if (!peopleView && Al::Hostile == ghost.allegiance && !s->navActorShowHostile) continue;
                if (!peopleView && Al::Neutral == ghost.allegiance && !s->navActorShowNeutral) continue;
                if (!peopleView && Al::Animal == ghost.allegiance && !s->navActorShowAnimal) continue;

                ImVec2 g;
                if (!projectOnMap(ghost.position, g)) continue;

                const ImU32 col = Al::Ally == ghost.allegiance ? MapTheme::kActorAlly
                                 : Al::Hostile == ghost.allegiance ? (ghost.engaged ? MapTheme::kActorHostile : MapTheme::kActorHostileIdle)
                                 : Al::Animal == ghost.allegiance ? MapTheme::kActorAnimal
                                 : MapTheme::kActorNeutral;
                MapDraw::DrawDotFx(dl, g, actorDotRadius, FadeCol(col, a_alpha * ghost.alpha * _inspectViewFade));
            }
            dl->PopClipRect();
        }

        perfLaps.Mark("actors");

        dl->PushClipRect(min, max, true);
        ImVec2 pScreen;
        if (projectOnMap(f.playerPos, pScreen)) {
            DrawViewCone(dl, pScreen, f.cameraAngle - upAngle, UIScale::Px(48.0f), a_alpha);
            DrawPlayerArrow(dl, pScreen, f.playerAngle - upAngle, SmoothstepLocal(_retraceFade), a_alpha);
        }

        const auto locations = f.isExterior && Settings::GetSingleton()->navRimMarkersEnabled ? RimMarkerSource::Get() : nullptr;
        const bool locationsValid = locations && locations->worldSpaceID == f.worldSpaceID;
        if (locationsValid) {
            const float pinScale = UIScale::Px(static_cast<float>(Settings::GetSingleton()->navInspectPinSize)) /
                                   (2.0f * MapDraw::kPinRadius);
            for (const auto& e : locations->entries) {
                ImVec2 at;
                if (!projectOnMap({ e.position.x, e.position.y, f.playerPos.z }, at)) continue;
                const std::uint32_t rgb = e.pngiiColor;
                const ImU32 tint = rgb ? IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255)
                                       : IM_COL32(255, 255, 255, 0);
                MapDraw::DrawPin(dl, at.x, at.y, 0.0f, 1u, RimMarkerIcon(e), pinScale, tint, a_alpha,
                                 UIScale::Master(), /*customPin=*/false);
            }
        }

        for (const MapMarker* mp : CollectVisibleMarkers(f.markers, f.isExterior,
                                                         f.worldSpaceID, f.cellID, f.playerPos,
                                                         false)) {
            const MapMarker& m = *mp;
            RE::NiPoint3 projPos{ m.position.x, m.position.y, f.playerPos.z };
            ImVec2 mScreen;
            if (projectOnMap(projPos, mScreen)) {
                const std::uint32_t drawIconType = m.isDestination ? 0u : m.iconType;
                auto* pinSrv = m.isDestination ? TextureManager::GetIconByName("destination")
                                               : TextureManager::GetCategoryIcon(m.iconType, true);
                const float pinDiameter = UIScale::Px(static_cast<float>(Settings::GetSingleton()->navInspectPinSize));
                const float pinScale = pinDiameter / (2.0f * MapDraw::kPinRadius);
                // Shared pin tint, same reasoning as the Glance loop above.
                MapDraw::DrawPin(dl, mScreen.x, mScreen.y, 0.0f, drawIconType, pinSrv,
                                 pinScale,
                                 Settings::GetSingleton()->PinTintCol(), a_alpha, UIScale::Master());
                if (m.isDestination) {
                    const float timeSec = std::chrono::duration<float>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    MapDraw::DrawDestinationRing(dl, mScreen.x, mScreen.y, timeSec, false, UIScale::Master());
                }
            }
        }

        perfLaps.Mark("customMarkers");

        // Match the engine's direct-target or load-door frame. Same snapshot
        // projection as custom markers, so they land in the frozen cell frame.
        auto* directQuestSrv = TextureManager::GetIconByName("activemarker");
        auto* doorQuestSrv = TextureManager::GetIconByName("active");
        if (directQuestSrv || doorQuestSrv) {
            const float questHalf = UIScale::Px(20.0f * Settings::GetSingleton()->navInspectPinSize / (2.0f * MapDraw::kPinRadius));
            // Only targets on the visible map use a slot. Prioritize nearby
            // targets, keeping compass order when distances tie.
            const int maxQuest = Settings::GetSingleton()->navMaxQuestMarkers;
            std::vector<QuestDrawCandidate> candidates;
            if (maxQuest > 0) candidates.reserve(f.questTargets.size());
            for (std::size_t i = 0; maxQuest > 0 && i < f.questTargets.size(); ++i) {
                const auto& quest = f.questTargets[i];
                auto* questSrv = quest.isDoor ? doorQuestSrv : (directQuestSrv ? directQuestSrv : doorQuestSrv);
                if (!questSrv) continue;
                ImVec2 qScreen;
                if (!projectOnMap(quest.position, qScreen)) continue;
                if (qScreen.x < min.x || qScreen.x > max.x ||
                    qScreen.y < min.y || qScreen.y > max.y) continue;
                const float dx = quest.position.x - f.playerPos.x;
                const float dy = quest.position.y - f.playerPos.y;
                candidates.push_back({ &quest, qScreen, dx * dx + dy * dy, i, true });
            }
            std::sort(candidates.begin(), candidates.end());
            const auto drawCount = (std::min)(candidates.size(), static_cast<std::size_t>(maxQuest));
            for (std::size_t i = drawCount; i > 0; --i) {
                const auto& candidate = candidates[i - 1];
                auto* questSrv = candidate.marker->isDoor ? doorQuestSrv
                    : (directQuestSrv ? directQuestSrv : doorQuestSrv);
                DrawQuestTargetIcon(dl, questSrv, candidate.screenPos.x, candidate.screenPos.y, questHalf, a_alpha);
            }
        }
        dl->PopClipRect();
        perfLaps.Mark("questIcons");

        const bool snapSameSpace = snap.isExterior == f.isExterior &&
            (f.isExterior ? snap.worldSpaceID == f.worldSpaceID : snap.cellID == f.cellID);
        if (snapSameSpace) {
            using Kind = InspectTarget::Kind;
            const auto* settings = Settings::GetSingleton();
            const auto dest = MarkerManager::GetSingleton()->GetVanillaDestination();
            std::vector<InspectTarget> targets;
            std::vector<NearbyCandidate> items;
            const auto add = [&](Kind a_kind, RE::FormID a_id, const RE::NiPoint3& a_pos, float a_projectZ,
                                 std::string a_name, std::uint32_t a_markerID, bool a_isDestination) {
                if (a_name.empty() || std::ranges::find(items, a_id, &NearbyCandidate::id) != items.end()) return;
                ImVec2 at;
                if (!projectOnMap({ a_pos.x, a_pos.y, a_projectZ }, at)) return;
                if (at.x < min.x || at.x > max.x || at.y < min.y || at.y > max.y) return;
                targets.push_back({ a_kind, a_markerID, a_isDestination, at });
                items.push_back({ a_id, a_pos, std::move(a_name), nullptr, false });
            };
            const auto isDest = [&](RE::FormID a_id) { return dest.active && a_id != 0 && dest.sourceFormID == a_id; };

            const auto nameOf = [](RE::FormID a_id) -> std::string {
                auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
                const char* name = ref ? ref->GetDisplayFullName() : nullptr;
                return name ? name : "";
            };
            if (peopleView) {
                for (const auto& [id, ghost] : _actorGhosts) {
                    if (ghost.frozen) continue;
                    auto name = nameOf(id);
                    if (ghost.allegiance == ActorMarkerSource::ActorMarker::Allegiance::Hostile && !name.empty())
                        name = std::format("{}, {} {}", name, LocalizationManager::Get("Navigation.LevelAbbrev"), ghost.level);
                    add(Kind::Item, id, ghost.position, ghost.position.z, std::move(name), 0, false);
                }
            } else if (categoryView) {
                for (const auto& e : snap.entities) {
                    float unusedAlpha = 1.0f;
                    if (!e.discovered || !IsInViewCategory(_inspectView, e.category) || !HolderLootAlpha(e, unusedAlpha)) continue;
                    add(Kind::Item, e.formID, e.position, e.position.z, nameOf(e.formID), 0, false);
                }
    } else {
                if (settings->navMaxQuestMarkers > 0 && !f.questTargets.empty()) {
                    QuestTracker::GetSingleton()->RequestRadarRefresh();
                    if (const auto rows = QuestTracker::GetSingleton()->GetRadarRows()) {
                        for (const auto& quest : f.questTargets) {
                            add(Kind::Quest, quest.refID, quest.position, quest.position.z,
                                QuestMarkerName(*rows, quest.refID), 0, isDest(quest.refID));
                        }
                    }
                }
                for (const auto& e : snap.entities) {
                    if (e.subCategory != EntityMarkerSource::SubCategory::DoorLoad || !e.discovered ||
                        !settings->InspectSubEnabled(e.category, e.subCategory)) continue;
                    add(Kind::Door, e.formID, e.position, e.position.z, e.destName, 0, isDest(e.formID));
                }
                if (locationsValid) {
                    for (const auto& e : locations->entries) {
                        add(Kind::Location, e.formID, e.position, f.playerPos.z,
                            e.undiscovered ? LocalizationManager::Get("Navigation.Undiscovered") : e.name, 0, false);
                    }
                }
                for (const MapMarker* m : CollectVisibleMarkers(f.markers, f.isExterior, f.worldSpaceID, f.cellID,
                                                                f.playerPos, false)) {
                    const bool vanilla = m->id == kVanillaDestId;
                    const RE::FormID id = !vanilla ? m->id : dest.sourceFormID ? dest.sourceFormID : kDestinationFocusId;
                    add(vanilla ? Kind::Destination : Kind::Pin, id, m->position, f.playerPos.z, ResolveMarkerName(*m),
                        m->id, m->isDestination);
                }
            }

            const auto itemDetail = [&](RE::FormID a_id) -> std::string {
                if (peopleView) {
                    const auto ghost = _actorGhosts.find(a_id);
                    return ghost != _actorGhosts.end() ? AllegianceText(ghost->second.allegiance) : std::string();
                }
                const auto entity = std::ranges::find(snap.entities, a_id, &EntityMarkerSource::EntityMarker::formID);
                return entity != snap.entities.end() ? InspectItemDetail(*entity) : std::string();
            };

            static RE::FormID current = 0;
            if (const auto* picked = PickLookAtNearby(items, f.playerPos, f.cameraAngle, current)) {
                const auto& target = targets[static_cast<std::size_t>(picked - items.data())];
                const float straight = std::hypot(picked->position.x - f.playerPos.x, picked->position.y - f.playerPos.y);
                float walk = straight;
                bool estimate = false;
                const bool walking = NavRoute::GetWalkingDistance(picked->position, walk, estimate);
                const std::string distance = (estimate ? "~" : "") +
                    HoverImageRenderer::FormatMarkerDistance(walking ? walk : straight, settings->navGlanceLabelDistanceUnits);
                const std::string extra = categoryView ? itemDetail(picked->id) : InspectRouteHint(target.isDestination);
                dl->PushClipRect(min, max, true);
                DrawInspectTarget(dl, target, picked->name, extra.empty() ? distance : distance + "   " + extra, min, max, a_alpha);
                dl->PopClipRect();
                if (routeRequested && f.inspectHeld) ToggleInspectRoute(target, *picked, f.worldSpaceID, f.cellID);
            }
        }
        perfLaps.Mark("lookSelect");

        const std::string viewTitle = categoryView
            ? LocalizationManager::Format("Navigation.ViewCount", InspectViewName(_inspectView), countInView(_inspectView))
            : InspectViewName(_inspectView);
        const auto* viewSettings = Settings::GetSingleton();
        const auto hintFor = [&](InspectView a_view, const std::string& a_key) {
            return a_view == _inspectView || a_key.empty() ? InspectViewHint{} : InspectViewHint{ InspectViewName(a_view), a_key };
        };
        const InspectView nextView = viewBeside(_inspectView, 1);
        const InspectView previousView = viewBeside(_inspectView, -1);
        const auto nextHint = hintFor(nextView, InspectKeyLabel(viewSettings->navInspectNextCategoryKey,
            viewSettings->navInspectNextCategoryModifier, viewSettings->controllerInspectNextCategoryButton));
        auto previousHint = hintFor(previousView, InspectKeyLabel(viewSettings->navInspectPreviousCategoryKey,
            viewSettings->navInspectPreviousCategoryModifier, viewSettings->controllerInspectPreviousCategoryButton));
        if (previousView == nextView && !nextHint.name.empty()) previousHint = {};
        const float headerBottom = DrawInspectViewHeader(dl, viewTitle, previousHint, nextHint, (min.x + max.x) * 0.5f,
                                                         min.y + UIScale::Px(10.0f), a_alpha);
        toastTop = headerBottom + UIScale::Px(12.0f);
    } else {
        const float unavailableSize = ImGui::GetFont()->LegacySize * UIScale::Font();
        dl->AddText(ImGui::GetFont(), unavailableSize, ImVec2(min.x + UIScale::Px(10.0f), min.y + UIScale::Px(10.0f)),
                    FadeCol(IM_COL32_WHITE, a_alpha), "Local map unavailable (waiting for snapshot)");
    }

    if (gildedFrame) DrawInspectFrame(dl, min, max, panelAlpha);

    {
        const auto* hintSettings = Settings::GetSingleton();
        constexpr std::int32_t kNoModifier = 0;
        const auto labelOrDash = [](std::string a_label) { return a_label.empty() ? std::string("-") : a_label; };
        const std::string keyName = labelOrDash(InspectKeyLabel(hintSettings->navInspectModeToggleKey, kNoModifier,
                                                                hintSettings->controllerInspectSwitchViewButton));
        const bool radarOn = _inspectMode.load() == InspectViewMode::Radar;
        // On/Off are separate keys rather than one pattern with two slots: some
        // languages inflect the surrounding words differently for each state.
        const std::string badgeStr = LocalizationManager::Format(
            radarOn ? "Navigation.RadarModeOn" : "Navigation.RadarModeOff", keyName);
        const char* badge = badgeStr.c_str();

        const float badgeSize = ImGui::GetFont()->LegacySize * UIScale::Font() * Settings::GetSingleton()->titleScale;
        const ImVec2 pad(UIScale::Px(8.0f), UIScale::Px(4.0f));
        const ImVec2 pos(min.x + UIScale::Px(10.0f), min.y + UIScale::Px(10.0f));
        const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(badgeSize, FLT_MAX, 0.0f, badge);
        dl->AddRectFilled(ImVec2(pos.x - pad.x, pos.y - pad.y),
                          ImVec2(pos.x + sz.x + pad.x, pos.y + sz.y + pad.y),
                          FadeCol(MapTheme::kPanelBg, a_alpha), UIScale::Px(MapTheme::kPanelRounding));
        dl->AddText(ImGui::GetFont(), badgeSize, pos,
                    FadeCol(radarOn ? MapTheme::kBodyTextHover : MapTheme::kMutedText, a_alpha), badge);

        const std::string markKeyName = InspectKeyLabel(hintSettings->navQuickMarkKey, kNoModifier,
                                                        hintSettings->controllerInspectAddMarkerButton);
        const std::string hintStr = markKeyName.empty()
            ? std::string() : LocalizationManager::Format("Navigation.AddMarkerHint", markKeyName);
        const char* hint = hintStr.c_str();

        const float bodySize = ImGui::GetFont()->LegacySize * UIScale::Font() * Settings::GetSingleton()->bodyScale;
        const ImVec2 hintPos(pos.x, pos.y + sz.y + pad.y + UIScale::Px(4.0f));
        dl->AddText(ImGui::GetFont(), bodySize, hintPos,
                   FadeCol(MapTheme::kMutedText, a_alpha), hint);

        float hintHeight = hintStr.empty()
            ? 0.0f : ImGui::GetFont()->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, hint).y + UIScale::Px(4.0f);

        const std::string zoomHint = radarOn ? InspectZoomHint() : std::string();
        if (!zoomHint.empty()) {
            dl->AddText(ImGui::GetFont(), bodySize, ImVec2(hintPos.x, hintPos.y + hintHeight),
                        FadeCol(MapTheme::kMutedText, a_alpha), zoomHint.c_str());
            hintHeight += ImGui::GetFont()->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, zoomHint.c_str()).y + UIScale::Px(4.0f);
        }

        if (!f.isExterior && Settings::GetSingleton()->enablePathTracking) {
            const std::string trackBind = labelOrDash(InspectKeyLabel(hintSettings->pathTrackKey,
                hintSettings->pathTrackModifier, hintSettings->controllerInspectPathTrackingButton));
            const bool tracking = PathTracker::GetSingleton()->IsTracking();
            const std::string trackingText = LocalizationManager::Format(
                tracking ? "PathTracking.LegendOn" : "PathTracking.LegendPaused",
                trackBind);
            const ImVec2 trackingPos(hintPos.x, hintPos.y + hintHeight);
            const ImU32 trackingColor = tracking
                ? IM_COL32(100, 255, 100, 255)
                : IM_COL32(200, 200, 200, 255);
            dl->AddText(ImGui::GetFont(), bodySize, trackingPos,
                        FadeCol(trackingColor, a_alpha), trackingText.c_str());
        }
    }

    if (!f.locationName.empty()) {
        ImFont* titleFont = FontManager::GetSingleton()->GetHeadingFont();
        if (!titleFont) titleFont = ImGui::GetFont();
        const float titleSize = titleFont->LegacySize * UIScale::Font() *
            std::clamp(Settings::GetSingleton()->titleScale, 0.5f, 3.0f);
        const char* title = f.locationName.c_str();
        const ImVec2 tsz = titleFont->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, title);
        // Scaled gap between the text baseline box and the border.
        const ImVec2 tpos((min.x + max.x) * 0.5f - tsz.x * 0.5f, min.y - tsz.y - UIScale::Px(8.0f));
        dl->AddText(titleFont, titleSize, ImVec2(tpos.x + UIScale::Px(1.0f), tpos.y + UIScale::Px(1.0f)),
                    FadeCol(IM_COL32(0, 0, 0, 200), a_alpha), title);
        dl->AddText(titleFont, titleSize, tpos,
                    FadeCol(MapTheme::kHeaderText, a_alpha), title);
    }

    if (!_quickMarkToastText.empty()) {
        const float age = std::chrono::duration<float>(
            std::chrono::steady_clock::now() - _quickMarkToastTime).count();
        constexpr float kPopT = 0.15f, kHoldT = 1.25f, kEndT = 1.8f;
        if (age < kEndT) {
            // Overshoot ease on the way in (1.0 -> 1.12 -> 1.0) so the eye
            // catches it; linear fade out, no scale change while leaving.
            float scale = 1.0f;
            float fade = 1.0f;
            if (age < kPopT) {
                const float t = age / kPopT;
                scale = 0.75f + 0.37f * t - 0.12f * t * t;
                fade = t;
            } else if (age > kHoldT) {
                fade = 1.0f - (age - kHoldT) / (kEndT - kHoldT);
            }
            const float toastAlpha = a_alpha * fade;
            const float toastSize =
                ImGui::GetFont()->LegacySize * UIScale::Font() * Settings::GetSingleton()->titleScale * scale;
            const char* toast = _quickMarkToastText.c_str();
            const ImVec2 tsz = ImGui::GetFont()->CalcTextSizeA(toastSize, FLT_MAX, 0.0f, toast);
            const ImVec2 tpad(UIScale::Px(10.0f), UIScale::Px(5.0f));
            const ImVec2 tpos((min.x + max.x) * 0.5f - tsz.x * 0.5f, toastTop);
            dl->AddRectFilled(ImVec2(tpos.x - tpad.x, tpos.y - tpad.y),
                              ImVec2(tpos.x + tsz.x + tpad.x, tpos.y + tsz.y + tpad.y),
                              FadeCol(MapTheme::kPanelBg, toastAlpha), UIScale::Px(MapTheme::kPanelRounding));
            dl->AddRect(ImVec2(tpos.x - tpad.x, tpos.y - tpad.y),
                        ImVec2(tpos.x + tsz.x + tpad.x, tpos.y + tsz.y + tpad.y),
                        FadeCol(MapTheme::kPanelBorder, toastAlpha),
                        UIScale::Px(MapTheme::kPanelRounding), UIScale::Px(MapTheme::kPanelBorderW));
            dl->AddText(ImGui::GetFont(), toastSize, tpos,
                        FadeCol(MapTheme::kBodyTextHover, toastAlpha), toast);
        } else {
            _quickMarkToastText.clear();
        }
    }
}

void MinimapRenderer::Install() {
    REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_HUDMenu[0] };
    _origPreDisplay = reinterpret_cast<PreDisplayFn>(vtbl.write_vfunc(0x7, &HookedPreDisplay));
    SKSE::log::info("MinimapRenderer: hooked HUDMenu::PreDisplay (IMenu vtable idx 7)");
}

void MinimapRenderer::HookedPreDisplay(RE::IMenu* a_this) {
    auto* self = MinimapRenderer::GetSingleton();
    self->_origPreDisplay(a_this);

    if (!Settings::GetSingleton()->navRefreshOnInspect) {
        self->_refreshPending.store(false);
        return;
    }

    if (!self->_refreshPending.exchange(false)) return;
    if (Settings::GetSingleton()->minimapSnapshotLog)
        SKSE::log::info("MinimapSnapshot: PreDisplay consumed refresh");
    self->RenderOneSnapshot();
}

float MinimapRenderer::InspectRadarRange() const {
    const float zoom = _inspectZoomUnits.load();
    return zoom > 0.0f ? zoom : Settings::GetSingleton()->navInspectRadarRangeUnits;
}

MinimapRenderer::FrustumRect MinimapRenderer::ComputeInspectFrustum(
    InspectViewMode a_mode,
    float a_cellExtentX, float a_cellExtentY,
    float a_cellCenterX, float a_cellCenterY,
    const RE::NiPoint3& a_playerPos,
    float a_overlayAspect) const {
    FrustumRect r{};
    // Guard a degenerate overlay aspect (0-height rect etc.).
    if (a_overlayAspect < 1e-3f) a_overlayAspect = 16.0f / 9.0f;

    const char* modeName = "Cover";
    switch (a_mode) {
    case InspectViewMode::Radar: {
        modeName = "Radar";
        const float w = InspectRadarRange();
        r.centerX = a_playerPos.x;
        r.centerY = a_playerPos.y;
        r.width = w;
        r.height = w / a_overlayAspect;
        if (InspectFollowsCamera()) r.width = r.height = TurningCaptureSide(w, a_overlayAspect);
        break;
    }
    case InspectViewMode::Cover:
    default: {
        const float cellAspect = (a_cellExtentY > 1e-3f) ? (a_cellExtentX / a_cellExtentY)
                                                         : a_overlayAspect;
        float w, h;
        if (cellAspect > a_overlayAspect) {
            // Cell is wider than the overlay: width bound, grow height to fit aspect.
            w = a_cellExtentX;
            h = w / a_overlayAspect;
        } else {
            // Cell is taller: height bound, grow width.
            h = a_cellExtentY;
            w = h * a_overlayAspect;
        }
        r.centerX = a_cellCenterX;
        r.centerY = a_cellCenterY;
        r.width = w * 1.05f;
        r.height = h * 1.05f;
        break;
    }
    }

    // Muted (per-snapshot). Interior twin of the exterior frustum line below.
    (void)modeName;
    return r;
}

bool MinimapRenderer::SharpFramingActive() const {
    return Settings::GetSingleton()->navLookSharpFraming;
}

void MinimapRenderer::RenderOneSnapshot() {
    const auto perfStart = std::chrono::steady_clock::now();

    EnsureConstructed();
    if (!g_constructed) {
        SKSE::log::warn("MinimapRenderer: culling struct not constructed, skipping render");
        return;
    }

    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* tes    = RE::TES::GetSingleton();
    if (!player || !tes) {
        SKSE::log::warn("MinimapRenderer: no player/TES, skipping render");
        return;
    }
    void* cam = CameraBase();

    // Cell classification, used by the framing code below and the snapshot metadata.
    auto* parentCell = player->GetParentCell();
    const bool isInterior = parentCell && parentCell->IsInteriorCell();
    const bool isExterior = parentCell && parentCell->IsExteriorCell();

    g_initNode(CullingBase());

    const float* playerPos = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(player) + 0x54);
    static const std::ptrdiff_t kTesBoundsBlockOffset =
        REL::Module::get().version().compare(SKSE::RUNTIME_SSE_1_6_1130) == std::strong_ordering::less ?
            0x2b0 : 0x2b8;
    static bool loggedTesBoundsLayout = false;
    if (Settings::GetSingleton()->minimapSnapshotLog && !loggedTesBoundsLayout) {
        loggedTesBoundsLayout = true;
        SKSE::log::info("MinimapSnapshot: TES bounds layout runtime={} offset=0x{:X}",
                        REL::Module::get().version().string("."), kTesBoundsBlockOffset);
    }
    auto* tesBlock = *reinterpret_cast<std::uint8_t**>(
        reinterpret_cast<std::uint8_t*>(tes) + kTesBoundsBlockOffset);

    g_camBegin(cam);
    g_camTarget(cam, playerPos);
    if (tesBlock) {
        g_camBounds(cam, reinterpret_cast<const float*>(tesBlock + 0x78), reinterpret_cast<const float*>(tesBlock + 0x84));
    }

    const float northRot = parentCell ? -parentCell->GetNorthRotation() : 0.0f;
    g_camApply(cam, northRot);

    const float* boundsMax = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(cam) + 0x38);
    const float* boundsMin = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(cam) + 0x44);
    const float trueExtentX = boundsMax[0] - boundsMin[0];
    const float trueExtentY = boundsMax[1] - boundsMin[1];
    const float cellCenterX = (boundsMax[0] + boundsMin[0]) * 0.5f;
    const float cellCenterY = (boundsMax[1] + boundsMin[1]) * 0.5f;

    float floorCutZ = std::numeric_limits<float>::max();

    if (isInterior) {
        const float pad = 2000.0f;
        float paddedMax[3] = { boundsMax[0] + pad, boundsMax[1] + pad, boundsMax[2] };
        float paddedMin[3] = { boundsMin[0] - pad, boundsMin[1] - pad, boundsMin[2] };

        const auto* settings = Settings::GetSingleton();
        if (settings->navFloorSlice && tesBlock) {
            const float roomTopZ = reinterpret_cast<const float*>(tesBlock + 0x78)[2];
            const float liftZ = boundsMax[2] - roomTopZ;
            const float cutZ = playerPos[2] + settings->navFloorSliceAboveUnits;
            const bool applied = cutZ < roomTopZ && cutZ > boundsMin[2];
            if (applied) {
                paddedMax[2] = cutZ - liftZ;
                floorCutZ = cutZ;
            }
            if (settings->minimapSnapshotLog) {
                SKSE::log::info("MinimapSnapshot: floor slice playerZ={:.1f} cutZ={:.1f} roomZ=({:.1f},{:.1f}) liftZ={:.1f} applied={}",
                                playerPos[2], cutZ, boundsMin[2], roomTopZ, liftZ, applied);
            }
        }
        g_camBounds(cam, paddedMax, paddedMin);
    }

    ImVec2 snapCropMin(0.0f, 0.0f);
    ImVec2 snapCropMax(1.0f, 1.0f);
    float snapCellX = trueExtentX;
    float snapCellY = trueExtentY;
    float snapFrustumHalfWidth = 0.0f;
    int snapshotFraming = 0;
    if (isExterior) {
        FrustumRect fr{};
        RE::NiPoint3 playerNi{ playerPos[0], playerPos[1], playerPos[2] };
        if (_inspectShown.load()) {
            snapshotFraming = 3;
            fr.width = InspectRadarRange();
            fr.height = fr.width / _overlayAspect.load();
            if (InspectFollowsCamera()) fr.width = fr.height = TurningCaptureSide(fr.width, _overlayAspect.load());
        } else {
            snapshotFraming = 1;
            const float w = std::max(2.0f * Settings::GetSingleton()->navGlanceRange(isExterior) * 1.5f, 4000.0f);
            fr.width = w;
            fr.height = w / (1920.0f / 1080.0f);
            if (SharpFramingActive()) {
                fr.height = 2.0f * (Settings::GetSingleton()->navGlanceRange(isExterior) + kInspectMoveRefreshDist);
                fr.width = fr.height * (1920.0f / 1080.0f);
            }
        }
        fr.centerX = playerNi.x;
        fr.centerY = playerNi.y;
        g_camFrustum(cam, fr.width, fr.height);
        float center[3] = { fr.centerX, fr.centerY, playerPos[2] };
        g_camTarget(cam, center);
        snapCellX = fr.width;
        snapCellY = fr.height;
        snapFrustumHalfWidth = fr.width * 0.5f;
    } else if (trueExtentX > 0.0f && trueExtentY > 0.0f) {
        FrustumRect fr{};
        if (_inspectShown.load()) {
            // Inspect is on screen: frame for it (Cover/Radar at the overlay's aspect).
            RE::NiPoint3 playerNi{ playerPos[0], playerPos[1], playerPos[2] };
            const auto captureMode = _inspectMode.load();
            snapshotFraming = captureMode == InspectViewMode::Cover ? 2 : 3;
            fr = ComputeInspectFrustum(
                captureMode, trueExtentX, trueExtentY,
                cellCenterX, cellCenterY, playerNi, _overlayAspect.load());
        } else {
            snapshotFraming = 1;
            const float glanceWorldRadius = Settings::GetSingleton()->navGlanceRange(isExterior);
            const float needW = trueExtentX + 2.0f * glanceWorldRadius;
            const float needH = trueExtentY + 2.0f * glanceWorldRadius;
            constexpr float kTexAspect = 1920.0f / 1080.0f;
            fr.centerX = cellCenterX;
            fr.centerY = cellCenterY;
            fr.width = std::max(needW, needH * kTexAspect);
            fr.height = fr.width / kTexAspect;
        }
        g_camFrustum(cam, fr.width, fr.height);
        // Center the frustum where the framing chose (cell center, or player for Radar).
        float center[3] = { fr.centerX, fr.centerY, playerPos[2] };
        g_camTarget(cam, center);
    }

    auto* lmCamera = reinterpret_cast<RE::LocalMapCamera*>(cam);
    lmCamera->enabled = true;

    if (auto* state = lmCamera->defaultState.get()) {
        state->zoom = SharpFramingActive() ? Settings::GetSingleton()->navLookFramingStrength : 0.0f;
        lmCamera->zoomInput = 0.0f;
    }
    lmCamera->Update();

    float w2c[4][4]{};
    RE::NiRect<float> port;
    if (auto* niCam = lmCamera->camera.get()) {
        std::memcpy(w2c, niCam->GetRuntimeData().worldToCam, sizeof(w2c));
        port = niCam->GetRuntimeData2().port;
        const auto& fr = niCam->GetRuntimeData2().viewFrustum;
        // NiRect members are protected; raw-view the 4 floats (layout l,r,t,b per NiRect.h).
        const float* pf = reinterpret_cast<const float*>(&port);
        // A sub-rect port can explain a blank or stretched full-texture blit.
        if (Settings::GetSingleton()->minimapSnapshotLog)
            SKSE::log::info("MinimapSnapshot: camera frustum=({},{},{},{}) ortho={} port=({},{},{},{})",
                fr.fLeft, fr.fRight, fr.fTop, fr.fBottom, fr.bOrtho, pf[0], pf[1], pf[2], pf[3]);
    }

    auto* previousAccumulator = RE::BSShaderAccumulator::GetCurrentAccumulator();
    const bool logRenderState = Settings::GetSingleton()->minimapSnapshotLog;
    ScopedTreeSwitchState treeSwitchState;

    {
        auto* setRadar = LmeSetRadarSnapshot();
        if (setRadar) setRadar(!_inspectShown.load());
        NavPerf::BeginSnapshotGpu();

    g_render(CullingBase());
        if (setRadar) setRadar(false);
    }

    auto* snapshotAccumulator = logRenderState ?
        RE::BSShaderAccumulator::GetCurrentAccumulator() : nullptr;

    RE::BSShaderManager::SetRenderMode(
        RE::BSShaderAccumulator::RENDER_MODE::kNormal);
    RE::BSShaderAccumulator::SetCurrentAccumulator(previousAccumulator);
    treeSwitchState.Restore();

    if (logRenderState) {
        auto* restoredAccumulator = RE::BSShaderAccumulator::GetCurrentAccumulator();
        SKSE::log::info(
            "MinimapSnapshot: render state previousAccumulator={} snapshotAccumulator={} restoredAccumulator={} accumulatorRestored={} renderModeAction=kNormal",
            static_cast<void*>(previousAccumulator),
            static_cast<void*>(snapshotAccumulator),
            static_cast<void*>(restoredAccumulator),
            restoredAccumulator == previousAccumulator);
        SKSE::log::info(
            "MinimapSnapshot: tree state exterior={} scanned={} saved={} changed={} restored={} allRestored={} captureMs={:.3f} restoreMs={:.3f}",
            isExterior,
            treeSwitchState.Scanned(),
            treeSwitchState.Saved(),
            treeSwitchState.Changed(),
            treeSwitchState.Restored(),
            treeSwitchState.Restored() == treeSwitchState.Saved(),
            treeSwitchState.CaptureMs(),
            treeSwitchState.RestoreMs());
    }

    // Store snapshot
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    ID3D11ShaderResourceView* srv = nullptr;
    if (renderer) {
        auto& rt = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGET::kLOCAL_MAP];
        srv = reinterpret_cast<ID3D11ShaderResourceView*>(rt.SRV);
        if (Settings::GetSingleton()->minimapSnapshotLog) {
            for (auto target : { RE::RENDER_TARGET::kLOCAL_MAP, RE::RENDER_TARGET::kLOCAL_MAP_SWAP }) {
                const auto& slot = renderer->GetRuntimeData().renderTargets[target];
                D3D11_TEXTURE2D_DESC desc{};
                if (slot.texture)
                    reinterpret_cast<ID3D11Texture2D*>(slot.texture)->GetDesc(&desc);
                SKSE::log::info("MinimapSnapshot: target={} texture={} srv={} rtv={} size={}x{} samples={} format={} stage=after-render",
                    static_cast<int>(target), static_cast<const void*>(slot.texture),
                    static_cast<const void*>(slot.SRV), static_cast<const void*>(slot.RTV),
                    desc.Width, desc.Height, desc.SampleDesc.Count, static_cast<int>(desc.Format));
            }
        }
    }

    SnapshotProjection snap;
    snap.valid = true;
    snap.stale = false;
    snap.cellID = parentCell ? parentCell->GetFormID() : 0;
    snap.isExterior = isExterior;
    snap.worldSpaceID = isExterior && player->GetWorldspace() ? player->GetWorldspace()->GetFormID() : 0;
    snap.frustumHalfWidth = snapFrustumHalfWidth;
    snap.playerPos = player->GetPosition();
    snap.northRot = northRot;
    std::memcpy(snap.worldToCam, w2c, sizeof(snap.worldToCam));
    snap.port = port;
    snap.uvCropMin = snapCropMin;
    snap.uvCropMax = snapCropMax;
    snap.cellExtentX = snapCellX;
    snap.cellExtentY = snapCellY;
    snap.srv = srv;
    snap.takenAt = std::chrono::steady_clock::now();

    auto* navSettings = Settings::GetSingleton();
    const bool wantGlanceEntities = navSettings->GlanceAnyEntity();
    const bool wantInspectEntities = navSettings->InspectAnyEntity() || _inspectShown.load();
    if (wantGlanceEntities || wantInspectEntities) {
        const bool needLOS = navSettings->navEntityRequireLOS;
        NavPerf::Laps collectLaps("snapshot", "entityCollect");
        if (isExterior) {
            snap.entities = EntityMarkerSource::Collect(
                player, InspectRadarRange(), snap.playerPos,
                EntityMarkerSource::kEntityRevealRadius, needLOS);
        } else if (parentCell) {
            snap.entities = EntityMarkerSource::Collect(
                parentCell, snap.playerPos,
                EntityMarkerSource::kEntityRevealRadius, needLOS);
            const auto hidden = std::erase_if(snap.entities, [&](const auto& e) {
                return EntityMarkerSource::IsAboveFloorCut(e, floorCutZ);
            });
            if (navSettings->minimapSnapshotLog) {
                SKSE::log::info("MinimapSnapshot: floor slice hid {} of {} entities", hidden,
                                hidden + snap.entities.size());
            }
        }
        NavPerf::Count("entitiesCollected", static_cast<int>(snap.entities.size()));

    }

    {
        std::lock_guard<std::mutex> lock(_snapshotMutex);
        snap.generation = _snapshot.generation + 1;
        snap.framing = snapshotFraming;
        snap.image = MinimapSnapshotTransition::CopyImage(srv, snap.generation);
        _snapshot = snap;
    }
    const float perfMs = std::chrono::duration<float, std::milli>(
        std::chrono::steady_clock::now() - perfStart).count();
    NavPerf::EndSnapshot(perfMs);
    if (!srv) {
        static bool s_warnedSrvNull = false;
        if (!s_warnedSrvNull) {
            s_warnedSrvNull = true;
            SKSE::log::warn("MinimapRenderer: kLOCAL_MAP render target SRV is null, snapshot backdrop will not render");
        }
    }
    SKSE::log::debug("MinimapRenderer: snapshot render took {:.2f}ms (cell={:08X}, srv={})",
        perfMs, snap.cellID, static_cast<void*>(srv));
    if (Settings::GetSingleton()->minimapSnapshotLog)
        SKSE::log::info("MinimapSnapshot: completed cell={:08X} world={:08X} exterior={} srv={} camera={} renderMs={:.2f}",
            snap.cellID, snap.worldSpaceID, snap.isExterior, static_cast<void*>(srv),
            static_cast<void*>(lmCamera->camera.get()), perfMs);
    LogSnapshotPixels(srv, snap.cellID);
}
