// Receiving side of CustomMarkersAPI.h. Called by other SKSE plugins, from any thread.

#include "CustomMarkersAPI.h"
#include "LocalizationManager.h"
#include "MapCompat.h"
#include "MarkerManager.h"

namespace {
    using CustomMarkersAPI::Destination;
    using CustomMarkersAPI::Result;

    Result Set(const Destination& a_dest) {
        if (a_dest.version != 1) return Result::BadRequest;
        if (MapCompat::MapFeaturesOff()) return Result::MapOff;

        if (a_dest.worldSpaceID != 0) {
            if (!RE::TESForm::LookupByID<RE::TESWorldSpace>(a_dest.worldSpaceID)) return Result::BadRequest;
        } else {
            const auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_dest.cellID);
            if (!cell || !cell->IsInteriorCell()) return Result::BadRequest;
        }

        std::string name = a_dest.name ? a_dest.name : "";
        if (name.empty()) name = LocalizationManager::Get("Labels.CustomMarker");
        const bool set = MarkerManager::GetSingleton()->SetVanillaDestination(
            name, 0, a_dest.worldSpaceID, a_dest.worldSpaceID ? 0 : a_dest.cellID, { a_dest.x, a_dest.y, a_dest.z });
        return set ? Result::OK : Result::BadRequest;
    }

    Result Clear(const Destination& a_dest) {
        if (a_dest.version != 1) return Result::BadRequest;
        const bool cleared = MarkerManager::GetSingleton()->RemoveForeignDestination(
            a_dest.worldSpaceID, a_dest.worldSpaceID ? 0 : a_dest.cellID, { a_dest.x, a_dest.y, a_dest.z });
        return cleared ? Result::OK : Result::NotThisOne;
    }
}

extern "C" __declspec(dllexport) Result CustomMarkers_SetDestination(const Destination* a_dest) {
    const auto result = a_dest ? Set(*a_dest) : Result::BadRequest;
    logger::debug("[DestinationAPI] set: result={}", static_cast<std::uint32_t>(result));
    return result;
}

extern "C" __declspec(dllexport) Result CustomMarkers_ClearDestination(const Destination* a_dest) {
    const auto result = a_dest ? Clear(*a_dest) : Result::BadRequest;
    logger::debug("[DestinationAPI] clear: result={}", static_cast<std::uint32_t>(result));
    return result;
}
