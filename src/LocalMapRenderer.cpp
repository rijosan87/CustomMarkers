// src/LocalMapRenderer.cpp
#include "LocalMapRenderer.h"
#include "MapDrawHelpers.h"
#include "PinCard.h"
#include "MarkerManager.h"
#include "NavRoute.h"
#include "CompassHook.h"
#include "RimMarkerSource.h"
#include "MapMarkerRenderer.h"  // IsMapFading()
#include "TextureManager.h"
#include "PathTracker.h"
#include "InputHandler.h"   // DIKToKeyName for the localized tracking legend
#include "Settings.h"
#include "FontManager.h"
#include "MenuUtils.h"
#include "UISound.h"
#include "UIScale.h"
#include "LocalMapLegend.h"
#include "EntityMarkerSource.h"
#include "ActorMarkerSource.h"
#include "HoverImageRenderer.h"
#include "NavPerf.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <imgui.h>

#include <polyhook2/Detour/x64Detour.hpp>

#include <array>

#include <atomic>
#include <chrono>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace {
    constexpr std::uintptr_t kLocalMapBaseOffset      = 0x60;
    constexpr std::uintptr_t kLocalMapCameraOffset    = 0x302A0;
    constexpr std::uintptr_t kNiCameraSubOffset       = 0x58;       // within LocalMapCamera
    constexpr std::uintptr_t kModeByteOffset          = 0x303FC;    // within LocalMapMenu
    constexpr std::uintptr_t kHoveredIdxOffset        = 0x303F8;
    constexpr REL::RelocationID kRefreshMarkersID{ 52090, 52980 };

    // Cached projected markers. Written by the RefreshMarkers pre-hook,
    // read by ImGui Draw. Snapshotted under a mutex to keep the read short.
    struct CachedMarker {
        std::uint32_t id;
        float         nx, ny;   // normalized [0,1] screen coords (Y already flipped)
        std::string   note;
        bool          isDestination;
        bool          isExitDoorBeacon;  // synthetic entry for exterior dest from interior
        bool          isRingOnly;
        std::uint32_t iconType;
    };

    bool WorldMatchesParent(RE::TESWorldSpace* current, RE::FormID markerWorldID) {
        for (auto* w = current; w; w = w->parentWorld) {
            if (w->GetFormID() == markerWorldID) return true;
        }
        return false;
    }

    RE::TESObjectREFR* FindExitDoorForWorldspaceLM(RE::TESObjectCELL* cell,
                                                   RE::FormID targetWorldspaceID) {
        if (!cell) return nullptr;
        RE::TESObjectREFR* foundDoor    = nullptr;
        RE::TESObjectREFR* fallbackDoor = nullptr;
        cell->ForEachReference([&](RE::TESObjectREFR* refPtr) {
            if (!refPtr) return RE::BSContainer::ForEachResult::kContinue;
            auto& ref = *refPtr;
            auto* extraTeleport = ref.extraList.GetByType<RE::ExtraTeleport>();
            if (extraTeleport && extraTeleport->teleportData) {
                auto linkedDoorRef = extraTeleport->teleportData->linkedDoor.get();
                if (linkedDoorRef) {
                    RE::TESWorldSpace* destWorld = linkedDoorRef->GetWorldspace();
                    if (destWorld) {
                        if (WorldMatchesParent(destWorld, targetWorldspaceID)) {
                            foundDoor = &ref;
                            return RE::BSContainer::ForEachResult::kStop;
                        }
                        if (!fallbackDoor) fallbackDoor = &ref;
                    }
                }
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
        return foundDoor ? foundDoor : fallbackDoor;
    }

    std::mutex                 g_cacheMutex;
    std::vector<CachedMarker>  g_cache;

    struct BeaconCache {
        RE::FormID  cellID         = 0;
        std::uint32_t destMarkerId = 0;  // 0 = none resolved
        // Every vanilla destination has the same id: its place and name tell them apart.
        RE::FormID  destWorldID    = 0;
        std::string destNote;
        bool        hasDoor        = false;
        RE::NiPoint3 doorPos{};
        std::string note;
    };
    BeaconCache g_beaconCache;

    std::uint64_t                              g_lmrTrampolineAddr = 0;
    std::unique_ptr<PLH::x64Detour>            g_lmrDetour;

    // Returns the LocalMapMenu base if the local map is currently active and
    // its camera is populated. Null otherwise, caller should skip work.
    std::uintptr_t GetActiveLocalMapBase() {
        auto* ui = RE::UI::GetSingleton();
        if (!ui || !ui->IsMenuOpen(RE::MapMenu::MENU_NAME)) return 0;
        auto mapMenu = ui->GetMenu<RE::MapMenu>();
        if (!mapMenu) return 0;
        const auto lmBase = reinterpret_cast<std::uintptr_t>(mapMenu.get()) + kLocalMapBaseOffset;
        if (*reinterpret_cast<const std::uint8_t*>(lmBase + kModeByteOffset) != 1) return 0;
        return lmBase;
    }

    constexpr float kLocalMapExteriorWalkUnits = 8192.0f;

    struct EntityScan {
        std::vector<EntityMarkerSource::EntityMarker> entities;
        std::vector<ActorMarkerSource::ActorMarker>   actors;
    };

    struct CachedEntity {
        float nx, ny;
        RE::FormID formID;
        bool isActor;
        EntityMarkerSource::Category    category;
        EntityMarkerSource::SubCategory subCategory;
        ActorMarkerSource::ActorMarker::Allegiance allegiance;
        bool engaged;
    };

    std::atomic<bool>          g_scanPending{ false };
    EntityScan                 g_scan;
    std::mutex                 g_entityMutex;
    std::vector<CachedEntity>  g_entityCache;

    bool LocalLegendFilter(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub,
                           RE::TESObjectREFR&) {
        return Settings::GetSingleton()->LocalLegendShows(a_cat, a_sub);
    }

    bool LocalLegendHiddenFilter(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub,
                                 RE::TESObjectREFR&) {
        return !Settings::GetSingleton()->LocalLegendShows(a_cat, a_sub);
    }

    void ScanEntities() {
        g_scan = {};
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        if (!cell) return;

        const auto* s = Settings::GetSingleton();
        const auto playerPos = player->GetPosition();
        std::vector<EntityMarkerSource::EntityMarker> hidden;
        if (cell->IsInteriorCell()) {
            const auto collect = [&](EntityMarkerSource::FilterFn a_filter) {
                return EntityMarkerSource::Collect(cell, playerPos, EntityMarkerSource::kEntityRevealRadius,
                                                   s->navEntityRequireLOS, a_filter);
            };
            g_scan.entities = collect(&LocalLegendFilter);
            hidden = collect(&LocalLegendHiddenFilter);
            g_scan.actors = ActorMarkerSource::Collect(cell, playerPos);
        } else {
            const auto collect = [&](EntityMarkerSource::FilterFn a_filter) {
                return EntityMarkerSource::Collect(player, kLocalMapExteriorWalkUnits, playerPos,
                                                          EntityMarkerSource::kEntityRevealRadius,
                                                   s->navEntityRequireLOS, a_filter);
            };
            g_scan.entities = collect(&LocalLegendFilter);
            hidden = collect(&LocalLegendHiddenFilter);
            g_scan.actors = ActorMarkerSource::Collect(player, kLocalMapExteriorWalkUnits, playerPos);
        }
        const std::size_t shownCount = g_scan.entities.size();
        g_scan.entities.insert(g_scan.entities.end(), hidden.begin(), hidden.end());
        if (s->minimapSnapshotLog) {
            logger::info("[LocalMapEntities] scan | entities={} hidden={} actors={} interior={}",
                         shownCount, hidden.size(), g_scan.actors.size(), cell->IsInteriorCell());
        }
    }

    void ClearEntityCache() {
        std::lock_guard<std::mutex> lock(g_entityMutex);
        g_entityCache.clear();
    }

    void ProjectEntities(RE::NiCamera* a_cam, float a_floorCutZ) {
        auto& camData  = a_cam->GetRuntimeData();
        auto& camData2 = a_cam->GetRuntimeData2();
        std::vector<CachedEntity> next;
        next.reserve(g_scan.entities.size() + g_scan.actors.size());
        for (const auto& e : g_scan.entities) {
            if (!e.discovered) continue;
            if (EntityMarkerSource::IsAboveFloorCut(e, a_floorCutZ)) continue;
            float sx, sy, sz;
            if (!RE::NiCamera::WorldPtToScreenPt3(camData.worldToCam, camData2.port, e.position, sx, sy, sz, 1e-5f) ||
                !MapDraw::ProjectionDepthValid(sz)) continue;
            next.push_back({ sx, 1.0f - sy, e.formID, false, e.category, e.subCategory, {}, false });
        }
        for (const auto& a : g_scan.actors) {
            float sx, sy, sz;
            if (!RE::NiCamera::WorldPtToScreenPt3(camData.worldToCam, camData2.port, a.position, sx, sy, sz, 1e-5f) ||
                !MapDraw::ProjectionDepthValid(sz)) continue;
            next.push_back({ sx, 1.0f - sy, a.formID, true, {}, {}, a.allegiance, a.engaged });
        }
        std::lock_guard<std::mutex> lock(g_entityMutex);
        g_entityCache = std::move(next);
    }

    void RefreshProjections() {
        const auto lmBase = GetActiveLocalMapBase();
        if (!lmBase) {
            {
            std::lock_guard<std::mutex> lock(g_cacheMutex);
            g_cache.clear();
            }
            ClearEntityCache();
            return;
        }

        auto* niCam = *reinterpret_cast<RE::NiCamera**>(
            lmBase + kLocalMapCameraOffset + kNiCameraSubOffset);
        if (!niCam) {
            {
            std::lock_guard<std::mutex> lock(g_cacheMutex);
            g_cache.clear();
            }
            ClearEntityCache();
            return;
        }

        RE::FormID currentCell = 0;
        RE::FormID currentWorld = 0;
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (auto* cell = player->GetParentCell()) {
                currentCell = cell->GetFormID();
                if (!cell->IsInteriorCell()) {
                    if (auto* ws = player->GetWorldspace()) {
                        currentWorld = ws->GetFormID();
                    }
                }
            }
        }

        auto& camData  = niCam->GetRuntimeData();
        auto& camData2 = niCam->GetRuntimeData2();

        std::vector<CachedMarker> next;
        auto markers = MarkerManager::GetSingleton()->GetMarkers();
        next.reserve(markers.size());

        for (const auto& m : markers) {
            const bool sameScope = (currentWorld != 0)
                ? (m.worldSpaceID == currentWorld)
                : (m.worldSpaceID == 0 && m.cellID == currentCell);
            if (!sameScope) continue;
            const bool ringOnly = (m.id == kVanillaDestId);
            float sx, sy, sz;
            bool inFront = RE::NiCamera::WorldPtToScreenPt3(
                camData.worldToCam, camData2.port, m.position, sx, sy, sz, 1e-5f);
            if (!inFront || !MapDraw::ProjectionDepthValid(sz)) continue;
            next.push_back({ m.id, sx, 1.0f - sy, ResolveMarkerName(m), m.isDestination, false, ringOnly, m.iconType });
        }

        if (auto* player = RE::PlayerCharacter::GetSingleton(); player && !player->GetWorldspace()) {
            // Find the current exterior destination marker (if any).
            const MapMarker* destMarker = nullptr;
            for (const auto& m : markers) {
                if (m.isDestination && m.worldSpaceID != 0) { destMarker = &m; break; }
            }

            const bool keyChanged =
                g_beaconCache.cellID != currentCell ||
                g_beaconCache.destMarkerId != (destMarker ? destMarker->id : 0u) ||
                (destMarker && (g_beaconCache.destWorldID != destMarker->worldSpaceID ||
                                g_beaconCache.destNote != destMarker->note));
            if (keyChanged) {
                g_beaconCache = {};
                g_beaconCache.cellID       = currentCell;
                g_beaconCache.destMarkerId = destMarker ? destMarker->id : 0u;
                if (destMarker) {
                    g_beaconCache.destWorldID = destMarker->worldSpaceID;
                    g_beaconCache.destNote    = destMarker->note;
                    if (auto* exitDoor = FindExitDoorForWorldspaceLM(
                            player->GetParentCell(), destMarker->worldSpaceID)) {
                        const auto& loc = exitDoor->data.location;
                        g_beaconCache.hasDoor = true;
                        g_beaconCache.doorPos = RE::NiPoint3{ loc.x, loc.y, loc.z };
                        // The destination note is already the clean display
                        // name (MarkerManager synthesizes it without a prefix).
                        g_beaconCache.note = LocalizationManager::Format("Navigation.ExitTo",
                                                                        destMarker->note);
                    }
                }
            }

            // Project the cached door position every frame.
            if (g_beaconCache.hasDoor) {
                float sx, sy, sz;
                bool inFront = RE::NiCamera::WorldPtToScreenPt3(
                    camData.worldToCam, camData2.port,
                    g_beaconCache.doorPos, sx, sy, sz, 1e-5f);
                if (inFront && MapDraw::ProjectionDepthValid(sz)) {
                    next.push_back({ 0u, sx, 1.0f - sy, g_beaconCache.note, true, true, false, 0u });
                }
            }
        }

        const auto* mapCamera = reinterpret_cast<const RE::LocalMapCamera*>(lmBase + kLocalMapCameraOffset);
        const bool indoors = currentCell != 0 && currentWorld == 0;
        ProjectEntities(niCam, indoors ? mapCamera->maxExtent.z : std::numeric_limits<float>::max());

        std::lock_guard<std::mutex> lock(g_cacheMutex);
        g_cache = std::move(next);
    }

    void ClearOutOfRangeHover() {
        const auto lmBase = GetActiveLocalMapBase();
        if (!lmBase) return;
        auto* hoveredIdx = reinterpret_cast<std::int32_t*>(lmBase + kHoveredIdxOffset);
        if (*hoveredIdx >= 0 && !HoverImageRenderer::IsWithinLocalHoverRange(*hoveredIdx)) {
            *hoveredIdx = -1;
        }
    }

    using RefreshMarkers_t = void(*)(void*);
    void HookedRefreshMarkers(void* a_menu) {
        if (GetActiveLocalMapBase() && g_scanPending.exchange(false)) ScanEntities();
        RefreshProjections();
        auto orig = reinterpret_cast<RefreshMarkers_t>(g_lmrTrampolineAddr);
        orig(a_menu);
        ClearOutOfRangeHover();
    }

    void DrawRoute(ImDrawList* a_dl, RE::NiCamera* a_cam, float a_vpL, float a_vpT, float a_vpR, float a_vpB,
                   float a_cursorW, float a_cursorH, ImVec2 a_disp, float a_time) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        if (!cell) return;
        const auto route = NavRoute::GetRoute();
        auto* mapWorld = cell->IsInteriorCell() ? nullptr : player->GetWorldspace();
        const RE::FormID mapSpace = mapWorld ? mapWorld->GetFormID() : cell->GetFormID();
        if (route.spaceID != mapSpace || route.points.size() < 2) return;

        auto& camData = a_cam->GetRuntimeData();
        auto& camData2 = a_cam->GetRuntimeData2();
        auto project = [&](const RE::NiPoint3& a_p, ImVec2& a_out) {
            float sx, sy, sz;
            if (!RE::NiCamera::WorldPtToScreenPt3(camData.worldToCam, camData2.port, a_p, sx, sy, sz, 1e-5f) ||
                !MapDraw::ProjectionDepthValid(sz)) {
                return false;
            }
            const float menuX = a_vpL + sx * (a_vpR - a_vpL);
            const float menuY = a_vpT + (1.0f - sy) * (a_vpB - a_vpT);
            a_out = ImVec2((menuX / a_cursorW) * a_disp.x, (menuY / a_cursorH) * a_disp.y);
            return true;
        };

        std::vector<ImVec2> pts;
        std::vector<float> arcs;
        float arc = 0.0f;
        for (std::size_t i = 0; i < route.points.size(); ++i) {
            if (i > 0) arc += std::hypot(route.points[i].x - route.points[i - 1].x, route.points[i].y - route.points[i - 1].y);
            ImVec2 screen;
            if (project(route.points[i], screen)) {
                pts.push_back(screen);
                arcs.push_back(arc);
            }
        }

        std::vector<ImVec2> restPts;
        std::vector<float> restArcs;
        if (!pts.empty()) {
            const auto rest = NavRoute::RestPoints(route, mapWorld);
            for (std::size_t i = 0; i < rest.size(); ++i) {
                if (i > 0) arc += std::hypot(rest[i].x - rest[i - 1].x, rest[i].y - rest[i - 1].y);
                ImVec2 screen;
                if (project(rest[i], screen)) {
                    restPts.push_back(screen);
                    restArcs.push_back(arc);
                }
            }
        }

        const auto* s = Settings::GetSingleton();
        MapDraw::RouteTrailStyle style;
        style.line = IM_COL32(s->navRouteColorR, s->navRouteColorG, s->navRouteColorB, s->navRouteColorA);
        style.glow = IM_COL32(s->navRouteGlowR, s->navRouteGlowG, s->navRouteGlowB, s->navRouteGlowA);
        style.chevron = IM_COL32(s->navRouteChevronR, s->navRouteChevronG, s->navRouteChevronB, s->navRouteChevronA);
        MapDraw::DrawRouteTrail(a_dl, pts, arcs, restPts, restArcs, style, UIScale::Px(s->navRouteThickness), UIScale::Master(), a_time,
                                MapDraw::kOwnEndArc, "localMapRoute");
    }

    struct DrawnEntity {
        ImVec2        pos;
        RE::FormID    formID;
        bool          isActor;
        EntityMarkerSource::Category    category;
        EntityMarkerSource::SubCategory subCategory;
        ActorMarkerSource::ActorMarker::Allegiance allegiance;
        bool          engaged;
        LocalMapLegend::Row row;
    };

    std::vector<DrawnEntity> BuildDrawnEntities(float a_vpL, float a_vpT, float a_vpR, float a_vpB,
                                                float a_cursorW, float a_cursorH, ImVec2 a_disp,
                                                LocalMapLegend::Counts& a_counts) {
        std::vector<DrawnEntity> drawn;
        std::lock_guard<std::mutex> lock(g_entityMutex);
        drawn.reserve(g_entityCache.size());
        for (const auto& c : g_entityCache) {
            const auto row = c.isActor ? LocalMapLegend::RowForActor(c.allegiance)
                                       : LocalMapLegend::RowForEntity(c.category, c.subCategory);
            const bool shown = c.isActor ? LocalMapLegend::IsRowShown(row)
                                         : Settings::GetSingleton()->LocalLegendShows(c.category, c.subCategory);
            if (row != LocalMapLegend::kNoRow) ++a_counts[static_cast<std::size_t>(row)];
            if (!shown) continue;

            if (c.nx < 0.0f || c.nx > 1.0f || c.ny < 0.0f || c.ny > 1.0f) continue;
            const float menuX = a_vpL + c.nx * (a_vpR - a_vpL);
            const float menuY = a_vpT + c.ny * (a_vpB - a_vpT);
            drawn.push_back({ ImVec2((menuX / a_cursorW) * a_disp.x, (menuY / a_cursorH) * a_disp.y),
                              c.formID, c.isActor, c.category, c.subCategory, c.allegiance, c.engaged, row });
        }
        return drawn;
    }

    float EntityBadgeSide() {
        return UIScale::Px(static_cast<float>(Settings::GetSingleton()->navInspectEntityIconSize) * 0.5f) * 2.0f;
    }

    float ActorDotRadius() {
        return UIScale::Px(static_cast<float>(Settings::GetSingleton()->navInspectActorDotSize));
    }

    ImU32 EntityFallbackColor(EntityMarkerSource::Category a_cat) {
        using Cat = EntityMarkerSource::Category;
        switch (a_cat) {
            case Cat::Corpse:     return MapTheme::kEntityCorpse;
            case Cat::Ingredient: return MapTheme::kEntityIngredient;
            case Cat::Container:  return MapTheme::kEntityContainer;
            default:              return MapTheme::kEntityLoot;
        }
    }

    ImU32 ActorColor(const DrawnEntity& a_actor) {
        using Al = ActorMarkerSource::ActorMarker::Allegiance;
        switch (a_actor.allegiance) {
            case Al::Ally:    return MapTheme::kActorAlly;
            case Al::Hostile: return a_actor.engaged ? MapTheme::kActorHostile : MapTheme::kActorHostileIdle;
            case Al::Animal:  return MapTheme::kActorAnimal;
            default:          return MapTheme::kActorNeutral;
        }
    }

    void DrawEntityLayer(ImDrawList* a_dl, const std::vector<DrawnEntity>& a_entities) {
        const float badgeSide = EntityBadgeSide();
        const float dotRadius = ActorDotRadius();
        for (const auto& e : a_entities) {
            if (e.isActor) {
                MapDraw::DrawDotFx(a_dl, e.pos, dotRadius, ActorColor(e));
                continue;
            }
            ID3D11ShaderResourceView* icon = nullptr;
            if (const char* sub = EntityMarkerSource::IconNameFor(e.category, e.subCategory)) {
                icon = TextureManager::GetIconByName(sub);
            }
            if (const char* cat = EntityMarkerSource::CategoryIconName(e.category); !icon && cat) {
                icon = TextureManager::GetIconByName(cat);
            }
            if (icon) {
                MapDraw::DrawEntityIconBadge(a_dl, icon, e.pos, badgeSide, 1.0f, true);
            } else {
                MapDraw::DrawDotFx(a_dl, e.pos, UIScale::Px(4.0f), EntityFallbackColor(e.category));
            }
        }
    }

    const DrawnEntity* PickHoveredEntity(const std::vector<DrawnEntity>& a_entities, ImVec2 a_mouse) {
        const float badgeHalf = EntityBadgeSide() * 0.5f;
        const float dotHalf = ActorDotRadius() + UIScale::Px(4.0f);
        for (auto it = a_entities.rbegin(); it != a_entities.rend(); ++it) {
            const float half = it->isActor ? dotHalf : badgeHalf;
            const MapDraw::Rect box{ ImVec2(it->pos.x - half, it->pos.y - half),
                                     ImVec2(it->pos.x + half, it->pos.y + half) };
            if (MapDraw::PointInRect(a_mouse, box)) return &*it;
        }
        return nullptr;
    }

    std::string ResolveEntityName(RE::FormID a_formID) {
        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_formID);
        if (!ref) return {};
        const auto owner = EntityMarkerSource::GetAshPileActor(*ref);
        auto* named = owner ? owner.get() : ref;
        const char* name = named->GetDisplayFullName();
        return name ? name : std::string{};
    }
}

void LocalMapRenderer::OnMapOpened() {
    g_scanPending.store(true);
}

void LocalMapRenderer::OnMapClosed() {
    g_scanPending.store(false);
    g_scan = {};
    ClearEntityCache();
}

void LocalMapRenderer::RequestRescan() {
    g_scanPending.store(true);
}

void LocalMapRenderer::Install() {
    REL::Relocation<std::uintptr_t> target{ kRefreshMarkersID };
    const std::uint64_t targetAddr = target.address();
    const std::uint64_t hookAddr   = reinterpret_cast<std::uint64_t>(&HookedRefreshMarkers);

    g_lmrDetour = std::make_unique<PLH::x64Detour>(targetAddr, hookAddr, &g_lmrTrampolineAddr);

    if (!g_lmrDetour->hook()) {
        logger::error("LocalMapRenderer: RefreshMarkers hook failed");
        g_lmrDetour.reset();
        return;
    }
    logger::info("LocalMapRenderer hook installed | target={:X} | trampoline={:X}",
                 targetAddr, g_lmrTrampolineAddr);
}

void LocalMapRenderer::Draw() {
    auto* ui = RE::UI::GetSingleton();
    if (!ui || !ui->IsMenuOpen(RE::MapMenu::MENU_NAME)) {
        _activeMarkerId = 0;
        _removeButtonTarget.store(0);
        _destButtonTarget.store(0);
        _editButtonTarget.store(0);
        _beaconHovered.store(false);
        return;
    }
    if (MenuUtils::ShouldBlockMapOverlay()) {
        _activeMarkerId = 0;
        _removeButtonTarget.store(0);
        _destButtonTarget.store(0);
        _editButtonTarget.store(0);
        _beaconHovered.store(false);
        return;
    }

    auto mapMenu = ui->GetMenu<RE::MapMenu>();
    if (!mapMenu) return;

    if (IsMapFading()) {
        _activeMarkerId = 0;
        _removeButtonTarget.store(0);
        _destButtonTarget.store(0);
        _editButtonTarget.store(0);
        _beaconHovered.store(false);
        return;
    }

    const auto lmBase = reinterpret_cast<std::uintptr_t>(mapMenu.get()) + kLocalMapBaseOffset;
    if (*reinterpret_cast<const std::uint8_t*>(lmBase + kModeByteOffset) != 1) {
        _activeMarkerId = 0;
        _removeButtonTarget.store(0);
        _destButtonTarget.store(0);
        _editButtonTarget.store(0);
        _beaconHovered.store(false);
        return;
    }

    NavPerf::Laps perfLaps("localMap", "panels");

    ImDrawList* dl       = ImGui::GetBackgroundDrawList();
    ImVec2      dispSize = ImGui::GetIO().DisplaySize;

    ImVec2 mouse{ -1.0f, -1.0f };
    float cursorW = 1.0f;
    float cursorH = 1.0f;
    if (auto* cursor = RE::MenuCursor::GetSingleton()) {
        cursorW = cursor->screenWidthX;
        cursorH = cursor->screenWidthY;
        if (cursorW > 0.0f && cursorH > 0.0f)
            mouse = ImVec2((cursor->cursorPosX / cursorW) * dispSize.x,
                           (cursor->cursorPosY / cursorH) * dispSize.y);
    }
    if (cursorW <= 0.0f) cursorW = 1.0f;
    if (cursorH <= 0.0f) cursorH = 1.0f;

    float vpL = *reinterpret_cast<const float*>(lmBase + 0x30);
    float vpT = *reinterpret_cast<const float*>(lmBase + 0x34);
    float vpR = *reinterpret_cast<const float*>(lmBase + 0x38);
    float vpB = *reinterpret_cast<const float*>(lmBase + 0x3c);

    struct Projected {
        std::uint32_t id;
        float         px, py;
        std::string   note;
        bool          isDestination;
        bool          isExitDoorBeacon;
        bool          isRingOnly;
        std::uint32_t iconType;
        bool          offscreen;       // beacon only: door projects outside the viewport
        float         dirX, dirY;      // beacon only: unit direction toward the real door pos
    };
    std::vector<Projected> visible;
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        visible.reserve(g_cache.size());
        for (const auto& c : g_cache) {
            const bool out = (c.nx < 0.0f || c.nx > 1.0f || c.ny < 0.0f || c.ny > 1.0f);
            if (out && !c.isExitDoorBeacon) continue;
            const float cnx = std::clamp(c.nx, 0.0f, 1.0f);
            const float cny = std::clamp(c.ny, 0.0f, 1.0f);
            float menuX = vpL + cnx * (vpR - vpL);
            float menuY = vpT + cny * (vpB - vpT);
            float px = (menuX / cursorW) * dispSize.x;
            float py = (menuY / cursorH) * dispSize.y;
            float dirX = 0.0f, dirY = 0.0f;
            if (out) {
                // Direction from the clamped edge point toward the real door.
                float rMenuX = vpL + c.nx * (vpR - vpL);
                float rMenuY = vpT + c.ny * (vpB - vpT);
                float rx = (rMenuX / cursorW) * dispSize.x - px;
                float ry = (rMenuY / cursorH) * dispSize.y - py;
                float len = std::sqrt(rx * rx + ry * ry);
                if (len > 1e-3f) { dirX = rx / len; dirY = ry / len; }
            }
            visible.push_back({ c.id, px, py, c.note, c.isDestination, c.isExitDoorBeacon, c.isRingOnly, c.iconType, out, dirX, dirY });
        }

    }

    perfLaps.Mark("markers");
    LocalMapLegend::Counts legendCounts{};
    const auto drawnEntities = BuildDrawnEntities(vpL, vpT, vpR, vpB, cursorW, cursorH, dispSize, legendCounts);
    constexpr float kLegendCornerInset = 24.0f;
    LocalMapLegend::Draw(legendCounts,
                         ImVec2((vpL / cursorW) * dispSize.x + UIScale::Px(kLegendCornerInset),
                                (vpT / cursorH) * dispSize.y + UIScale::Px(kLegendCornerInset)));
    perfLaps.Mark("entities");

    auto* niCam = *reinterpret_cast<RE::NiCamera**>(lmBase + kLocalMapCameraOffset + kNiCameraSubOffset);
    std::vector<std::vector<ImVec2>> visibleSegments;
    std::vector<std::vector<float>> visibleSegmentZ;
    float playerTrailZ = 0.0f;
    bool headNearPlayer = false;
    if (niCam && Settings::GetSingleton()->enablePathTracking &&
        Settings::GetSingleton()->pathTrailVisible) {
        auto& camData  = niCam->GetRuntimeData();
        auto& camData2 = niCam->GetRuntimeData2();
        auto segments = PathTracker::GetSingleton()->GetSegments();
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            // Elevation bands are relative to where the player is RIGHT NOW, so
            // this is read live every frame, not cached with the trail.
            playerTrailZ = player->GetPosition().z;
            if (!segments.empty() && !segments.back().empty()) {
                const auto& head = segments.back().back();
                const auto  ppos = player->GetPosition();
                const float hx = ppos.x - head.x, hy = ppos.y - head.y, hz = ppos.z - head.z;
                headNearPlayer = (hx * hx + hy * hy + hz * hz) < (250.0f * 250.0f);
            }
        }
        visibleSegments.reserve(segments.size());
        visibleSegmentZ.reserve(segments.size());
        for (const auto& seg : segments) {
            std::vector<ImVec2> vseg;
            std::vector<float>  vsegZ;
            vseg.reserve(seg.size());
            vsegZ.reserve(seg.size());
            for (const auto& pt : seg) {
                float sx, sy, sz;
                bool inFront = RE::NiCamera::WorldPtToScreenPt3(
                    camData.worldToCam, camData2.port, pt, sx, sy, sz, 1e-5f);
                if (inFront && MapDraw::ProjectionDepthValid(sz)) {
                    float menuX = vpL + sx * (vpR - vpL);
                    float menuY = vpT + (1.0f - sy) * (vpB - vpT);
                    float px = (menuX / cursorW) * dispSize.x;
                    float py = (menuY / cursorH) * dispSize.y;
                    vseg.push_back(ImVec2(px, py));
                    vsegZ.push_back(pt.z);   // same branch: keeps the arrays aligned
                }
            }
            if (!vseg.empty()) {
                visibleSegments.push_back(std::move(vseg));
                visibleSegmentZ.push_back(std::move(vsegZ));
            }
        }

    }

    perfLaps.Mark("trailProject");

    ImVec2 clipMin((vpL / cursorW) * dispSize.x, (vpT / cursorH) * dispSize.y);
    ImVec2 clipMax((vpR / cursorW) * dispSize.x, (vpB / cursorH) * dispSize.y);
    dl->PushClipRect(clipMin, clipMax, true);

    auto* scaleSet = Settings::GetSingleton();
    ImFont* titleFont = FontManager::GetSingleton()->GetHeadingFont();
    if (!titleFont) titleFont = ImGui::GetFont();
    const float fontRatio      = titleFont->LegacySize / ImGui::GetFontSize();
    const float fontScale      = UIScale::Font();
    const float geometryScale  = UIScale::Master();
    const float titleBaseScale = std::clamp(scaleSet->titleScale, 0.5f, 3.0f) * fontRatio;
    const float titleScale     = titleBaseScale * fontScale;
    const float bodyScale      = std::clamp(scaleSet->bodyScale, 0.5f, 3.0f) * fontScale;

    const float effectivePinScale = Settings::GetSingleton()->markerIconScale *
        (std::min)(UIScale::UserMaster(), 1.5f) * UIScale::PresentationCompensation();
    const std::string pinSubtitle = PinCard::PinSubtitle();
    const Projected* active = nullptr;
    if (!MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen() &&
        !MapMarkerRenderer::GetSingleton()->IsCustomMenuActive()) {
        if (_activeMarkerId != 0) {
            for (const auto& v : visible) {
                if (v.isExitDoorBeacon || v.isRingOnly) continue;
                if (v.id != _activeMarkerId) continue;
                auto pl   = MapDraw::ComputeInfoPanel(v.px, v.py, v.note.c_str(), pinSubtitle, titleFont, dispSize, titleScale, bodyScale,
                                                      static_cast<float>(scaleSet->markerHoverOffsetX),
                                                      static_cast<float>(scaleSet->markerHoverOffsetY),
                                                      geometryScale, titleBaseScale);
                auto keep = MapDraw::Combine(MapDraw::PinBox(v.px, v.py, geometryScale), pl.panel, 8.0f * geometryScale);
                if (MapDraw::PointInRect(mouse, keep)) active = &v;
                break;
            }
        }
        if (!active) {
            for (const auto& v : visible) {
                if (v.isExitDoorBeacon || v.isRingOnly) continue;
                if (MapDraw::PointInRect(mouse, MapDraw::PinBox(v.px, v.py, geometryScale))) { active = &v; break; }
            }
        }
    }
    const std::uint32_t previousMarkerId = _activeMarkerId;
    _activeMarkerId = active ? active->id : 0;
    if (_activeMarkerId != 0 && _activeMarkerId != previousMarkerId) {
        UISound::PlayMapMarkerHover();
    }

    // Beacon hover: independent of _activeMarkerId. Just the pin under the cursor.
    const Projected* activeBeacon = nullptr;
    for (const auto& v : visible) {
        if (!v.isExitDoorBeacon) continue;
        if (v.offscreen) continue;
        if (MapDraw::PointInRect(mouse, MapDraw::PinBox(v.px, v.py, UIScale::Master()))) { activeBeacon = &v; break; }
    }

    const DrawnEntity* hoveredEntity = nullptr;
    if (!active && !activeBeacon && !HoverImageRenderer::IsLocalMarkerHovered() &&
        !MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen() &&
        !MapMarkerRenderer::GetSingleton()->IsCustomMenuActive() &&
        !LocalMapLegend::IsMouseOver()) {
        hoveredEntity = PickHoveredEntity(drawnEntities, mouse);
    }

    perfLaps.Mark("hover");

    const float timeSec = std::chrono::duration<float>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    if (Settings::GetSingleton()->enablePathTracking) {
        if (Settings::GetSingleton()->pathTrailVisible) {
            MapDraw::DrawPathTrail(dl, visibleSegments, headNearPlayer,
                                   PathTracker::GetSingleton()->IsTracking(),
                                   ImVec2(0.0f, 0.0f), 0.0f, 0.0f, false,
                                   nullptr, 0, 1.0f,
                                   &visibleSegmentZ, playerTrailZ);
        }

        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell   = player ? player->GetParentCell() : nullptr;
            if (cell && cell->IsInteriorCell()) {
                bool isTracking = PathTracker::GetSingleton()->IsTracking();
                // Key name comes from the live bind, so a rebind is reflected without
                // a translator having to guess which key the player uses.
                const char* trackKeyName =
                    InputHandler::DIKToKeyName(Settings::GetSingleton()->pathTrackKey);
                const std::string legendStr = LocalizationManager::Format(
                    isTracking ? "PathTracking.LegendOn" : "PathTracking.LegendPaused", trackKeyName);
                const char* legendText = legendStr.c_str();
                ImU32 legendColor = isTracking ? IM_COL32(100, 255, 100, 255) : IM_COL32(200, 200, 200, 255);
                float legendX = (vpL / cursorW) * dispSize.x + 10.0f;
                float legendY = (vpT / cursorH) * dispSize.y + 10.0f;
                dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(legendX, legendY), legendColor, legendText);
            }
        }
    }

    perfLaps.Mark("trailDraw");
    if (const auto* routeSettings = Settings::GetSingleton(); niCam && routeSettings->navRouteEnabled && routeSettings->navRouteShowLocalMap) {
        DrawRoute(dl, niCam, vpL, vpT, vpR, vpB, cursorW, cursorH, dispSize, timeSec);
    }

    perfLaps.Mark("route");
    DrawEntityLayer(dl, drawnEntities);
    perfLaps.Mark("entityLayer");

    for (const auto& v : visible) {
        // Beacon draws its own dot+ring further down; skip so the two don't stack.
        if (v.isDestination && !v.isExitDoorBeacon) {
            MapDraw::DrawDestinationRing(dl, v.px, v.py, timeSec, false, UIScale::Master());
        }
    }

    {
        const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
        for (const auto& v : visible) {
            if (v.isExitDoorBeacon || v.isRingOnly) continue;
            float& anim = _hoverAnim[v.id];
            const float target = (v.id == _activeMarkerId) ? 1.0f : 0.0f;
            const float rate = (target > anim) ? (dt / 0.26f) : (dt / 0.30f);
            anim = std::clamp(anim + (target - anim > 0.0f ? rate : -rate), 0.0f, 1.0f);
        }
        for (auto it = _hoverAnim.begin(); it != _hoverAnim.end(); ) {
            if (it->second <= 0.0f && it->first != _activeMarkerId) it = _hoverAnim.erase(it);
            else ++it;
        }
    }
    for (const auto& v : visible) {
        if (v.isExitDoorBeacon) continue;  // ring/chevron below, no pin
        if (v.isRingOnly) continue;        // ring already drawn; vanilla owns the icon
        const std::uint32_t drawIconType = v.isDestination ? 0u : v.iconType;
        auto* pinSrv = v.isDestination ? TextureManager::GetIconByName("destination")
                                       : TextureManager::GetCategoryIcon(v.iconType, true);
        MapDraw::DrawPin(dl, v.px, v.py, _hoverAnim[v.id], drawIconType, pinSrv,
                         effectivePinScale,
                         Settings::GetSingleton()->PinTintCol(), 1.0f, UIScale::Master());
    }

    for (const auto& v : visible) {
        if (!v.isExitDoorBeacon) continue;
        if (!v.offscreen) {
            // Solid dot anchor + two static outer rings.
            dl->AddCircleFilled(ImVec2(v.px, v.py), UIScale::Px(8.0f), MapTheme::kBeaconBorder);
            dl->AddCircle(ImVec2(v.px, v.py), UIScale::Px(12.0f), MapTheme::kBeaconBorder, 0, UIScale::Px(1.5f));
            dl->AddCircle(ImVec2(v.px, v.py), UIScale::Px(16.0f), MapTheme::kBeaconBorder, 0, UIScale::Px(1.5f));
        } else {
            // Inset the chevron so it sits fully inside the clip rect.
            const float inset = UIScale::Px(18.0f);
            float cx = std::clamp(v.px, clipMin.x + inset, clipMax.x - inset);
            float cy = std::clamp(v.py, clipMin.y + inset, clipMax.y - inset);
            const float ax = v.dirX, ay = v.dirY;      // toward door
            const float bx = -ay,   by = ax;           // perpendicular
            const float tipLen         = UIScale::Px(10.0f);
            const float wingAx         = UIScale::Px(6.0f);
            const float wingBx         = UIScale::Px(8.0f);
            const float chevronOutline = UIScale::Px(1.5f);
            ImVec2 tip(cx + ax * tipLen, cy + ay * tipLen);
            ImVec2 l(cx - ax * wingAx + bx * wingBx, cy - ay * wingAx + by * wingBx);
            ImVec2 r(cx - ax * wingAx - bx * wingBx, cy - ay * wingAx - by * wingBx);
            dl->AddTriangleFilled(tip, l, r, MapTheme::kBeaconBorder);
            dl->AddTriangle(tip, l, r, IM_COL32(0, 0, 0, 200), chevronOutline);
            // Label sits opposite the pointing direction so it stays in view.
            const std::string exitStr = LocalizationManager::Get("Navigation.Exit");
            ImFont* exitFont = ImGui::GetFont();
            const float exitFS = exitFont->LegacySize * fontScale;
            const ImVec2 ts = exitFont->CalcTextSizeA(exitFS, FLT_MAX, 0.0f, exitStr.c_str());
            const float labelOffset = UIScale::Px(14.0f);
            const float labelPad    = UIScale::Px(2.0f);
            ImVec2 tp(cx - ax * labelOffset - ts.x * 0.5f, cy - ay * labelOffset - ts.y * 0.5f);
            const float maxTpX = (std::max)(clipMin.x + labelPad, clipMax.x - ts.x - labelPad);
            const float maxTpY = (std::max)(clipMin.y + labelPad, clipMax.y - ts.y - labelPad);
            tp.x = std::clamp(tp.x, clipMin.x + labelPad, maxTpX);
            tp.y = std::clamp(tp.y, clipMin.y + labelPad, maxTpY);
            dl->AddText(exitFont, exitFS, tp, MapTheme::kBeaconText, exitStr.c_str());
        }
    }

    perfLaps.Mark("pins");

    if (active) {
        auto pl = MapDraw::ComputeInfoPanel(active->px, active->py, active->note.c_str(), pinSubtitle, titleFont, dispSize, titleScale, bodyScale,
                                            static_cast<float>(scaleSet->markerHoverOffsetX),
                                            static_cast<float>(scaleSet->markerHoverOffsetY),
                                            geometryScale, titleBaseScale);

        PinCard::Draw(dl, pl, active->note, pinSubtitle, titleFont, titleScale, bodyScale, geometryScale);
    }
    _removeButtonTarget.store(0);
    _destButtonTarget.store(0);
    _editButtonTarget.store(0);
    _beaconHovered.store(activeBeacon != nullptr);

    if (hoveredEntity) {
        const std::string rowLabel = hoveredEntity->row != LocalMapLegend::kNoRow
                                         ? LocalMapLegend::RowLabel(hoveredEntity->row)
                                         : LocalMapLegend::CategoryLabel(hoveredEntity->category);
        std::string entityName = ResolveEntityName(hoveredEntity->formID);
        const bool named = !entityName.empty();
        if (!named) entityName = rowLabel;
        const std::string entitySubtitle = named ? rowLabel : std::string{};

        auto pl = MapDraw::ComputeInfoPanel(hoveredEntity->pos.x, hoveredEntity->pos.y, entityName.c_str(), entitySubtitle, titleFont, dispSize,
                                            titleScale, bodyScale,
                                            static_cast<float>(scaleSet->markerHoverOffsetX),
                                            static_cast<float>(scaleSet->markerHoverOffsetY),
                                            geometryScale, titleBaseScale);
        PinCard::Draw(dl, pl, entityName, entitySubtitle, titleFont, titleScale, bodyScale, geometryScale);
    }

    if (activeBeacon) {
        const char* beaconLabel = activeBeacon->note.c_str();
        const float pad         = 8.0f * geometryScale;
        ImFont* beaconFont      = ImGui::GetFont();
        const float beaconFS    = beaconFont->LegacySize * fontScale;
        const ImVec2 noteSize   = beaconFont->CalcTextSizeA(beaconFS, FLT_MAX, 0.0f, beaconLabel);
        const float panelW      = noteSize.x + pad * 2.0f;
        const float panelH      = noteSize.y + pad * 2.0f;
        float ox = activeBeacon->px + 14.0f * geometryScale;
        float oy = activeBeacon->py - panelH - 8.0f * geometryScale;
        const float clampMargin = 4.0f * geometryScale;
        const float maxOx = (std::max)(clampMargin, dispSize.x - panelW - clampMargin);
        const float maxOy = (std::max)(clampMargin, dispSize.y - panelH - clampMargin);
        ox = std::clamp(ox, clampMargin, maxOx);
        oy = std::clamp(oy, clampMargin, maxOy);
        const ImVec2 mn(ox, oy);
        const ImVec2 mx(ox + panelW, oy + panelH);
        const float r = MapTheme::kPanelRounding * geometryScale;
        const float borderW = MapTheme::kPanelBorderW * geometryScale;
        dl->AddRectFilled(mn, mx, MapTheme::kBeaconBg, r);
        dl->AddRect(mn, mx, MapTheme::kBeaconBorder, r, borderW);
        dl->AddText(beaconFont, beaconFS,
                    ImVec2(mn.x + pad, mn.y + pad),
                    MapTheme::kBeaconText, beaconLabel);
    }

    dl->PopClipRect();

    if (mouse.x >= 0.0f && mouse.y >= 0.0f)
        MapDraw::RequestCursor(mouse.x, mouse.y);
}
