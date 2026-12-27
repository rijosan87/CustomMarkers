#pragma once
#include <RE/Skyrim.h>
#include <cstdint>
#include <vector>

namespace HoldAreas {
    inline constexpr float kCellUnits  = 4096.0f;
    inline constexpr float kReachUnits = 32768.0f;
    inline constexpr float kFadeCells  = 2.5f;

    struct BorderLine {
        RE::FormID holdA = 0, holdB = 0;
        bool       closed = false;
        std::vector<RE::NiPoint3> points;
    };

    struct HoldGrid {
        float originX = 0.0f, originY = 0.0f;
        int   cols = 0, rows = 0;
        int   holdCount = 0;
        std::vector<RE::FormID>   owner;
        std::vector<float>        vertexZ;
        std::vector<float>        cornerFade;
        std::vector<BorderLine>   borders;
        std::vector<BorderLine>   outlines;
        std::vector<std::uint8_t> markerCells;

        RE::FormID OwnerAt(int a_col, int a_row) const {
            if (a_col < 0 || a_row < 0 || a_col >= cols || a_row >= rows) return 0;
            return owner[static_cast<std::size_t>(a_row) * cols + a_col];
        }
        int MarkersAt(int a_col, int a_row) const {
            if (a_col < 0 || a_row < 0 || a_col >= cols || a_row >= rows) return 0;
            return markerCells[static_cast<std::size_t>(a_row) * cols + a_col];
        }
        float CornerZ(int a_col, int a_row) const {
            return vertexZ[static_cast<std::size_t>(a_row) * (cols + 1) + a_col];
        }
        float CornerFade(int a_col, int a_row) const {
            return cornerFade[static_cast<std::size_t>(a_row) * (cols + 1) + a_col];
        }
        RE::NiPoint3 Corner(int a_col, int a_row) const {
            return { originX + a_col * kCellUnits, originY + a_row * kCellUnits, CornerZ(a_col, a_row) };
        }
        RE::NiPoint3 Centre(int a_col, int a_row) const {
            const float z = (CornerZ(a_col, a_row) + CornerZ(a_col + 1, a_row) + CornerZ(a_col, a_row + 1) +
                             CornerZ(a_col + 1, a_row + 1)) * 0.25f;
            return { originX + (a_col + 0.5f) * kCellUnits, originY + (a_row + 0.5f) * kCellUnits, z };
        }
    };

    const HoldGrid* GridFor(RE::TESWorldSpace* a_world);
}
