#pragma once

#include <RE/Skyrim.h>
#include <vector>

namespace NavRoute {
    struct Route {
        RE::FormID                spaceID = 0;
        RE::NiPoint3              target{};
        std::vector<RE::NiPoint3> points;
        bool                      partial = false;
        std::vector<RE::NiPoint3> beyond;
        std::vector<RE::NiPoint3> lead;
        RE::FormID                outsideWorld = 0;
        std::vector<RE::NiPoint3> outside;
    };

    void Update();

    Route GetRoute();

    std::vector<RE::NiPoint3> RestPoints(const Route& a_route, RE::TESWorldSpace* a_mapWorld);

    bool GetWalkingDistance(const RE::NiPoint3& a_target, float& a_units, bool& a_estimate);

    void OnRevert();
}
