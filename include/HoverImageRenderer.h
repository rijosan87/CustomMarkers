#pragma once

// Renders preview location artwork and screenshots in hover stat cards.

#include <RE/Skyrim.h>
#include <imgui.h>
#include <string>

namespace HoverImageRenderer {
    void Init();

    bool PreloadImages();

    void SampleCardState(RE::MapMenu* a_menu);
    bool IsWithinHoverRange(RE::MapMenu* a_menu, std::int32_t a_idx);

    bool KeepsHover(RE::MapMenu* a_menu, std::int32_t a_idx);
    void DropHeldHover();

    void Draw();

    float MarkerSlideSpeed(RE::MapMenu* a_menu, std::int32_t a_idx,
                           const float (*a_previousWorldToCam)[4], float a_secs);

    void OpenContextMenu();

    // Marker index the vanilla right-click menu is open for, or -1.
    std::int32_t GetOpenMenuMarkerIndex();

    bool IsLocalMarkerHovered();

    bool IsWithinLocalHoverRange(std::int32_t a_idx);

    void OpenLocalContextMenu();

    RE::FormID GetHoveredFormID();

    RE::FormID GetHoveredHoldID();

    bool IsHoveredDiscovered();

    bool IsHoveredUndiscovered();
    std::string FormatMarkerDistance(float a_units, int a_unitSystem);
}
