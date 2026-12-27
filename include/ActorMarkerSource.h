#pragma once

// Tracks nearby living actors (NPCs/creatures) for radar and inspect display.

#include <RE/Skyrim.h>
#include <cstdint>
#include <string>
#include <vector>

namespace ActorMarkerSource {
    struct ActorMarker {
        enum class Allegiance : std::uint8_t { Ally, Hostile, Neutral, Animal };
        RE::FormID   formID;
        RE::NiPoint3 position;
        Allegiance   allegiance;
        bool          engaged = false;
        std::string   name;
        std::uint16_t level = 0;
        bool          isDragon = false;
    };

    constexpr float kActorProximityRadius = 1000.0f;

    constexpr float kDragonRange = 8000.0f;

    float EnemyRange(bool a_isDragon);

    std::vector<ActorMarker> Collect(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_playerPos);

    std::vector<ActorMarker> Collect(RE::TESObjectREFR* a_origin, float a_radius, const RE::NiPoint3& a_playerPos);
}
