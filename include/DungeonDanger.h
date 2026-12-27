#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace DungeonDanger {
    struct Lookup {
        RE::BGSLocation*      editor = nullptr;
        RE::BGSLocation*      reverse = nullptr;
        RE::BGSEncounterZone* zone = nullptr;
        const char*           source = "none";
    };

    using ZoneMap = std::unordered_map<RE::FormID, RE::BGSEncounterZone*>;
    using OwnerMap = std::unordered_map<RE::FormID, RE::BGSLocation*>;

    inline const ZoneMap& ZonesByLocation() {
        static const ZoneMap map = [] {
            ZoneMap out;
            auto* data = RE::TESDataHandler::GetSingleton();
            if (!data) return out;
            for (auto* zone : data->GetFormArray<RE::BGSEncounterZone>()) {
                if (!zone || !zone->data.location) continue;
                auto [it, added] = out.try_emplace(zone->data.location->GetFormID(), zone);
                if (!added && zone->data.minLevel < it->second->data.minLevel) it->second = zone;
            }
            return out;
        }();
        return map;
    }

    inline OwnerMap BuildMarkerOwners(int& a_deadHandles) {
        OwnerMap out;
        a_deadHandles = 0;
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) return out;
        const auto& zones = ZonesByLocation();
        for (auto* location : data->GetFormArray<RE::BGSLocation>()) {
            if (!location) continue;
            const auto marker = location->worldLocMarker.get();
            if (!marker) {
                if (location->worldLocMarker) ++a_deadHandles;
                continue;
            }
            auto [it, added] = out.try_emplace(marker->GetFormID(), location);
            if (!added && !zones.contains(it->second->GetFormID()) && zones.contains(location->GetFormID())) it->second = location;
        }
        return out;
    }

    inline Lookup Resolve(RE::TESObjectREFR* a_marker, const OwnerMap& a_owners) {
        Lookup out;
        out.editor = a_marker->GetEditorLocation();
        if (const auto it = a_owners.find(a_marker->GetFormID()); it != a_owners.end()) out.reverse = it->second;

        const auto& zones = ZonesByLocation();
        const auto tryLocation = [&](const RE::BGSLocation* a_location, const char* a_source) {
            if (out.zone || !a_location) return;
            if (const auto it = zones.find(a_location->GetFormID()); it != zones.end()) {
                out.zone = it->second;
                out.source = a_source;
            }
        };
        tryLocation(out.editor, "editor");
        tryLocation(out.reverse, "reverse");
        return out;
    }

    struct Level {
        int  min = 0;
        int  max = 0;
        bool matchesLowPlayer = false;
        int  locked = 0;
    };

    inline std::atomic<std::uint32_t> mapOpenCount{ 0 };

    inline bool ExpectsEnemies(const RE::BGSLocation* a_location) {
        const auto has = [a_location](RE::FormID a_id) {
            const auto* keyword = RE::TESForm::LookupByID<RE::BGSKeyword>(a_id);
            return keyword && a_location->HasKeyword(keyword);
        };
        if (has(0x00013168) || has(0x00013166) || has(0x00013167)) return false;
        if (has(0x000F5E80) || has(0x000130E7)) return true;
        return has(0x000130DB) && a_location->GetNumKeywords() > 1;
    }

    inline float RespawnHours(const char* a_setting, float a_fallback) {
        auto* settings = RE::GameSettingCollection::GetSingleton();
        const auto* setting = settings ? settings->GetSetting(a_setting) : nullptr;
        return setting ? static_cast<float>(setting->GetInteger()) : a_fallback;
    }

    inline int LockedLevel(const RE::BGSEncounterZone* a_zone) {
        const auto& state = a_zone->gameData;
        if (state.zoneLevel == 0) return 0;
        const bool neverResets = a_zone->data.flags.any(RE::ENCOUNTER_ZONE_DATA::Flag::kNeverResets);
        const bool stillInside = state.detachTime == 0 || state.attachTime > state.detachTime;
        if (neverResets || stillInside) return state.zoneLevel;
        const auto* calendar = RE::Calendar::GetSingleton();
        if (!calendar) return 0;
        const float limit = a_zone->data.location->IsCleared() ? RespawnHours("iHoursToRespawnCellCleared", 720.0f)
                                                              : RespawnHours("iHoursToRespawnCell", 240.0f);
        const float away = calendar->GetHoursPassed() - static_cast<float>(state.detachTime);
        return away > limit ? 0 : state.zoneLevel;
    }

    inline Level LevelFor(RE::TESObjectREFR* a_marker) {
        if (!a_marker) return {};
        static std::mutex    lock;
        static OwnerMap      owners;
        static std::uint32_t builtFor = UINT32_MAX;
        std::scoped_lock guard(lock);
        if (const auto open = mapOpenCount.load(); builtFor != open) {
            int dead = 0;
            owners = BuildMarkerOwners(dead);
            builtFor = open;
        }
        const auto* zone = Resolve(a_marker, owners).zone;
        if (!zone || zone->data.minLevel <= 0 || !ExpectsEnemies(zone->data.location)) return {};
        return { zone->data.minLevel, zone->data.maxLevel,
                 zone->data.flags.any(RE::ENCOUNTER_ZONE_DATA::Flag::kMatchPCBelowMinimumLevel), LockedLevel(zone) };
    }

    inline int Tier(const Level& a_level) {
        constexpr int kDeadlyGap = 10;
        const auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || a_level.min <= 0) return 0;
        if (!a_level.locked && a_level.matchesLowPlayer) return 0;
        const int gap = (a_level.locked ? a_level.locked : a_level.min) - static_cast<int>(player->GetLevel());
        return gap <= 0 ? 0 : gap <= kDeadlyGap ? 1 : 2;
    }

    inline RE::FormID IdOf(const RE::TESForm* a_form) { return a_form ? a_form->GetFormID() : 0; }

    inline void LogAll(RE::TESWorldSpace* a_mapWorld) {
        auto* data = RE::TESDataHandler::GetSingleton();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!a_mapWorld || !data || !player) return;

        int dead = 0;
        const auto owners = BuildMarkerOwners(dead);
        int markers = 0, editor = 0, reverse = 0, shown = 0, locked = 0;

        const auto scan = [&](RE::TESWorldSpace* a_world) {
            if (!a_world->persistentCell) return;
            a_world->persistentCell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
                auto* extra = a_ref ? a_ref->extraList.GetByType<RE::ExtraMapMarker>() : nullptr;
                if (!extra || !extra->mapData) return RE::BSContainer::ForEachResult::kContinue;
                const auto found = Resolve(a_ref, owners);
                ++markers;
                switch (found.source[0]) {
                case 'e': ++editor; break;
                case 'r': ++reverse; break;
                default: break;
                }

                const char* name = extra->mapData->locationName.GetFullName();
                const auto* zone = found.zone;
                if (zone && zone->gameData.zoneLevel) ++locked;
                const auto level = LevelFor(a_ref);
                const bool hasRow = level.min > 0;
                if (hasRow) ++shown;
                logger::info("[Danger] marker={:08X} '{}' type={} world={:08X} disabled={} editor={:08X} reverse={:08X} "
                             "win={} zone={:08X} min={} max={} flags={} locked={} detach={} shown={} lockedShown={}",
                             a_ref->GetFormID(), name ? name : "", static_cast<int>(extra->mapData->type.underlying()), a_world->GetFormID(),
                             a_ref->IsDisabled() ? 1 : 0, IdOf(found.editor), IdOf(found.reverse),
                             found.source, IdOf(zone), zone ? static_cast<int>(zone->data.minLevel) : 0,
                             zone ? static_cast<int>(zone->data.maxLevel) : 0, zone ? static_cast<int>(zone->data.flags.underlying()) : 0,
                             zone ? zone->gameData.zoneLevel : 0, zone ? zone->gameData.detachTime : 0, hasRow ? 1 : 0, level.locked);
                return RE::BSContainer::ForEachResult::kContinue;
            });
        };
        scan(a_mapWorld);
        for (auto* child : data->GetFormArray<RE::TESWorldSpace>()) {
            if (child && child->parentWorld == a_mapWorld) scan(child);
        }

        auto* calendar = RE::Calendar::GetSingleton();
        logger::info("[Danger] summary world={:08X} markers={} reached={} editor={} reverse={} shown={} "
                     "deadHandles={} player={} zones={} locked={} hours={:.0f}",
                     a_mapWorld->GetFormID(), markers, editor + reverse, editor, reverse, shown,
                     dead, player->GetLevel(), ZonesByLocation().size(), locked, calendar ? calendar->GetHoursPassed() : 0.0f);
    }

    inline std::atomic<bool> logPending{ false };

    inline void OnMapOpened() {
        ++mapOpenCount;
        logPending.store(true);
    }

    inline void LogOnFirstFrame(RE::TESWorldSpace* a_mapWorld) {
        if (!a_mapWorld || !logPending.exchange(false)) return;
        const RE::FormID world = a_mapWorld->GetFormID();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddUITask([world] { LogAll(RE::TESForm::LookupByID<RE::TESWorldSpace>(world)); });
        }
    }
}
