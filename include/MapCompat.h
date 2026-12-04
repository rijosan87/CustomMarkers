#pragma once

#include <RE/Skyrim.h>
#include <Windows.h>
#include <array>
#include <cstdint>
#include <string_view>
#include "Settings.h"

namespace MapCompat {

    enum class MapMode : std::int32_t { Full = 0, Shared = 1, Off = 2 };

    inline MapMode Mode() {
        const auto raw = Settings::GetSingleton()->mapMode;
        return (raw >= 0 && raw <= 2) ? static_cast<MapMode>(raw) : MapMode::Full;
    }

    inline bool OwnsHoverCard() { return Mode() == MapMode::Full; }
    inline bool RemapsMapLook() { return Mode() == MapMode::Full; }
    inline bool MapFeaturesOff() { return Mode() == MapMode::Off; }

    struct ForeignMapMod {
        const wchar_t*   dll;
        std::string_view menu;
    };

    inline constexpr std::array kForeignMapMods{
        ForeignMapMod{ L"DetailedMiniMap.dll", "DetailedMiniMap LocalMap" },
    };

    inline bool IsForeignMapMenuOpen() {
        static const auto loaded = [] {
            std::array<bool, kForeignMapMods.size()> out{};
            for (std::size_t i = 0; i < kForeignMapMods.size(); ++i) {
                out[i] = GetModuleHandleW(kForeignMapMods[i].dll) != nullptr;
                if (out[i]) {
                    SKSE::log::info("MapCompat: {} loaded, yielding the map while its menu is open",
                                    kForeignMapMods[i].menu);
                }
            }
            return out;
        }();
        auto* ui = RE::UI::GetSingleton();
        if (!ui) return false;
        for (std::size_t i = 0; i < kForeignMapMods.size(); ++i) {
            if (loaded[i] && ui->IsMenuOpen(kForeignMapMods[i].menu)) return true;
        }
        return false;
    }

    inline bool OwnsMapCursor() {
        return !MapFeaturesOff() && !IsForeignMapMenuOpen();
    }
}
