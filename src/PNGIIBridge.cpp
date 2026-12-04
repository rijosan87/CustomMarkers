#include "PCH.h"
#include "PNGIIBridge.h"
#include "PNGII_API.h"

#include <chrono>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <Windows.h>

namespace PNGIIBridge {
    namespace {
        constexpr std::uint32_t kTypeSlots = 62;
        constexpr std::uint16_t kDoorType = 61;
        constexpr std::uint16_t kLastLocationType = 59;

        const PNGII::API::InterfaceV2* g_api = nullptr;
        const PNGII::API::InterfaceV4* g_colorApi = nullptr;
        bool g_canRead = false;
        const PNGII::API::InterfaceV5* g_doorApi = nullptr;

        struct DoorEntry {
            DoorIcon icon;
            bool resolved = false;
        };
        std::mutex g_doorMutex;
        std::unordered_map<std::uint32_t, DoorEntry> g_doorIcons;
        std::uint32_t g_doorScope = 0;
        std::uint32_t g_doorColorGen = 0;
        std::uint32_t g_doorEpoch = 0;
        bool g_doorTaskPending = false;
        std::string g_paths[2][kTypeSlots];
        std::atomic_bool g_ready = false;
        std::atomic_bool g_fillPending = false;

        enum class Fill { kDone, kNotReady };

        void ToDataPath(const char* a_path, std::string& a_out) {
            a_out = std::string("Data\\") + a_path;
            std::ranges::replace(a_out, '/', '\\');
        }

        Fill Query(std::uint16_t a_type, bool a_local, bool a_door, std::string& a_out) {
            PNGII::API::MapMarkerQuery q{};
            q.structSize = sizeof(q);
            q.markerType = a_type;
            q.isLocal = a_local ? 1 : 0;
            q.isDoor = a_door ? 1 : 0;
            char buf[260] = {};
            std::uint32_t need = 0;
            const auto r = g_api->resolveMapMarkerIcon(&q, buf, sizeof(buf), &need);
            if (r == PNGII::API::Result::kNotReady) return Fill::kNotReady;
            if (r == PNGII::API::Result::kSuccess && buf[0]) ToDataPath(buf, a_out);
            return Fill::kDone;
        }

        void FillTask() {
            const auto t0 = std::chrono::steady_clock::now();
            int counts[2] = {};
            for (std::uint16_t type = 1; type <= kLastLocationType; ++type) {
                for (int local = 0; local < 2; ++local) {
                    if (Query(type, local != 0, false, g_paths[local][type]) == Fill::kNotReady) {
                        logger::warn("PNGII map icons: API not ready, using CMM art until the next load");
                        g_fillPending.store(false);
                        return;
                    }
                    if (!g_paths[local][type].empty()) ++counts[local];
                }
            }
            Query(kDoorType, true, true, g_paths[1][kDoorType]);
            g_paths[0][kDoorType] = g_paths[1][kDoorType];
            g_ready.store(true, std::memory_order_release);
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count();
            logger::info("PNGII map icons: {} world, {} local, door {}, {} us", counts[0], counts[1],
                g_paths[1][kDoorType].empty() ? "no" : "yes", us);
        }

        PNGII::API::MapMarkerQuery DoorQuery(std::uint32_t a_doorFormID) {
            PNGII::API::MapMarkerQuery q{};
            q.structSize = sizeof(q);
            q.formID = a_doorFormID;
            q.markerType = kDoorType;
            q.isLocal = 1;
            q.isDoor = 1;
            return q;
        }

        bool ResolveDoor(std::uint32_t a_doorFormID, DoorIcon& a_out) {
            const auto q = DoorQuery(a_doorFormID);
            char buf[260] = {};
            std::uint32_t need = 0;
            const auto r = g_doorApi->resolveMapMarkerIcon(&q, buf, sizeof(buf), &need);
            if (r == PNGII::API::Result::kNotReady) return false;
            if (r == PNGII::API::Result::kSuccess && buf[0]) ToDataPath(buf, a_out.path);
            std::uint32_t rgb = 0;
            if (g_doorApi->resolveMapMarkerColor(&q, &rgb) == PNGII::API::Result::kSuccess) a_out.rgb = rgb | kHasColor;
            return true;
        }

        void ResolveDoorTask() {
            std::vector<std::uint32_t> batch;
            std::uint32_t epoch = 0;
            {
                std::lock_guard lock(g_doorMutex);
                g_doorTaskPending = false;
                epoch = g_doorEpoch;
                for (const auto& [id, entry] : g_doorIcons) {
                    if (!entry.resolved) batch.push_back(id);
                }
            }
            std::vector<std::pair<std::uint32_t, DoorIcon>> results;
            std::vector<std::uint32_t> notReady;
            for (const auto id : batch) {
                DoorIcon icon;
                if (ResolveDoor(id, icon)) results.emplace_back(id, std::move(icon));
                else notReady.push_back(id);
            }
            std::lock_guard lock(g_doorMutex);
            if (epoch != g_doorEpoch) return;
            for (auto& [id, icon] : results) g_doorIcons[id] = DoorEntry{ std::move(icon), true };
            for (const auto id : notReady) g_doorIcons.erase(id);
        }

        void ClearDoorsLocked() {
            g_doorIcons.clear();
            ++g_doorEpoch;
        }
    }

    void Init() {
        HMODULE dll = GetModuleHandleA("PNGIconInjector.dll");
        auto request = dll ? reinterpret_cast<PNGII::API::RequestAPIFunction>(
            GetProcAddress(dll, PNGII::API::kExportName)) : nullptr;
        const auto* v4 = request ? static_cast<const PNGII::API::InterfaceV4*>(request(PNGII::API::kVersion4)) : nullptr;
        const auto v4Needed = offsetof(PNGII::API::InterfaceV4, getColorGeneration) +
                              sizeof(PNGII::API::GetColorGenerationFunction);
        if (v4 && v4->version == PNGII::API::kVersion4 && v4->structSize >= v4Needed && v4->resolveMapMarkerColor &&
            v4->getColorGeneration) {
            g_colorApi = v4;
        }
        auto* api = g_colorApi ? reinterpret_cast<const PNGII::API::InterfaceV2*>(g_colorApi)
                    : request  ? static_cast<const PNGII::API::InterfaceV2*>(request(PNGII::API::kVersion2))
                               : nullptr;
        const auto needed = offsetof(PNGII::API::InterfaceV2, resolveMapMarkerIcon) +
                            sizeof(PNGII::API::ResolveMapMarkerIconFunction);
        if (api && api->version >= PNGII::API::kVersion2 && api->structSize >= needed && api->resolveMapMarkerIcon) {
            g_api = api;
            const auto readNeeded = offsetof(PNGII::API::InterfaceV2, readIconFile) +
                                    sizeof(PNGII::API::ReadIconFileFunction);
            g_canRead = api->structSize >= readNeeded && api->readIconFile;
        }
        const auto* v5 = request && g_colorApi ? static_cast<const PNGII::API::InterfaceV5*>(request(PNGII::API::kVersion5)) : nullptr;
        if (v5 && v5->version == PNGII::API::kVersion5 && v5->structSize >= v4Needed && v5->resolveMapMarkerIcon &&
            v5->resolveMapMarkerColor) {
            g_doorApi = v5;
        }
        logger::info("PNGII map icons: {}, BSA reads {}, colors {}, door destinations {}",
            g_api ? "API found" : "not available, using CMM art", g_canRead ? "yes" : "no", g_colorApi ? "yes" : "no",
            g_doorApi ? "yes" : "no");
    }

    void RequestFill() {
        auto* tasks = SKSE::GetTaskInterface();
        if (!g_api || !tasks || g_ready.load(std::memory_order_acquire) || g_fillPending.exchange(true)) return;
        tasks->AddUITask([]() { FillTask(); });
    }

    bool IsReady() {
        return g_ready.load(std::memory_order_acquire);
    }

    const std::string* MapIconPath(std::uint32_t a_iconType, bool a_local) {
        if (a_iconType >= kTypeSlots || !g_ready.load(std::memory_order_acquire)) return nullptr;
        const auto& path = g_paths[a_local ? 1 : 0][a_iconType];
        return path.empty() ? nullptr : &path;
    }

    bool CanReadFiles() {
        return g_canRead;
    }

    bool ReadPackFile(const std::string& a_dataPath, std::string& a_out) {
        a_out.clear();
        if (!g_canRead) return false;
        constexpr std::string_view kPrefix = "Data\\";
        const std::string path = a_dataPath.starts_with(kPrefix) ? a_dataPath.substr(kPrefix.size()) : a_dataPath;
        std::uint32_t need = 0;
        auto r = g_api->readIconFile(path.c_str(), nullptr, 0, &need);
        if (r == PNGII::API::Result::kBufferTooSmall && need > 0) {
            a_out.resize(need);
            r = g_api->readIconFile(path.c_str(), a_out.data(), need, &need);
        }
        if (r == PNGII::API::Result::kSuccess) {
            a_out.resize(need);
            return true;
        }
        a_out.clear();
        if (r != PNGII::API::Result::kNoMatch) {
            logger::warn("PNGII map icons: read failed for '{}', result {}", path, static_cast<std::uint32_t>(r));
        }
        return false;
    }

    bool ResolveRefIcon(std::uint32_t a_formID, std::uint32_t a_locationID, std::uint16_t a_type,
                        bool a_undiscovered, std::string& a_out) {
        a_out.clear();
        if (!g_api) return true;
        PNGII::API::MapMarkerQuery q{};
        q.structSize = sizeof(q);
        q.formID = a_formID;
        q.locationFormID = a_locationID;
        q.markerType = a_type;
        q.undiscovered = a_undiscovered ? 1 : 0;
        char buf[260] = {};
        std::uint32_t need = 0;
        const auto r = g_api->resolveMapMarkerIcon(&q, buf, sizeof(buf), &need);
        if (r == PNGII::API::Result::kNotReady) return false;
        if (r == PNGII::API::Result::kSuccess && buf[0]) ToDataPath(buf, a_out);
        return true;
    }

    std::uint32_t ColorGeneration() {
        std::uint32_t gen = 0;
        if (g_colorApi) g_colorApi->getColorGeneration(&gen);
        return gen;
}

    bool ResolveRefColor(std::uint32_t a_formID, std::uint32_t a_locationID, std::uint16_t a_type,
                         bool a_undiscovered, std::uint32_t& a_rgb) {
        a_rgb = 0;
        if (!g_colorApi) return true;
        PNGII::API::MapMarkerQuery q{};
        q.structSize = sizeof(q);
        q.formID = a_formID;
        q.locationFormID = a_locationID;
        q.markerType = a_type;
        q.undiscovered = a_undiscovered ? 1 : 0;
        std::uint32_t rgb = 0;
        const auto r = g_colorApi->resolveMapMarkerColor(&q, &rgb);
        if (r == PNGII::API::Result::kNotReady) return false;
        if (r == PNGII::API::Result::kSuccess) a_rgb = rgb | kHasColor;
        return true;
    }

    bool HasDoorDestinations() {
        return g_doorApi != nullptr;
}

    bool DoorDestinationIcon(std::uint32_t a_doorFormID, std::uint32_t a_scope, DoorIcon& a_out) {
        if (!g_doorApi) return false;
        auto* tasks = SKSE::GetTaskInterface();
        const auto gen = ColorGeneration();
        std::lock_guard lock(g_doorMutex);
        if (a_scope != g_doorScope || gen != g_doorColorGen) {
            ClearDoorsLocked();
            g_doorScope = a_scope;
            g_doorColorGen = gen;
        }
        if (const auto it = g_doorIcons.find(a_doorFormID); it != g_doorIcons.end()) {
            if (!it->second.resolved || it->second.icon.path.empty()) return false;
            a_out = it->second.icon;
            return true;
        }
        g_doorIcons.emplace(a_doorFormID, DoorEntry{});
        if (tasks && !g_doorTaskPending) {
            g_doorTaskPending = true;
            tasks->AddUITask([]() { ResolveDoorTask(); });
        }
        return false;
    }

    void ClearDoorCache() {
        std::lock_guard lock(g_doorMutex);
        ClearDoorsLocked();
    }
}