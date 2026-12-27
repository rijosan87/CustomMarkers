#include "MarkerHoverHook.h"
#include "MapCompat.h"
#include "MapMarkerRenderer.h"
#include "MarkerManager.h"
#include "InputHook.h"
#include "PlaceMarkerHook.h"
#include "HoverImageRenderer.h"
#include "MapLookRemapHook.h"
#include "Settings.h"
#include "DestinationMirror.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <polyhook2/Detour/x64Detour.hpp>

#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include "ImGui/Renderer.h"
#include <imgui.h>

namespace {
    constexpr std::ptrdiff_t kHoveredMarkerOffset = 0x30558;
    constexpr REL::RelocationID kSetSelectedMarkerStringID{ 270681, 216427 };
    constexpr REL::RelocationID kFxDelegateInvokeID{ 80520, 82640 };
    constexpr REL::RelocationID kOnMouseDownID{ 52230, 53117 };

    std::uint64_t                              g_trampolineAddr = 0;
    std::unique_ptr<PLH::x64Detour>            g_detour;

    std::uint64_t                              g_fxInvokeTrampoline = 0;
    std::unique_ptr<PLH::x64Detour>            g_fxInvokeDetour;

    std::uint64_t                              g_onMouseDownTrampoline = 0;
    std::unique_ptr<PLH::x64Detour>            g_onMouseDownDetour;

    const char* g_setSelectedMarkerLiteral = nullptr;

    using UpdateHoveredMarkerFn = void(*)(RE::MapMenu*);
    using FxDelegateInvokeFn    = void(*)(void* /*movie*/,
                                          const char* /*methodName*/,
                                          void* /*args*/,
                                          std::uint64_t /*reserved*/);
    using OnMouseDownFn         = void(*)(RE::MapMenu*);

    bool CtrlHeld() {
        return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    }

    struct GFxValueRaw {
        void*         value;
        std::uint32_t type;
        std::uint32_t pad;
        double        numberValue;
    };
    static_assert(sizeof(GFxValueRaw) == 0x18);

    using GetValuesFn = std::uint32_t(*)(void* a_this, GFxValueRaw** a_values);

    // Tracks last suppress state so we only log on transitions, not every frame.
    static bool s_lastSuppressState = false;

    constexpr float                       kSlideScreensPerSec = 0.15f;
    constexpr std::chrono::milliseconds   kSlideSettle{ 50 };
    float                                 g_previousWorldToCam[4][4]{};
    float                                 g_currentWorldToCam[4][4]{};
    float                                 g_cameraStepSecs = 0.0f;
    std::chrono::steady_clock::time_point g_lastCameraSample{};
    std::chrono::steady_clock::time_point g_lastSlideTime{};
    std::atomic<bool>                     g_markerSliding{ false };

    RE::MapMenu*            g_hoverPassMenu = nullptr;

    void SampleCamera(RE::MapMenu* a_menu) {
        g_cameraStepSecs = 0.0f;
        auto root = a_menu->GetRuntimeData2()->camera.cameraRoot;
        if (!root) return;
        auto& children = root->GetChildren();
        if (children.empty() || !children[0]) return;
        auto* camera = netimmerse_cast<RE::NiCamera*>(children[0].get());
        if (!camera) return;

        std::memcpy(g_previousWorldToCam, g_currentWorldToCam, sizeof(g_previousWorldToCam));
        std::memcpy(g_currentWorldToCam, camera->GetRuntimeData().worldToCam, sizeof(g_currentWorldToCam));
        const auto  now  = std::chrono::steady_clock::now();
        const float secs = std::chrono::duration<float>(now - g_lastCameraSample).count();
        g_lastCameraSample = now;
        if (secs < 0.25f) g_cameraStepSecs = secs;
            }

    bool IsMarkerSliding(RE::MapMenu* a_menu, std::int32_t a_idx) {
        const float speed = HoverImageRenderer::MarkerSlideSpeed(
            a_menu, a_idx, g_previousWorldToCam, g_cameraStepSecs);
        const auto now = std::chrono::steady_clock::now();
        if (speed > kSlideScreensPerSec) g_lastSlideTime = now;

        const bool sliding = now - g_lastSlideTime < kSlideSettle;
        if (sliding != g_markerSliding.exchange(sliding) &&
            Settings::GetSingleton()->cursorVerboseLog) {
            logger::info("MarkerHoverHook: marker {} | idx={} speed={:.3f}",
                         sliding ? "sliding, new hover off" : "settled, hover on", a_idx, speed);
        }
        return sliding;
    }

    constexpr float                     kSweepScreensPerSec = 1.2f;
    constexpr std::chrono::milliseconds kSweepSettle{ 100 };
    ImVec2                                g_lastCursorPos{ -1.0f, -1.0f };
    std::chrono::steady_clock::time_point g_lastCursorSample{};
    std::chrono::steady_clock::time_point g_lastSweepTime{};
    std::atomic<bool>                     g_cursorSweeping{ false };

    void UpdateCursorSweep() {
        if (!ImGui::GetCurrentContext()) return;
        const ImVec2 pos   = ImGui::GetIO().MousePos;
        const float  dispH = ImGui::GetIO().DisplaySize.y;
        const auto   now   = std::chrono::steady_clock::now();

        if (g_lastCursorPos.x >= 0.0f && dispH > 0.0f) {
            const float secs = std::chrono::duration<float>(now - g_lastCursorSample).count();
            if (secs > 0.0f && secs < 0.25f) {
                const float dx = pos.x - g_lastCursorPos.x;
                const float dy = pos.y - g_lastCursorPos.y;
                const float screensPerSec = std::sqrt(dx * dx + dy * dy) / dispH / secs;
                if (screensPerSec > kSweepScreensPerSec) g_lastSweepTime = now;
            }
        }
        g_lastCursorPos    = pos;
        g_lastCursorSample = now;

        const bool sweeping = now - g_lastSweepTime < kSweepSettle;
        if (sweeping != g_cursorSweeping.exchange(sweeping) &&
            Settings::GetSingleton()->cursorVerboseLog) {
            logger::info("MarkerHoverHook: cursor {}", sweeping ? "sweeping, hover off" : "settled, hover on");
        }
    }

    bool AllowsHover(RE::MapMenu* a_menu, std::int32_t a_idx) {
        const bool sliding = IsMarkerSliding(a_menu, a_idx);
        return sliding || g_cursorSweeping.load() ? HoverImageRenderer::KeepsHover(a_menu, a_idx)
                                                  : HoverImageRenderer::IsWithinHoverRange(a_menu, a_idx);
    }

    void HookedFxDelegateInvoke(void* a_movie, const char* a_methodName,
                                void* a_args, std::uint64_t a_reserved) {
        if (MapCompat::MapFeaturesOff()) {
            reinterpret_cast<FxDelegateInvokeFn>(g_fxInvokeTrampoline)(a_movie, a_methodName, a_args, a_reserved);
            return;
        }
        const bool isOurMethod = (a_methodName == g_setSelectedMarkerLiteral);

        if (isOurMethod && a_args) {
            bool suppress = CtrlHeld() || MapLookRemapHook::IsTilting()
                               || ((g_cursorSweeping.load() || g_markerSliding.load()) && !g_hoverPassMenu)
                               || InputHook::IsTextInputActive()
                               || MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen()
                               || MapMarkerRenderer::GetSingleton()->IsCustomPinHovered()
                               || MapMarkerRenderer::GetSingleton()->CursorOverPanel()
                               || (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse);

            if (suppress || g_hoverPassMenu) {
                auto** vtbl = *reinterpret_cast<void***>(a_args);
                auto getValues = reinterpret_cast<GetValuesFn>(vtbl[1]);

                GFxValueRaw* values = nullptr;
                std::uint32_t count = getValues(a_args, &values);

                if (!suppress && values && count > 0 && (values[count - 1].type & 0xFF) == 3) {
                    suppress = !AllowsHover(
                        g_hoverPassMenu, static_cast<std::int32_t>(values[count - 1].numberValue));
                }

                if (suppress && values) {
                    // Keep the icon zoomed while its right-click menu is open.
                    const std::int32_t menuIdx = HoverImageRenderer::GetOpenMenuMarkerIndex();
                    const double sent = menuIdx >= 0 ? static_cast<double>(menuIdx) : -1.0;
                    for (std::uint32_t i = 0; i < count; ++i) {
                        values[i].value       = nullptr;
                        values[i].type        = 3; // kNumber
                        values[i].numberValue = sent;
                    }
                }
            }
        }

        reinterpret_cast<FxDelegateInvokeFn>(g_fxInvokeTrampoline)(
            a_movie, a_methodName, a_args, a_reserved);
    }

    bool IsBCDCarriageMapReady(RE::MapMenu* a_menu) {
        return a_menu && a_menu->uiMovie &&
               a_menu->uiMovie->IsAvailable("_root.WorldMap.BCD__ClickSelectedMarker");
    }

    void HookedOnMouseDown(RE::MapMenu* a_menu) {
        if (MapCompat::MapFeaturesOff()) {
            reinterpret_cast<OnMouseDownFn>(g_onMouseDownTrampoline)(a_menu);
            return;
        }
        if (auto* ui = RE::UI::GetSingleton(); ui &&
            ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
            reinterpret_cast<OnMouseDownFn>(g_onMouseDownTrampoline)(a_menu);
            return;
        }

        if (MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen() ||
            ImGuiRenderer::IsAnyPopupOpen() ||
            (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse)) {
            return;
        }

        if (auto removeId = MapMarkerRenderer::GetSingleton()->GetRemoveButtonTarget();
            removeId != 0) {
            MarkerManager::GetSingleton()->RemoveMarker(removeId);
            return;
        }

        if (auto destId = MapMarkerRenderer::GetSingleton()->GetDestButtonTarget();
            destId != 0) {
            // Real markers only: the synthesized vanilla destination has no
            // hover panel and must never be toggled through this path.
            auto markers = MarkerManager::GetSingleton()->GetUserMarkers();
            bool isCurrentlyDest = false;
            for (const auto& m : markers) {
                if (m.id == destId) { isCurrentlyDest = m.isDestination; break; }
            }
            MarkerManager::GetSingleton()->SetDestination(destId, !isCurrentlyDest);
            return;
        }

        if (auto editId = MapMarkerRenderer::GetSingleton()->GetEditButtonTarget();
            editId != 0) {
            MapMarkerRenderer::GetSingleton()->BeginEditMarker(editId);
            return;
        }

        if (MapMarkerRenderer::GetSingleton()->IsCustomPinHovered()) return;

        if (a_menu) {
            auto base = reinterpret_cast<std::uintptr_t>(a_menu);
            auto hoveredIdx = *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset);
            if (hoveredIdx >= 0) {
                if (HoverImageRenderer::IsHoveredUndiscovered()) {
                    const bool bcdReady = IsBCDCarriageMapReady(a_menu);
                    logger::debug("[BCDCompat] undiscovered click | markerIndex={} | overrideReady={}",
                                  hoveredIdx, bcdReady);
                    if (bcdReady) {
                        reinterpret_cast<OnMouseDownFn>(g_onMouseDownTrampoline)(a_menu);
                    }
                    return;
                }

                PlaceMarkerHook::SuppressNextPlacement();
                reinterpret_cast<OnMouseDownFn>(g_onMouseDownTrampoline)(a_menu);
                return;
            }
        }

        if (MapMarkerRenderer::GetSingleton()->TryHandlePanelClick()) return;

        if (a_menu && MapMarkerRenderer::GetSingleton()->CursorOverPanel()) {
            auto base = reinterpret_cast<std::uintptr_t>(a_menu);
            *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset) = -1;
        }
        DestinationMirror::ScopedHideHandle hide;
        reinterpret_cast<OnMouseDownFn>(g_onMouseDownTrampoline)(a_menu);
    }

    // World marker array: MapMenu+0x30470 data, +0x30480 size, stride 0x38, type at +0x18.
    void UnpinVanillaDestinationFlag(RE::MapMenu* a_menu) {
        const auto base = reinterpret_cast<std::uintptr_t>(a_menu);
        auto* hovered = reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset);
        const std::int32_t idx = *hovered;
        if (idx < 0) return;
        const auto data = *reinterpret_cast<const std::uintptr_t*>(base + 0x30470);
        const auto size = *reinterpret_cast<const std::uint32_t*>(base + 0x30480);
        if (!data || static_cast<std::uint32_t>(idx) >= size) return;
        const auto type = *reinterpret_cast<const std::uint32_t*>(data + static_cast<std::uintptr_t>(idx) * 0x38 + 0x18);
        if (type != 2) return;
        static std::uint32_t s_count = 0;
        if (++s_count <= 5) {
            logger::debug("[DestMirror] unpinned hover on hidden vanilla destination flag (idx={}, #{})", idx, s_count);
        }
        *hovered = -1;
    }

    const char* HoverBlockReason() {
        if (CtrlHeld()) return "ctrl held";
        if (MapLookRemapHook::IsTilting()) return "tilting";
        if (MapMarkerRenderer::GetSingleton()->CursorOverPanel()) return "over panel";
        if (InputHook::IsTextInputActive()) return "text input";
        if (MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen()) return "note dialog";
        if (MapMarkerRenderer::GetSingleton()->IsCustomPinHovered()) return "custom pin";
        if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) return "mouse captured";
        if (g_cursorSweeping.load()) return "cursor sweeping";
        if (g_markerSliding.load()) return "marker sliding";
        return "out of range or destination flag";
    }

    void LogHoverOutcome(std::int32_t a_picked, std::int32_t a_kept) {
        const char* outcome = "no marker picked by the game";
        if (a_picked >= 0) {
            if (a_kept < 0) outcome = HoverBlockReason();
            else outcome = HoverImageRenderer::GetHoveredFormID() ? "shown" : "no card, filtered or not ready";
        }
        static std::int32_t s_lastPicked  = -2;
        static const char*  s_lastOutcome = nullptr;
        if (a_picked == s_lastPicked && outcome == s_lastOutcome) return;
        s_lastPicked  = a_picked;
        s_lastOutcome = outcome;
        const auto* cursor = RE::MenuCursor::GetSingleton();
        logger::info("HoverOutcome: idx={} form={:08X} {} | cursor={:.0f},{:.0f}", a_picked,
                     HoverImageRenderer::GetHoveredFormID(), outcome,
                     cursor ? cursor->cursorPosX : -1.0f, cursor ? cursor->cursorPosY : -1.0f);
    }

    void HookedUpdateHoveredMarker(RE::MapMenu* a_menu) {
        if (MapCompat::MapFeaturesOff()) {
            reinterpret_cast<UpdateHoveredMarkerFn>(g_trampolineAddr)(a_menu);
            if (a_menu && DestinationMirror::IsApplied()) {
                UnpinVanillaDestinationFlag(a_menu);
            }
            return;
        }
        if (a_menu) SampleCamera(a_menu);
        UpdateCursorSweep();
        // Menu just closed: seed the hovered slot so vanilla sends a fresh
        // SetSelectedMarker and the held zoom cannot stick.
        static std::int32_t s_lastMenuIdx = -1;
        const std::int32_t menuIdx = HoverImageRenderer::GetOpenMenuMarkerIndex();
        if (a_menu && s_lastMenuIdx >= 0 && menuIdx < 0) {
            auto base = reinterpret_cast<std::uintptr_t>(a_menu);
            *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset) = s_lastMenuIdx;
        }
        s_lastMenuIdx = menuIdx;
        g_hoverPassMenu = a_menu;
        reinterpret_cast<UpdateHoveredMarkerFn>(g_trampolineAddr)(a_menu);
        g_hoverPassMenu = nullptr;
        if (!a_menu) return;
        const auto* hoveredSlot = reinterpret_cast<const std::int32_t*>(
            reinterpret_cast<std::uintptr_t>(a_menu) + kHoveredMarkerOffset);
        const std::int32_t pickedIdx = *hoveredSlot;
        if (CtrlHeld() || MapLookRemapHook::IsTilting()
                       || MapMarkerRenderer::GetSingleton()->CursorOverPanel()
                       || InputHook::IsTextInputActive()
                       || MapMarkerRenderer::GetSingleton()->IsNoteDialogOpen()
                       || MapMarkerRenderer::GetSingleton()->IsCustomPinHovered()
                       || (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse)) {
            auto base = reinterpret_cast<std::uintptr_t>(a_menu);
            *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset) = -1;
            HoverImageRenderer::DropHeldHover();
        } else if (auto base = reinterpret_cast<std::uintptr_t>(a_menu);
                   !AllowsHover(
                       a_menu, *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset))) {
            *reinterpret_cast<std::int32_t*>(base + kHoveredMarkerOffset) = -1;
        }
        // Its remove-confirm would clear our handle.
        if (DestinationMirror::IsApplied()) {
            UnpinVanillaDestinationFlag(a_menu);
        }
        HoverImageRenderer::SampleCardState(a_menu);
        if (Settings::GetSingleton()->cursorVerboseLog) LogHoverOutcome(pickedIdx, *hoveredSlot);
    }
}

bool MarkerHoverHook::IsCursorSweeping() {
    return g_cursorSweeping.load();
}

void MarkerHoverHook::Install() {
    REL::Relocation<std::uintptr_t> target{ REL::RelocationID(52224, 53111) };
    const std::uint64_t targetAddr = target.address();
    const std::uint64_t hookAddr   = reinterpret_cast<std::uint64_t>(&HookedUpdateHoveredMarker);

    g_detour = std::make_unique<PLH::x64Detour>(targetAddr, hookAddr, &g_trampolineAddr);

    if (!g_detour->hook()) {
        logger::error("MarkerHoverHook: PolyHook x64Detour::hook() returned false");
        g_detour.reset();
        return;
    }

    logger::info("MarkerHoverHook installed | target={:X} | trampoline={:X}",
                 targetAddr, g_trampolineAddr);

    // Resolve the runtime address of the ".rdata" literal "SetSelectedMarker"
    // so the FxDelegate::Invoke detour can pointer-compare against it.
    REL::Relocation<const char*> stringLit{ kSetSelectedMarkerStringID };
    g_setSelectedMarkerLiteral = stringLit.get();

    REL::Relocation<std::uintptr_t> fxInvokeTarget{ kFxDelegateInvokeID };
    const std::uint64_t fxTargetAddr = fxInvokeTarget.address();
    const std::uint64_t fxHookAddr   = reinterpret_cast<std::uint64_t>(&HookedFxDelegateInvoke);

    g_fxInvokeDetour = std::make_unique<PLH::x64Detour>(
        fxTargetAddr, fxHookAddr, &g_fxInvokeTrampoline);

    if (!g_fxInvokeDetour->hook()) {
        logger::error("MarkerHoverHook: FxDelegate::Invoke detour failed");
        g_fxInvokeDetour.reset();
        return;
    }

    logger::info("FxDelegate::Invoke hook installed | target={:X} | trampoline={:X} | literalVA={}",
                 fxTargetAddr, g_fxInvokeTrampoline,
                 static_cast<const void*>(g_setSelectedMarkerLiteral));

    REL::Relocation<std::uintptr_t> onMouseDownTarget{ kOnMouseDownID };
    const std::uint64_t mdTargetAddr = onMouseDownTarget.address();
    const std::uint64_t mdHookAddr   = reinterpret_cast<std::uint64_t>(&HookedOnMouseDown);

    g_onMouseDownDetour = std::make_unique<PLH::x64Detour>(
        mdTargetAddr, mdHookAddr, &g_onMouseDownTrampoline);

    if (!g_onMouseDownDetour->hook()) {
        logger::error("MarkerHoverHook: OnMouseDown detour failed");
        g_onMouseDownDetour.reset();
        return;
    }

    logger::info("OnMouseDown hook installed | target={:X} | trampoline={:X}",
                 mdTargetAddr, g_onMouseDownTrampoline);
}
