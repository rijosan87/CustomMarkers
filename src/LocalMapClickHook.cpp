#include "LocalMapClickHook.h"
#include "MapCompat.h"
#include "MarkerManager.h"
#include "MapMarkerRenderer.h"
#include "LocalMapRenderer.h"
#include "DestinationMirror.h"
#include "Settings.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <polyhook2/Detour/x64Detour.hpp>

#include <imgui.h>

#include <Windows.h>
#include <cmath>
#include <memory>

namespace {
    std::uint64_t                              g_trampolineAddr = 0;
    std::unique_ptr<PLH::x64Detour>            g_detour;

    bool g_leftPressOnPanel = false;

    using ScreenToWorldRay_t =
        bool(*)(RE::NiCamera*, int, int, RE::NiPoint3*, RE::NiPoint3*, float, float);

    bool RayAtZ(const RE::NiPoint3& a, const RE::NiPoint3& b, float planeZ,
                RE::NiPoint3& out) {
        float dz = b.z - a.z;
        if (std::abs(dz) < 1e-6f) return false;
        float t = (planeZ - a.z) / dz;
        out.x   = a.x + t * (b.x - a.x);
        out.y   = a.y + t * (b.y - a.y);
        out.z   = planeZ;
        return true;
    }

    bool TryPlaceAtCursor() {
        const bool verbose = Settings::GetSingleton()->inputVerboseLog;
        if (verbose) {
            logger::info("[InputVerbose] local_place begin runtime={}",
                         REL::Module::get().version().string("."));
        }

        auto* ui = RE::UI::GetSingleton();
        if (!ui) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=no_ui");
            return false;
        }
        auto mapMenu = ui->GetMenu<RE::MapMenu>();
        if (!mapMenu) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=no_map_menu");
            return false;
        }

        const auto base         = reinterpret_cast<std::uintptr_t>(mapMenu.get());
        const auto localMapBase = base + 0x60;
        auto* cam = *reinterpret_cast<RE::NiCamera**>(localMapBase + 0x302F8);
        if (!cam) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=no_camera");
            return false;
        }

        // Cursor must come from the same source LocalMapRenderer projects against.
        auto* menuCursor = RE::MenuCursor::GetSingleton();
        if (!menuCursor || menuCursor->screenWidthX <= 0.f || menuCursor->screenWidthY <= 0.f) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=invalid_cursor");
            return false;
        }

        float vpL = *reinterpret_cast<const float*>(localMapBase + 0x30);
        float vpT = *reinterpret_cast<const float*>(localMapBase + 0x34);
        float vpR = *reinterpret_cast<const float*>(localMapBase + 0x38);
        float vpB = *reinterpret_cast<const float*>(localMapBase + 0x3c);

        float vpWidth = vpR - vpL;
        float vpHeight = vpB - vpT;
        if (vpWidth <= 0.f || vpHeight <= 0.f) {
            if (verbose) {
                logger::info("[InputVerbose] local_place failed reason=invalid_viewport width={} height={}",
                             vpWidth, vpHeight);
            }
            return false;
        }

        float localX = menuCursor->cursorPosX - vpL;
        float localY = menuCursor->cursorPosY - vpT;

        // CommonLib's NiCamera::WindowPointToRay mapping. Do not reuse the AE
        // ID on SE; 70630 resolves to a different SE function.
        REL::Relocation<ScreenToWorldRay_t> screenToWorldRay{ REL::RelocationID(69263, 70630) };

        RE::NiPoint3 rayA{}, rayDir{};
        bool rayOk = screenToWorldRay(cam,
                                      static_cast<int>(localX),
                                      static_cast<int>(localY),
                                      &rayA, &rayDir,
                                      vpWidth, vpHeight);
        if (verbose) {
            logger::info(
                "[InputVerbose] local_place ray ok={} cursor=({:.1f},{:.1f}) local=({:.1f},{:.1f}) viewport=({:.1f},{:.1f}) origin=({:.1f},{:.1f},{:.1f}) dir=({:.4f},{:.4f},{:.4f})",
                rayOk, menuCursor->cursorPosX, menuCursor->cursorPosY, localX, localY,
                vpWidth, vpHeight, rayA.x, rayA.y, rayA.z, rayDir.x, rayDir.y, rayDir.z);
        }
        if (!rayOk) return false;

        RE::NiPoint3 rayB = rayA + rayDir * 10000.f;

        // Intersect the player's ground plane, not the camera plane (see the
        // long note on the original left-click path for why rayA.z is wrong).
        RE::FormID   cellID       = 0;
        RE::FormID   worldSpaceID = 0;
        float        groundZ      = rayA.z;
        bool         haveCell     = false;
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (auto* cell = player->GetParentCell()) {
                cellID   = cell->GetFormID();
                haveCell = true;
                if (!cell->IsInteriorCell()) {
                    if (auto* ws = player->GetWorldspace()) {
                        worldSpaceID = ws->GetFormID();
                    }
                }
            }
            groundZ = player->GetPositionZ();
        }

        if (!haveCell) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=no_player_cell");
            return false;
        }

        RE::NiPoint3 hitPos{};
        if (!RayAtZ(rayA, rayB, groundZ, hitPos)) {
            if (verbose) logger::info("[InputVerbose] local_place failed reason=ray_parallel groundZ={}", groundZ);
            return false;
        }

        if (verbose) {
            logger::info("[InputVerbose] local_place dialog pos=({:.1f},{:.1f},{:.1f}) world={:08X} cell={:08X}",
                         hitPos.x, hitPos.y, hitPos.z, worldSpaceID, cellID);
        }
        MapMarkerRenderer::GetSingleton()->OpenNoteDialog(hitPos, worldSpaceID, cellID);
        return true;
    }

    bool IsLocalMapReady() {
        auto* ui = RE::UI::GetSingleton();
        auto mapMenu = ui ? ui->GetMenu<RE::MapMenu>() : nullptr;
        if (!mapMenu) return false;
        const auto localMapBase = reinterpret_cast<std::uintptr_t>(mapMenu.get()) + 0x60;
        return *reinterpret_cast<const bool*>(localMapBase + 0x303FC) &&
               *reinterpret_cast<const bool*>(localMapBase + 0x303FE);
    }

    void HideSharedMarkerTrigger(RE::ButtonEvent* a_event) {
        if (!DestinationMirror::IsApplied() || !IsLocalMapReady()) return;
        const auto* userEvents = RE::UserEvents::GetSingleton();
        if (!userEvents) return;
        if (a_event->userEvent == userEvents->click ||
            a_event->userEvent == userEvents->placePlayerMarker) {
            a_event->userEvent = RE::BSFixedString("");
        }
    }

    bool HookedProcessButton(std::uintptr_t a_handler, RE::ButtonEvent* a_event) {
        using func_t = bool(*)(std::uintptr_t, RE::ButtonEvent*);
        auto callOriginal = [&]() -> bool {
            return REL::Relocation<func_t>(g_trampolineAddr)(a_handler, a_event);
        };

        if (!a_handler || !a_event || MapCompat::MapFeaturesOff()) return callOriginal();

        const bool isLeftMouse =
            a_event->GetDevice() == RE::INPUT_DEVICE::kMouse && a_event->GetIDCode() == 0;
        const bool isLeftMouseDown = isLeftMouse && a_event->IsDown();

        if (isLeftMouse && !isLeftMouseDown && g_leftPressOnPanel) {
            if (a_event->IsUp()) g_leftPressOnPanel = false;
            a_event->userEvent = RE::BSFixedString("");
            return true;
        }

        if (!isLeftMouseDown) {
            const bool handled = callOriginal();
            HideSharedMarkerTrigger(a_event);
            return handled;
        }

        struct NeutralizeOnExit {
            RE::ButtonEvent* ev;
            ~NeutralizeOnExit() {
                if (ev) ev->userEvent = RE::BSFixedString("");
            }
        } _neutralize{ a_event };

        if (MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen()) {
            return true;
        }

        if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) {
            g_leftPressOnPanel = true;
            return true;
        }

        // Reach the LocalMapMenu's NiCamera via the live MapMenu in the UI.
        auto* ui = RE::UI::GetSingleton();
        if (!ui) return callOriginal();
        auto mapMenu = ui->GetMenu<RE::MapMenu>();
        if (!mapMenu) return callOriginal();

        const auto base         = reinterpret_cast<std::uintptr_t>(mapMenu.get());
        const auto localMapBase = base + 0x60;
        auto* cam = *reinterpret_cast<RE::NiCamera**>(localMapBase + 0x302F8);
        if (!cam) return callOriginal();

        if (auto removeId = LocalMapRenderer::GetSingleton()->GetRemoveButtonTarget();
            removeId != 0) {
            MarkerManager::GetSingleton()->RemoveMarker(removeId);
            return true;
        }

        // Set/Clear destination button click. Same routing pattern as remove.
        if (auto destId = LocalMapRenderer::GetSingleton()->GetDestButtonTarget();
            destId != 0) {
            // Real markers only: the synthesized vanilla destination has no
            // hover panel and must never be toggled through this path.
            auto markers = MarkerManager::GetSingleton()->GetUserMarkers();
            bool isCurrentlyDest = false;
            for (const auto& m : markers) {
                if (m.id == destId) { isCurrentlyDest = m.isDestination; break; }
            }
            MarkerManager::GetSingleton()->SetDestination(destId, !isCurrentlyDest);
            return true;
        }

        // "Edit Note" button on the local-map hover panel.
        if (auto editId = LocalMapRenderer::GetSingleton()->GetEditButtonTarget();
            editId != 0) {
            MapMarkerRenderer::GetSingleton()->BeginEditMarker(editId);
            return true;
        }

        if (LocalMapRenderer::GetSingleton()->IsCustomPinHovered()) {
            return true;
        }

        if (LocalMapRenderer::GetSingleton()->IsBeaconHovered()) {
            return true;
        }

        const bool ctrlHeld = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const auto hoveredMarkerIndex =
            *reinterpret_cast<const std::int32_t*>(localMapBase + 0x303F8);
        if (hoveredMarkerIndex != -1 && !ctrlHeld) {
            return callOriginal();
        }

        // Always call original so vanilla camera repositioning still works.
        return callOriginal();
    }
}

bool LocalMapClickHook::PlaceAtCursor() {
    return TryPlaceAtCursor();
}

void LocalMapClickHook::Install() {
    REL::Relocation<std::uintptr_t> target{ REL::RelocationID(52088, 52978) };
    const std::uint64_t targetAddr = target.address();
    const std::uint64_t hookAddr   = reinterpret_cast<std::uint64_t>(&HookedProcessButton);

    g_detour = std::make_unique<PLH::x64Detour>(targetAddr, hookAddr, &g_trampolineAddr);

    if (!g_detour->hook()) {
        logger::error("LocalMapClickHook: PolyHook x64Detour::hook() returned false");
        g_detour.reset();
        return;
    }

    logger::info("LocalMapClickHook installed | target={:X} | trampoline={:X}",
                 targetAddr, g_trampolineAddr);
}
