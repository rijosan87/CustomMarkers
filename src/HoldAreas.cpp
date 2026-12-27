#include "HoldAreas.h"
#include "HoldBorders.h"
#include "HoldBounty.h"
#include "NavPerf.h"
#include "Settings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <unordered_map>

namespace {
    struct MapPoint {
        float      x, y, z;
        RE::FormID hold;
    };

    constexpr float kWeightFloorSq = 1024.0f * 1024.0f;

    std::vector<MapPoint> CollectMarkers(RE::TESWorldSpace* a_world) {
        std::vector<MapPoint> out;
        auto* cell = a_world ? a_world->persistentCell : nullptr;
        if (!cell) return out;
        cell->ForEachReference([&out](RE::TESObjectREFR* a_ref) {
            auto* extra = a_ref ? a_ref->extraList.GetByType<RE::ExtraMapMarker>() : nullptr;
            if (extra && extra->mapData) {
                const auto p = a_ref->GetPosition();
                auto* hold = HoldBounty::ResolveHoldLocation(a_ref);
                out.push_back({ p.x, p.y, p.z, hold ? hold->GetFormID() : 0 });
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
        return out;
    }

    float Weight(float a_dx, float a_dy) { return 1.0f / (a_dx * a_dx + a_dy * a_dy + kWeightFloorSq); }

    void VoteCells(HoldAreas::HoldGrid& a_grid, const std::vector<MapPoint>& a_markers) {
        constexpr float reachSq = HoldAreas::kReachUnits * HoldAreas::kReachUnits;
        std::vector<std::pair<RE::FormID, float>> sums;
        for (int r = 0; r < a_grid.rows; ++r) {
            for (int c = 0; c < a_grid.cols; ++c) {
                const float cx = a_grid.originX + (c + 0.5f) * HoldAreas::kCellUnits;
                const float cy = a_grid.originY + (r + 0.5f) * HoldAreas::kCellUnits;
                sums.clear();
                for (const auto& m : a_markers) {
                    if (!m.hold) continue;
                    const float dx = m.x - cx, dy = m.y - cy;
                    if (dx * dx + dy * dy > reachSq) continue;
                    const float w = Weight(dx, dy);
                    auto it = std::ranges::find_if(sums, [&m](const auto& s) { return s.first == m.hold; });
                    if (it == sums.end()) sums.emplace_back(m.hold, w);
                    else it->second += w;
                }
                RE::FormID best = 0;
                float bestSum = 0.0f;
                for (const auto& [hold, sum] : sums) {
                    if (sum > bestSum) { bestSum = sum; best = hold; }
                }
                a_grid.owner[static_cast<std::size_t>(r) * a_grid.cols + c] = best;
            }
        }
    }

    void SmoothIslands(HoldAreas::HoldGrid& a_grid) {
        std::vector<RE::FormID> smoothed = a_grid.owner;
        std::vector<std::pair<RE::FormID, int>> counts;
        for (int r = 0; r < a_grid.rows; ++r) {
            for (int c = 0; c < a_grid.cols; ++c) {
                counts.clear();
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        const RE::FormID o = a_grid.OwnerAt(c + dc, r + dr);
                        if (!o) continue;
                        auto it = std::ranges::find_if(counts, [o](const auto& e) { return e.first == o; });
                        if (it == counts.end()) counts.emplace_back(o, 1);
                        else ++it->second;
                    }
                }
                for (const auto& [hold, n] : counts) {
                    if (n >= 5) {
                        smoothed[static_cast<std::size_t>(r) * a_grid.cols + c] = hold;
                        break;
                    }
                }
            }
        }
        a_grid.owner = std::move(smoothed);
    }

    void CountMarkerCells(HoldAreas::HoldGrid& a_grid, const std::vector<MapPoint>& a_markers) {
        a_grid.markerCells.assign(a_grid.owner.size(), 0);
        for (const auto& m : a_markers) {
            const int c = static_cast<int>(std::floor((m.x - a_grid.originX) / HoldAreas::kCellUnits));
            const int r = static_cast<int>(std::floor((m.y - a_grid.originY) / HoldAreas::kCellUnits));
            if (c < 0 || r < 0 || c >= a_grid.cols || r >= a_grid.rows) continue;
            auto& n = a_grid.markerCells[static_cast<std::size_t>(r) * a_grid.cols + c];
            if (n < 255) ++n;
        }
    }

    void MeasureCornerHeights(HoldAreas::HoldGrid& a_grid, const std::vector<MapPoint>& a_markers, float a_fallbackZ) {
        constexpr float reachSq = HoldAreas::kReachUnits * HoldAreas::kReachUnits;
        a_grid.vertexZ.assign(static_cast<std::size_t>(a_grid.cols + 1) * (a_grid.rows + 1), a_fallbackZ);
        for (int r = 0; r <= a_grid.rows; ++r) {
            for (int c = 0; c <= a_grid.cols; ++c) {
                const float vx = a_grid.originX + c * HoldAreas::kCellUnits;
                const float vy = a_grid.originY + r * HoldAreas::kCellUnits;
                float weightSum = 0.0f, zSum = 0.0f;
                for (const auto& m : a_markers) {
                    const float dx = m.x - vx, dy = m.y - vy;
                    if (dx * dx + dy * dy > reachSq) continue;
                    const float w = Weight(dx, dy);
                    weightSum += w;
                    zSum += w * m.z;
                }
                if (weightSum > 0.0f) a_grid.vertexZ[static_cast<std::size_t>(r) * (a_grid.cols + 1) + c] = zSum / weightSum;
            }
        }
    }

    HoldAreas::HoldGrid BuildGrid(RE::TESWorldSpace* a_world, std::size_t& a_markerCount) {
        HoldAreas::HoldGrid grid;
        const auto markers = CollectMarkers(a_world);
        a_markerCount = markers.size();

        float minX = FLT_MAX, minY = FLT_MAX, maxX = -FLT_MAX, maxY = -FLT_MAX;
        for (const auto& m : markers) {
            if (!m.hold) continue;
            minX = (std::min)(minX, m.x);
            minY = (std::min)(minY, m.y);
            maxX = (std::max)(maxX, m.x);
            maxY = (std::max)(maxY, m.y);
        }
        if (minX > maxX) return grid;

        grid.originX = std::floor((minX - HoldAreas::kReachUnits) / HoldAreas::kCellUnits) * HoldAreas::kCellUnits;
        grid.originY = std::floor((minY - HoldAreas::kReachUnits) / HoldAreas::kCellUnits) * HoldAreas::kCellUnits;
        grid.cols = static_cast<int>(std::ceil((maxX + HoldAreas::kReachUnits - grid.originX) / HoldAreas::kCellUnits));
        grid.rows = static_cast<int>(std::ceil((maxY + HoldAreas::kReachUnits - grid.originY) / HoldAreas::kCellUnits));
        grid.owner.assign(static_cast<std::size_t>(grid.cols) * grid.rows, 0);

        VoteCells(grid, markers);
        SmoothIslands(grid);
        CountMarkerCells(grid, markers);
        MeasureCornerHeights(grid, markers, a_world->defaultLandHeight);
        HoldBorders::Build(grid);

        std::vector<RE::FormID> holds;
        for (const RE::FormID o : grid.owner) {
            if (o && std::ranges::find(holds, o) == holds.end()) holds.push_back(o);
        }
        grid.holdCount = static_cast<int>(holds.size());
        return grid;
    }
}

const HoldAreas::HoldGrid* HoldAreas::GridFor(RE::TESWorldSpace* a_world) {
    if (!a_world) return nullptr;
    static std::unordered_map<RE::FormID, HoldGrid> s_grids;
    if (auto it = s_grids.find(a_world->GetFormID()); it != s_grids.end()) return &it->second;

    const auto started = std::chrono::steady_clock::now();
    std::size_t markerCount = 0;
    HoldGrid grid = BuildGrid(a_world, markerCount);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    NavPerf::AddPart("worldMap", "holdBuild", ms);

    if (Settings::GetSingleton()->holdAreaLog) {
        logger::info("[HoldAreas] world={:08X} cols={} rows={} markers={} holds={} ms={:.2f}", a_world->GetFormID(),
                     grid.cols, grid.rows, markerCount, grid.holdCount, ms);
        std::map<RE::FormID, int> cellsPerHold;
        for (const RE::FormID o : grid.owner) {
            if (o) ++cellsPerHold[o];
        }
        for (const auto& [hold, cells] : cellsPerHold) {
            auto* loc = RE::TESForm::LookupByID<RE::BGSLocation>(hold);
            const char* name = loc ? loc->GetFullName() : nullptr;
            logger::info("[HoldAreas]   hold {:08X} {} cells={}", hold, (name && *name) ? name : "?", cells);
        }
    }
    return &s_grids.emplace(a_world->GetFormID(), std::move(grid)).first->second;
}
