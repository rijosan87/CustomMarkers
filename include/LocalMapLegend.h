#pragma once
#include "ActorMarkerSource.h"
#include "EntityMarkerSource.h"

#include <imgui.h>

#include <array>
#include <cstdint>
#include <string>

namespace LocalMapLegend {
    enum class Row : std::uint8_t {
        Allies, Hostiles, Neutral, Wildlife,
        Chests, Barrels, Sacks, Urns, Coffins, Strongboxes, OtherContainers,
        Weapons, Ammo, Armor, Gold, Keys, Potions, Food, Drinks, Books, SoulGems, Scrolls, OreVeins,
        Humanoids, Creatures,
        LooseIngredients, Plants,
        kCount
    };
    constexpr Row kNoRow = Row::kCount;
    using Counts = std::array<int, static_cast<std::size_t>(Row::kCount)>;

    Row RowForEntity(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub);
    Row RowForActor(ActorMarkerSource::ActorMarker::Allegiance a_allegiance);
    bool IsRowShown(Row a_row);
    std::string RowLabel(Row a_row);
    std::string CategoryLabel(EntityMarkerSource::Category a_cat);

    void Draw(const Counts& a_counts, ImVec2 a_anchor);

    bool IsMouseOver();

    bool TryControllerActivate(float a_x, float a_y);
}
