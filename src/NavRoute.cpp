
#include "RimMarkerSource.h"
#include "NavRoute.h"
#include "CompassHook.h"
#include "MarkerManager.h"
#include "MenuUtils.h"
#include "Settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {
    using Clock = std::chrono::steady_clock;
    using TriFlag = RE::BSNavmeshTriangle::TriangleFlag;
    using LinkType = RE::EDGE_EXTRA_INFO_TYPE;

    constexpr std::int32_t kNoTriangle = -1;
    constexpr std::uint16_t kNoNeighbour = 0xFFFF;
    constexpr float kMaxFloorGap = 256.0f;
    constexpr float kReplanDistance = 64.0f;
    constexpr auto kCheckInterval = std::chrono::milliseconds(250);
    constexpr auto kResnapshotInterval = std::chrono::seconds(2);

    struct Tri {
        std::uint32_t v[3]{};
        std::int32_t  n[3]{ kNoTriangle, kNoTriangle, kNoTriangle };
        RE::NiPoint3  centroid{};
        RE::FormID    meshID = 0;
        bool          usable = false;
        bool          water = false;
    };

    constexpr std::uint16_t kWaterTriangle = 1 << 9;
    constexpr float kSwimCost = 3.0f;

    struct SkippedLink {
        std::int32_t tri;
        RE::FormID   otherMeshID;
        bool         ledge;
    };

    struct Graph {
        RE::FormID                spaceID = 0;
        std::uint64_t             signature = 0;
        std::vector<RE::NiPoint3> verts;
        std::vector<Tri>          tris;
        std::vector<SkippedLink>  skipped;
    };

    std::mutex                   g_mutex;
    std::shared_ptr<const Graph> g_graph;
    std::uint64_t                g_graphVersion = 0;
    NavRoute::Route              g_route;
    std::atomic_bool             g_snapshotQueued{ false };
    std::atomic_bool             g_searchRunning{ false };
    std::atomic_bool             g_hazardTaskQueued{ false };
    std::atomic_bool             g_hazardsLost{ false };
    std::atomic_int              g_lastCutoffGoal{ -1 };
    std::atomic<RE::FormID>      g_lastExitMesh{ 0 };

    struct MeshNode {
        RE::NiPoint3            at;
        float                   weight = 1.0f;
        std::vector<RE::FormID> next;
    };
    using WorldMap = std::unordered_map<RE::FormID, MeshNode>;
    std::shared_ptr<const WorldMap> g_world;

    struct Place {
        std::string  name;
        RE::NiPoint3 at;
    };
    struct Places {
        RE::FormID         worldID = 0;
        std::vector<Place> list;
    };
    std::shared_ptr<const Places> g_places;

    struct Gate {
        RE::NiPoint3 at;
        RE::FormID   leadsTo = 0;
        bool         locked = false;
        RE::NiPoint3 exterior{};
    };

    struct Exit {
        bool         valid = false;
        RE::NiPoint3 at{};
        RE::FormID   worldID = 0;
    };
    struct Gates {
        RE::FormID        worldID = 0;
        Clock::time_point copiedAt{};
        std::vector<Gate> list;
    };
    std::shared_ptr<const Gates> g_gates;

    struct Destination {
        RE::NiPoint3 position{};
        RE::FormID   worldID = 0;
        RE::FormID   cellID = 0;
    };

    struct ExitDoor {
        RE::FormID        cellID = 0;
        Destination       dest{};
        Clock::time_point foundAt{};
        bool              found = false;
        RE::NiPoint3      door{};
        RE::FormID        doorID = 0;
        int               hops = 0;
        bool              locked = false;
        Exit              outside{};
    };
    std::shared_ptr<const ExitDoor> g_exit;
    std::atomic_bool                g_exitQueued{ false };

    bool              s_haveRequest = false;
    RE::NiPoint3      s_lastFrom{};
    RE::NiPoint3      s_lastTo{};
    RE::NiPoint3      s_lastAim{};
    RE::NiPoint3      s_lastOutside{};
    std::uint64_t     s_lastGraphVersion = 0;
    Clock::time_point s_nextCheck{};
    Clock::time_point s_nextResnapshot{};
    RE::FormID        s_lastSpaceID = 0;
    bool              s_cleared = true;
    bool              s_hazardsShown = false;
    RE::NiPoint3      s_hazardFrom{};
    RE::NiPoint3      s_hazardTo{};
    Clock::time_point s_hazardPlacedAt{};

    float DistXY(const RE::NiPoint3& a, const RE::NiPoint3& b) {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    bool SameXY(const RE::NiPoint3& a, const RE::NiPoint3& b) {
        return DistXY(a, b) < 0.01f;
    }

    std::uint64_t CellSignature(const std::vector<RE::TESObjectCELL*>& a_cells) {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](std::uint64_t a_value) { hash = (hash ^ a_value) * 1099511628211ull; };
        for (auto* cell : a_cells) {
            mix(cell->GetFormID());
            auto* meshArray = cell->GetRuntimeData().navMeshes;
            mix(reinterpret_cast<std::uintptr_t>(meshArray));
            mix(meshArray ? meshArray->navMeshes.size() : 0);
        }
        return hash;
    }

    std::shared_ptr<Graph> BuildGraph(const std::vector<RE::TESObjectCELL*>& a_cells, RE::FormID a_spaceID,
                                      std::uint64_t a_signature, bool a_log) {
        const auto started = Clock::now();
        auto graph = std::make_shared<Graph>();
        graph->spaceID = a_spaceID;
        graph->signature = a_signature;

        struct Base {
            std::uint32_t firstTri = 0;
            std::uint32_t triCount = 0;
        };
        std::unordered_map<RE::FormID, Base> bases;
        std::vector<RE::NavMesh*> meshes;
        std::uint32_t triTotal = 0;
        for (auto* cell : a_cells) {
            auto* meshArray = cell->GetRuntimeData().navMeshes;
            if (!meshArray) continue;
            for (auto& ptr : meshArray->navMeshes) {
                auto* mesh = ptr.get();
                if (!mesh || bases.contains(mesh->GetFormID())) continue;
                bases[mesh->GetFormID()] = { triTotal, mesh->triangles.size() };
                triTotal += mesh->triangles.size();
                meshes.push_back(mesh);
            }
        }
        graph->tris.reserve(triTotal);

        int linkTypes[5]{};
        int unresolved = 0;
        int waterCount = 0;
        struct BackLink {
            std::int32_t tri;
            int          edge;
            std::int32_t from;
        };
        std::vector<BackLink> backLinks;

        for (auto* mesh : meshes) {
            const auto vertBase = static_cast<std::uint32_t>(graph->verts.size());
            const auto vertCount = mesh->vertices.size();
            for (const auto& v : mesh->vertices) graph->verts.push_back(v.location);
            const auto triBase = bases[mesh->GetFormID()].firstTri;
            const auto triCount = mesh->triangles.size();
            const auto& extras = mesh->extraEdgeInfo;

            for (const auto& t : mesh->triangles) {
                Tri tri;
                tri.meshID = mesh->GetFormID();
                tri.usable = !t.triangleFlags.all(TriFlag::kDeleted);
                tri.water = (static_cast<std::uint16_t>(t.triangleFlags.underlying()) & kWaterTriangle) != 0;
                waterCount += tri.water ? 1 : 0;
                for (int k = 0; k < 3; ++k) {
                    tri.usable = tri.usable && t.vertices[k] < vertCount;
                    tri.v[k] = vertBase + (t.vertices[k] < vertCount ? t.vertices[k] : 0);
                }
                const auto self = static_cast<std::int32_t>(graph->tris.size());
                for (int k = 0; tri.usable && k < 3; ++k) {
                    const auto across = t.triangles[k];
                    if (t.triangleFlags.all(static_cast<TriFlag>(1 << k))) {
                        const auto type = across < extras.size() ? extras[across].type.get() : LinkType::kInvalid;
                        ++linkTypes[std::clamp(static_cast<int>(type), -1, 3) + 1];
                        if (type == LinkType::kLedgeUp || type == LinkType::kLedgeDown) {
                            graph->skipped.push_back({ self, 0, true });
                            continue;
                        }
                        if (type != LinkType::kPortal && type != LinkType::kEnableDisablePortal) continue;
                        const auto& portal = extras[across].portal;
                        const auto other = bases.find(portal.otherMeshID);
                        if (other == bases.end() || portal.triangle >= other->second.triCount) {
                            ++unresolved;
                            graph->skipped.push_back({ self, portal.otherMeshID, false });
                            continue;
                        }
                        tri.n[k] = static_cast<std::int32_t>(other->second.firstTri + portal.triangle);
                        if (portal.edgeIndex >= 0 && portal.edgeIndex < 3) {
                            backLinks.push_back({ tri.n[k], portal.edgeIndex, self });
                        }
                    } else if (across != kNoNeighbour && across < triCount) {
                        tri.n[k] = static_cast<std::int32_t>(triBase + across);
                    }
                }
                graph->tris.push_back(tri);
            }
        }

        int backAdded = 0;
        for (const auto& link : backLinks) {
            auto& farEdge = graph->tris[link.tri].n[link.edge];
            if (farEdge == kNoTriangle) {
                farEdge = link.from;
                ++backAdded;
            }
        }
        for (auto& tri : graph->tris) {
            if (!tri.usable) continue;
            const auto& a = graph->verts[tri.v[0]];
            const auto& b = graph->verts[tri.v[1]];
            const auto& c = graph->verts[tri.v[2]];
            tri.centroid = RE::NiPoint3((a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f);
        }

        if (a_log) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            logger::info("[NavRoute] snapshot space={:08X} cells={} meshes={} verts={} tris={} water={} links invalid={} "
                         "portal={} ledgeUp={} ledgeDown={} switchable={} unresolved={} backAdded={} ms={:.2f}",
                         graph->spaceID, a_cells.size(), meshes.size(), graph->verts.size(), graph->tris.size(), waterCount,
                         linkTypes[0], linkTypes[1], linkTypes[2], linkTypes[3], linkTypes[4], unresolved, backAdded, ms);
        }
        return graph;
    }

    std::int32_t LocateTriangle(const Graph& a_graph, const RE::NiPoint3& a_point, bool& a_snapped) {
        std::int32_t best = kNoTriangle;
        float bestGap = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < a_graph.tris.size(); ++i) {
            const auto& tri = a_graph.tris[i];
            if (!tri.usable) continue;
            const auto& a = a_graph.verts[tri.v[0]];
            const auto& b = a_graph.verts[tri.v[1]];
            const auto& c = a_graph.verts[tri.v[2]];
            const float det = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
            if (std::fabs(det) < 1e-6f) continue;
            const float wa = ((b.y - c.y) * (a_point.x - c.x) + (c.x - b.x) * (a_point.y - c.y)) / det;
            const float wb = ((c.y - a.y) * (a_point.x - c.x) + (a.x - c.x) * (a_point.y - c.y)) / det;
            const float wc = 1.0f - wa - wb;
            constexpr float kEdgeSlack = -0.001f;
            if (wa < kEdgeSlack || wb < kEdgeSlack || wc < kEdgeSlack) continue;
            const float gap = std::fabs(a_point.z - (wa * a.z + wb * b.z + wc * c.z));
            if (gap < bestGap) {
                bestGap = gap;
                best = static_cast<std::int32_t>(i);
            }
        }
        if (best != kNoTriangle && bestGap <= kMaxFloorGap) return best;

        a_snapped = true;
        float bestDist = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < a_graph.tris.size(); ++i) {
            const auto& tri = a_graph.tris[i];
            if (!tri.usable) continue;
            const float d = tri.centroid.GetDistance(a_point);
            if (d < bestDist) {
                bestDist = d;
                best = static_cast<std::int32_t>(i);
            }
        }
        return best;
    }

    struct Arrival {
        float radius = 0.0f;
        float rise = 0.0f;
    };

    std::vector<std::int32_t> FindTriangles(const Graph& a_graph, std::int32_t a_start, std::int32_t a_goal,
                                            const RE::NiPoint3& a_goalPos, int& a_expanded, bool& a_partial,
                                            Arrival a_arrival = {}) {
        const auto estimate = [&](std::int32_t a_tri) {
            return std::max(0.0f, a_graph.tris[a_tri].centroid.GetDistance(a_goalPos) - a_arrival.radius);
        };
        const auto arrived = [&](std::int32_t a_tri) {
            if (a_tri == a_goal) return true;
            if (a_arrival.radius <= 0.0f) return false;
            const auto& at = a_graph.tris[a_tri].centroid;
            return DistXY(at, a_goalPos) <= a_arrival.radius &&
                   std::fabs(at.z - a_graph.tris[a_goal].centroid.z) <= a_arrival.rise;
        };
        const auto count = a_graph.tris.size();
        const bool avoidSwimming = Settings::GetSingleton()->navRouteAvoidSwimming;
        std::vector<float> cost(count, std::numeric_limits<float>::max());
        std::vector<std::int32_t> parent(count, kNoTriangle);
        std::vector<char> closed(count, 0);
        using Entry = std::pair<float, std::int32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;

        cost[a_start] = 0.0f;
        open.push({ estimate(a_start), a_start });
        bool reached = false;
        std::int32_t end = a_goal;
        std::int32_t closest = a_start;
        float closestDist = a_graph.tris[a_start].centroid.GetDistance(a_goalPos);
        while (!open.empty()) {
            const auto current = open.top().second;
            open.pop();
            if (closed[current]) continue;
            closed[current] = 1;
            ++a_expanded;
            if (const float d = a_graph.tris[current].centroid.GetDistance(a_goalPos); d < closestDist) {
                closestDist = d;
                closest = current;
            }
            if (arrived(current)) {
                reached = true;
                end = current;
                break;
            }
            const auto& tri = a_graph.tris[current];
            for (int k = 0; k < 3; ++k) {
                const auto next = tri.n[k];
                if (next == kNoTriangle || closed[next] || !a_graph.tris[next].usable) continue;
                const bool swim = avoidSwimming && a_graph.tris[next].water;
                const float step = cost[current] + tri.centroid.GetDistance(a_graph.tris[next].centroid) * (swim ? kSwimCost : 1.0f);
                if (step < cost[next]) {
                    cost[next] = step;
                    parent[next] = current;
                    open.push({ step + estimate(next), next });
                }
            }
        }
        if (!reached) {
            if (closest == a_start) return {};
            a_partial = true;
            end = closest;
        }

        std::vector<std::int32_t> chain;
        for (auto t = end; t != kNoTriangle; t = parent[t]) chain.push_back(t);
        std::ranges::reverse(chain);
        return chain;
    }

    bool PortalBetween(const Graph& a_graph, std::int32_t a_from, std::int32_t a_to, RE::NiPoint3& a_left, RE::NiPoint3& a_right) {
        const auto& from = a_graph.tris[a_from];
        const auto& to = a_graph.tris[a_to];
        RE::NiPoint3 p0, p1;
        bool found = false;
        for (int k = 0; k < 3 && !found; ++k) {
            if (from.n[k] == a_to) {
                p0 = a_graph.verts[from.v[k]];
                p1 = a_graph.verts[from.v[(k + 1) % 3]];
                found = true;
            }
        }
        for (int k = 0; k < 3 && !found; ++k) {
            if (to.n[k] == a_from) {
                p0 = a_graph.verts[to.v[k]];
                p1 = a_graph.verts[to.v[(k + 1) % 3]];
                found = true;
            }
        }
        if (!found) return false;

        const float dx = to.centroid.x - from.centroid.x;
        const float dy = to.centroid.y - from.centroid.y;
        const float midX = (p0.x + p1.x) * 0.5f;
        const float midY = (p0.y + p1.y) * 0.5f;
        const bool p0IsLeft = dx * (p0.y - midY) - dy * (p0.x - midX) > 0.0f;
        a_left = p0IsLeft ? p0 : p1;
        a_right = p0IsLeft ? p1 : p0;
        return true;
    }

    float TriArea2(const RE::NiPoint3& a, const RE::NiPoint3& b, const RE::NiPoint3& c) {
        const float ax = b.x - a.x;
        const float ay = b.y - a.y;
        const float bx = c.x - a.x;
        const float by = c.y - a.y;
        return bx * ay - ax * by;
    }

    std::vector<RE::NiPoint3> PullTight(const std::vector<RE::NiPoint3>& a_lefts, const std::vector<RE::NiPoint3>& a_rights) {
        std::vector<RE::NiPoint3> path;
        const auto count = a_lefts.size();
        RE::NiPoint3 apex = a_lefts[0];
        RE::NiPoint3 left = a_lefts[0];
        RE::NiPoint3 right = a_rights[0];
        std::size_t apexIndex = 0, leftIndex = 0, rightIndex = 0;
        path.push_back(apex);

        for (std::size_t i = 1; i < count; ++i) {
            const auto& l = a_lefts[i];
            const auto& r = a_rights[i];

            if (TriArea2(apex, right, r) <= 0.0f) {
                if (SameXY(apex, right) || TriArea2(apex, left, r) > 0.0f) {
                    right = r;
                    rightIndex = i;
                } else {
                    path.push_back(left);
                    apex = left;
                    apexIndex = leftIndex;
                    right = left;
                    rightIndex = leftIndex;
                    i = apexIndex;
                    continue;
                }
            }

            if (TriArea2(apex, left, l) >= 0.0f) {
                if (SameXY(apex, left) || TriArea2(apex, right, l) < 0.0f) {
                    left = l;
                    leftIndex = i;
                } else {
                    path.push_back(right);
                    apex = right;
                    apexIndex = rightIndex;
                    left = right;
                    leftIndex = rightIndex;
                    i = apexIndex;
                    continue;
                }
            }
        }
        if (!SameXY(path.back(), a_lefts[count - 1])) path.push_back(a_lefts[count - 1]);
        return path;
    }

    std::vector<char> ConnectedPatch(const Graph& a_graph, std::int32_t a_from) {
        std::vector<char> inPatch(a_graph.tris.size(), 0);
        std::vector<std::int32_t> stack{ a_from };
        inPatch[a_from] = 1;
        while (!stack.empty()) {
            const auto current = stack.back();
            stack.pop_back();
            for (const auto next : a_graph.tris[current].n) {
                if (next == kNoTriangle || inPatch[next] || !a_graph.tris[next].usable) continue;
                inPatch[next] = 1;
                stack.push_back(next);
            }
        }
        return inPatch;
    }

    void LogCutoff(const Graph& a_graph, std::int32_t a_start, std::int32_t a_goal, std::int32_t a_reached,
                   const RE::NiPoint3& a_to) {
        if (g_lastCutoffGoal.exchange(a_goal) == a_goal) return;
        const auto startPatch = ConnectedPatch(a_graph, a_start);
        const auto goalPatch = ConnectedPatch(a_graph, a_goal);
        const auto startSize = std::ranges::count(startPatch, 1);
        const auto goalSize = std::ranges::count(goalPatch, 1);

        const auto& goalTri = a_graph.tris[a_goal];
        const auto& reached = a_graph.tris[a_reached];
        logger::info("[NavRoute] cutoff goalTri={} goalMesh={:08X} goalZ={:.0f} targetZ={:.0f} goalPatch={} startPatch={} "
                     "reached=({:.0f},{:.0f},{:.0f}) reachedMesh={:08X} reachedToTarget={:.0f} target=({:.0f},{:.0f},{:.0f})",
                     a_goal, goalTri.meshID, goalTri.centroid.z, a_to.z, goalSize, startSize, reached.centroid.x,
                     reached.centroid.y, reached.centroid.z, reached.meshID, reached.centroid.GetDistance(a_to), a_to.x,
                     a_to.y, a_to.z);

        const auto logSkipped = [&a_graph](const char* a_name, const std::vector<char>& a_patch) {
            int ledges = 0, portals = 0;
            std::vector<RE::FormID> missing;
            for (const auto& link : a_graph.skipped) {
                if (!a_patch[link.tri]) continue;
                if (link.ledge) {
                    ++ledges;
                    continue;
                }
                ++portals;
                if (missing.size() < 12 && std::ranges::find(missing, link.otherMeshID) == missing.end()) {
                    missing.push_back(link.otherMeshID);
                }
            }
            std::string ids;
            for (const auto id : missing) ids += fmt::format("{:08X} ", id);
            logger::info("[NavRoute] cutoff {}Patch ledges={} unresolvedPortals={} missingMeshes={}", a_name, ledges,
                         portals, ids);
        };
        logSkipped("goal", goalPatch);
        logSkipped("start", startPatch);
    }

    std::vector<RE::FormID> FindMeshes(const WorldMap& a_world, RE::FormID a_startMesh, RE::FormID a_goalMesh,
                                       const RE::NiPoint3& a_to, int& a_expanded, bool& a_reachedGoal) {
        const auto startIt = a_world.find(a_startMesh);
        if (startIt == a_world.end()) return {};
        std::unordered_map<RE::FormID, float> cost{ { a_startMesh, 0.0f } };
        std::unordered_map<RE::FormID, RE::FormID> parent;
        std::unordered_set<RE::FormID> closed;
        using Entry = std::pair<float, RE::FormID>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
        open.push({ startIt->second.at.GetDistance(a_to), a_startMesh });
        RE::FormID closest = a_startMesh;
        float closestDist = startIt->second.at.GetDistance(a_to);
        while (!open.empty()) {
            const auto current = open.top().second;
            open.pop();
            if (!closed.insert(current).second) continue;
            ++a_expanded;
            const auto& node = a_world.at(current);
            if (const float d = node.at.GetDistance(a_to); d < closestDist) {
                closestDist = d;
                closest = current;
            }
            if (current == a_goalMesh) {
                a_reachedGoal = true;
                closest = current;
                break;
            }
            for (const auto nextID : node.next) {
                const auto nextIt = a_world.find(nextID);
                if (nextIt == a_world.end() || closed.contains(nextID)) continue;
                const float step = cost[current] + node.at.GetDistance(nextIt->second.at) * node.weight;
                if (const auto known = cost.find(nextID); known != cost.end() && known->second <= step) continue;
                cost[nextID] = step;
                parent[nextID] = current;
                open.push({ step + nextIt->second.at.GetDistance(a_to), nextID });
            }
        }
        std::vector<RE::FormID> chain;
        for (auto id = closest;; id = parent.at(id)) {
            chain.push_back(id);
            if (id == a_startMesh) break;
        }
        std::ranges::reverse(chain);
        return chain;
    }

    std::string PlacesAlong(const std::vector<RE::NiPoint3>& a_points);

    struct Detour {
        std::int32_t              exitTri = kNoTriangle;
        std::vector<RE::NiPoint3> beyond;
    };

    Detour PlanBeyondLoaded(const Graph& a_graph, const WorldMap& a_world, std::int32_t a_start, RE::FormID a_goalMesh,
                            const RE::NiPoint3& a_to, bool a_log) {
        const auto started = Clock::now();
        Detour detour;
        const auto patch = ConnectedPatch(a_graph, a_start);
        std::unordered_set<RE::FormID> patchMeshes;
        for (std::size_t i = 0; i < patch.size(); ++i) {
            if (patch[i]) patchMeshes.insert(a_graph.tris[i].meshID);
        }

        int expanded = 0;
        bool reachedGoal = false;
        const auto meshes = FindMeshes(a_world, a_graph.tris[a_start].meshID, a_goalMesh, a_to, expanded, reachedGoal);
        std::size_t leave = 0;
        while (leave < meshes.size() && patchMeshes.contains(meshes[leave])) ++leave;

        RE::FormID exitMesh = 0, nextMesh = 0;
        if (leave > 0 && leave < meshes.size()) {
            exitMesh = meshes[leave - 1];
            nextMesh = meshes[leave];
            const auto& toward = a_world.at(nextMesh).at;
            float best = std::numeric_limits<float>::max();
            for (std::size_t i = 0; i < patch.size(); ++i) {
                if (!patch[i] || a_graph.tris[i].meshID != exitMesh) continue;
                if (const float d = a_graph.tris[i].centroid.GetDistance(toward); d < best) {
                    best = d;
                    detour.exitTri = static_cast<std::int32_t>(i);
                }
            }
            if (detour.exitTri != kNoTriangle) {
                for (std::size_t i = leave; i < meshes.size(); ++i) detour.beyond.push_back(a_world.at(meshes[i]).at);
                detour.beyond.push_back(a_to);
            }
        }

        if (a_log && g_lastExitMesh.exchange(exitMesh) != exitMesh) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            logger::info("[NavRoute] world chain meshes={} expanded={} reachedGoal={} goalMesh={:08X} leaveAt={} exit={:08X} "
                         "next={:08X} exitTri={} beyond={} ms={:.2f}",
                         meshes.size(), expanded, reachedGoal, a_goalMesh, leave, exitMesh, nextMesh, detour.exitTri,
                         detour.beyond.size(), ms);
            std::vector<RE::NiPoint3> along;
            for (const auto id : meshes) along.push_back(a_world.at(id).at);
            logger::info("[NavRoute] world chain passes {}", PlacesAlong(along));
        }
        return detour;
    }

    std::vector<RE::NiPoint3> PlanOutside(const WorldMap& a_world, const RE::NiPoint3& a_door, const RE::NiPoint3& a_to,
                                          bool a_log) {
        const auto started = Clock::now();
        struct Cache {
            RE::NiPoint3              door{}, to{};
            RE::FormID                startMesh = 0;
            std::vector<RE::NiPoint3> points;
            bool                      valid = false;
        };
        static std::mutex cacheLock;
        static Cache cache;
        {
            std::scoped_lock lock(cacheLock);
            if (cache.valid && SameXY(cache.door, a_door) && SameXY(cache.to, a_to)) return cache.points;
        }
        RE::FormID knownStart = 0;
        {
            std::scoped_lock lock(cacheLock);
            if (SameXY(cache.door, a_door)) knownStart = cache.startMesh;
        }

        constexpr float kStartSnap = 4096.0f;
        constexpr std::size_t kMaxStarts = 32;
        std::vector<std::pair<float, RE::FormID>> starts;
        if (knownStart && a_world.contains(knownStart)) {
            starts.emplace_back(DistXY(a_world.at(knownStart).at, a_door), knownStart);
        }
        std::vector<std::pair<float, RE::FormID>> nearby;
        for (const auto& [id, node] : a_world) {
            if (id == knownStart) continue;
            if (const float d = DistXY(node.at, a_door); d <= kStartSnap) nearby.emplace_back(d, id);
        }
        std::ranges::sort(nearby);
        if (nearby.size() > kMaxStarts) nearby.resize(kMaxStarts);
        starts.insert(starts.end(), nearby.begin(), nearby.end());
        constexpr float kGoodEnough = 4096.0f;

        std::vector<RE::FormID> best;
        float bestEnd = std::numeric_limits<float>::max();
        int expanded = 0;
        for (const auto& [d, id] : starts) {
            bool unusedReached = false;
            int tryExpanded = 0;
            auto meshes = FindMeshes(a_world, id, 0, a_to, tryExpanded, unusedReached);
            expanded += tryExpanded;
            if (meshes.empty()) continue;
            const float end = DistXY(a_world.at(meshes.back()).at, a_to);
            if (a_log) {
                logger::info("[NavRoute] outside try mesh={:08X} dist={:.0f} meshes={} expanded={} endGap={:.0f}", id, d,
                             meshes.size(), tryExpanded, end);
            }
            if (end < bestEnd) {
                bestEnd = end;
                best = std::move(meshes);
            }
            if (bestEnd <= kGoodEnough) break;
        }

        std::vector<RE::NiPoint3> points;
        if (!best.empty()) {
            points.push_back(a_door);
            for (const auto id : best) points.push_back(a_world.at(id).at);
            points.push_back(a_to);
        }
        if (a_log) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            logger::info("[NavRoute] outside starts={} knownStart={} start={:08X} meshes={} endGap={:.0f} expanded={} ms={:.2f}",
                         starts.size(), knownStart != 0, best.empty() ? 0 : best.front(), best.size(),
                         best.empty() ? -1.0f : bestEnd, expanded, ms);
        }
        {
            std::scoped_lock lock(cacheLock);
            cache = { a_door, a_to, best.empty() ? 0 : best.front(), points, true };
        }
        return points;
    }

    std::vector<RE::NiPoint3> PathThrough(const Graph& a_graph, const std::vector<std::int32_t>& a_chain, const RE::NiPoint3& a_first,
                                          const RE::NiPoint3& a_last, int& a_missingPortals) {
        std::vector<RE::NiPoint3> lefts{ a_first }, rights{ a_first };
        for (std::size_t i = 1; i < a_chain.size(); ++i) {
            RE::NiPoint3 l, r;
            if (PortalBetween(a_graph, a_chain[i - 1], a_chain[i], l, r)) {
                lefts.push_back(l);
                rights.push_back(r);
            } else {
                ++a_missingPortals;
                lefts.push_back(a_graph.tris[a_chain[i]].centroid);
                rights.push_back(a_graph.tris[a_chain[i]].centroid);
            }
        }
        lefts.push_back(a_last);
        rights.push_back(a_last);
        return PullTight(lefts, rights);
    }

    float PathLength(const std::vector<RE::NiPoint3>& a_points) {
        float length = 0.0f;
        for (std::size_t i = 1; i < a_points.size(); ++i) length += a_points[i - 1].GetDistance(a_points[i]);
        return length;
    }

    void NearArrival(const Graph& a_graph, std::int32_t a_start, std::int32_t a_goal, const RE::NiPoint3& a_first,
                     const RE::NiPoint3& a_to, bool a_log, NavRoute::Route& a_route, std::vector<std::int32_t>& a_chain,
                     bool& a_partial, int& a_missingPortals, int& a_expanded) {
        constexpr Arrival kNearGoal{ 700.0f, 200.0f };
        constexpr float kDetourRatio = 1.5f;

        bool nearPartial = false;
        auto nearChain = FindTriangles(a_graph, a_start, a_goal, a_to, a_expanded, nearPartial, kNearGoal);
        if (nearChain.empty() || nearPartial || nearChain.back() == a_goal) return;

        int nearMissing = 0;
        const auto nearEnd = a_graph.tris[nearChain.back()].centroid;
        auto nearPoints = PathThrough(a_graph, nearChain, a_first, nearEnd, nearMissing);
        const float fullLength = PathLength(a_route.points);
        const float nearLength = PathLength(nearPoints) + nearEnd.GetDistance(a_to);
        const bool useNear = fullLength > nearLength * kDetourRatio;
        if (a_log) {
            logger::info("[NavRoute] near arrival full={:.0f} near={:.0f} endTri={} used={}", fullLength, nearLength,
                         nearChain.back(), useNear);
        }
        if (!useNear) return;

        a_route.points = std::move(nearPoints);
        a_route.partial = true;
        a_chain = std::move(nearChain);
        a_partial = true;
        a_missingPortals = nearMissing;
    }

    void RunSearch(std::shared_ptr<const Graph> a_graph, std::shared_ptr<const WorldMap> a_world,
                   std::shared_ptr<const WorldMap> a_outsideMap, RE::NiPoint3 a_from, RE::NiPoint3 a_to, RE::NiPoint3 a_final,
                   Exit a_exit, RE::NiPoint3 a_outsideTo, bool a_log) {
        const auto started = Clock::now();
        NavRoute::Route route;
        route.spaceID = a_graph->spaceID;
        route.target = a_to;

        bool startSnapped = false, endSnapped = false, partial = false;
        int expanded = 0;
        std::vector<std::int32_t> chain;
        const auto start = LocateTriangle(*a_graph, a_from, startSnapped);
        const auto goal = LocateTriangle(*a_graph, a_to, endSnapped);

        struct Plan {
            std::vector<std::int32_t> chain;
            RE::NiPoint3              last{};
            std::vector<RE::NiPoint3> beyond;
            bool                      partial = false;
        };
        const auto planFrom = [&](std::int32_t a_startTri, bool a_logChain) {
            Plan plan;
            int planExpanded = 0;
            plan.chain = FindTriangles(*a_graph, a_startTri, goal, a_to, planExpanded, plan.partial);
            expanded += planExpanded;
            if (plan.chain.empty()) return plan;
            plan.last = plan.partial ? a_graph->tris[plan.chain.back()].centroid :
                        endSnapped   ? a_graph->tris[goal].centroid :
                                       a_to;
            if (a_log && a_logChain && plan.partial) LogCutoff(*a_graph, a_startTri, goal, plan.chain.back(), a_to);

            if ((plan.partial || endSnapped) && a_world) {
                const RE::FormID goalMesh = endSnapped ? 0 : a_graph->tris[goal].meshID;
                auto detour = PlanBeyondLoaded(*a_graph, *a_world, a_startTri, goalMesh, a_to, a_log && a_logChain);
                if (detour.exitTri != kNoTriangle) {
                    int detourExpanded = 0;
                    bool detourPartial = false;
                    auto detourChain = FindTriangles(*a_graph, a_startTri, detour.exitTri, a_graph->tris[detour.exitTri].centroid,
                                                     detourExpanded, detourPartial);
                    if (!detourChain.empty() && !detourPartial) {
                        plan.chain = std::move(detourChain);
                        plan.last = a_graph->tris[detour.exitTri].centroid;
                        plan.beyond = std::move(detour.beyond);
                        plan.partial = true;
                    }
                }
            }
            return plan;
        };

        int missingPortals = 0;
        if (start != kNoTriangle && goal != kNoTriangle) {
            auto plan = planFrom(start, true);
            auto first = startSnapped ? a_graph->tris[start].centroid : a_from;

            const bool stuck = !plan.chain.empty() && plan.partial && plan.beyond.empty();
            if (stuck) {
                constexpr float kMaxHop = 8192.0f;
                constexpr int kMaxTries = 6;
                const auto startPatch = ConnectedPatch(*a_graph, start);
                std::vector<std::pair<float, std::int32_t>> nearby;
                for (std::size_t t = 0; t < a_graph->tris.size(); ++t) {
                    if (startPatch[t] || !a_graph->tris[t].usable) continue;
                    if (const float d = DistXY(a_graph->tris[t].centroid, a_from); d <= kMaxHop) {
                        nearby.emplace_back(d, static_cast<std::int32_t>(t));
                    }
                }
                std::ranges::sort(nearby);
                const float gapXY = DistXY(plan.last, a_to);
                std::vector<char> tried(a_graph->tris.size(), 0);
                int tries = 0;
                bool hopTooLong = false;
                for (const auto& [hop, tri] : nearby) {
                    if (hop >= gapXY) {
                        hopTooLong = true;
                        if (a_log) logger::info("[NavRoute] island skipped hop={:.0f} gap={:.0f}", hop, gapXY);
                        break;
                    }
                    if (tried[tri]) continue;
                    if (++tries > kMaxTries) break;
                    const auto patch = ConnectedPatch(*a_graph, tri);
                    for (std::size_t t = 0; t < patch.size(); ++t) tried[t] |= patch[t];
                    auto other = planFrom(tri, false);
                    if (other.chain.empty() || (other.partial && other.beyond.empty())) continue;
                    route.lead = { a_from, a_graph->tris[tri].centroid };
                    first = a_graph->tris[tri].centroid;
                    plan = std::move(other);
                    if (a_log) {
                        logger::info("[NavRoute] island hop={:.0f} tri={} mesh={:08X} try={} beyond={}", hop, tri,
                                     a_graph->tris[tri].meshID, tries, plan.beyond.size());
                    }
                    break;
                }
                if (a_log && route.lead.empty() && !hopTooLong) logger::info("[NavRoute] island no connected ground within {:.0f}", kMaxHop);
            }

            chain = std::move(plan.chain);
            partial = plan.partial;
            if (!chain.empty()) {
                route.points = PathThrough(*a_graph, chain, first, plan.last, missingPortals);
                route.beyond = std::move(plan.beyond);
                route.partial = partial;
            }

            const bool aimedAtDoor = a_exit.valid || a_final.GetDistance(a_to) > 1.0f;
            if (!route.points.empty() && !partial && route.beyond.empty() && route.lead.empty() && !aimedAtDoor) {
                NearArrival(*a_graph, start, goal, first, a_to, a_log, route, chain, partial, missingPortals, expanded);
            }
        }

        const bool viaGate = a_final.GetDistance(a_to) > 1.0f;
        if (viaGate && !route.points.empty()) {
            if (!route.beyond.empty()) route.beyond.push_back(a_final);
            route.partial = true;
        }
        route.target = a_final;

        if (a_exit.valid && a_outsideMap && !route.points.empty()) {
            route.outside = PlanOutside(*a_outsideMap, a_exit.at, a_outsideTo, a_log);
            if (!route.outside.empty()) {
                route.outsideWorld = a_exit.worldID;
                route.partial = true;
            }
        }

        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        float length = 0.0f;
        for (std::size_t i = 1; i < route.points.size(); ++i) length += route.points[i - 1].GetDistance(route.points[i]);

        {
            std::scoped_lock lock(g_mutex);
            if (g_graph == a_graph) g_route = route;
        }
        if (a_log) {
            const auto swimTris = std::ranges::count_if(chain, [&a_graph](std::int32_t t) { return a_graph->tris[t].water; });
            const RE::NiPoint3 goalAt = goal != kNoTriangle ? a_graph->tris[goal].centroid : RE::NiPoint3{};
            logger::info("[NavRoute] route space={:08X} found={} partial={} startTri={} goalTri={} snapped={}/{} "
                         "goalAt=({:.0f},{:.0f},{:.0f}) target=({:.0f},{:.0f},{:.0f}) chainTris={} "
                         "swimTris={} avoidSwimming={} expanded={} points={} beyond={} length={:.0f} straight={:.0f} "
                         "missingPortals={} viaGate={} ms={:.3f}",
                         route.spaceID, !route.points.empty(), partial, start, goal, startSnapped, endSnapped,
                         goalAt.x, goalAt.y, goalAt.z, a_to.x, a_to.y, a_to.z, chain.size(),
                         swimTris, Settings::GetSingleton()->navRouteAvoidSwimming, expanded, route.points.size(), route.beyond.size(), length, a_from.GetDistance(a_to), missingPortals,
                         viaGate, ms);
        }
        g_searchRunning = false;
    }

    struct HazardCreateParams {
        RE::BGSHazard*       hazard;
        RE::TESObjectCELL*   cell;
        RE::NiPoint3         position;
        RE::NiPoint3         normal;
        RE::NiPoint3         direction;
        std::uint32_t        pad34;
        RE::ObjectRefHandle* cause;
        float                lifetime;
        float                radius;
        std::int32_t         unk48;
        bool                 skipThrottle;
        bool                 infinite;
        bool                 unk4E;
        std::uint8_t         pad4F;
    };
    static_assert(sizeof(HazardCreateParams) == 0x50);

    constexpr RE::FormID  kClairvoyanceHazard = 0x0002113E;
    constexpr float       kHazardLifetime = 300.0f;
    constexpr auto        kHazardRenewAge = std::chrono::seconds(280);
    constexpr auto        kHazardRefresh = std::chrono::seconds(5);

    struct PlacedHazard {
        RE::ObjectRefHandle handle;
        RE::NiPoint3        position;
        Clock::time_point   placedAt;
    };
    std::vector<PlacedHazard> g_hazards;

    RE::TESObjectREFR* CreateHazard(const HazardCreateParams& a_params) {
        using Fn = RE::TESObjectREFR*(const HazardCreateParams*);
        static REL::Relocation<Fn> fn{ REL::RelocationID(42786, 43954) };
        return fn(&a_params);
    }

    void ReleaseHazard(RE::TESObjectREFR* a_hazard) {
        using Fn = void(RE::TESObjectREFR*);
        static REL::Relocation<Fn> fn{ REL::RelocationID(42787, 43955) };
        fn(a_hazard);
    }

    void ReleaseHazards() {
        for (auto& piece : g_hazards) {
            if (auto ref = piece.handle.get()) ReleaseHazard(ref.get());
        }
        g_hazards.clear();
    }

    struct HazardSpot {
        RE::NiPoint3 position;
        RE::NiPoint3 direction;
    };

    std::vector<HazardSpot> SpaceAlongRoute(const std::vector<RE::NiPoint3>& a_points, float a_spacing, std::size_t a_max) {
        std::vector<HazardSpot> spots;
        float total = 0.0f;
        for (std::size_t i = 1; i < a_points.size(); ++i) total += a_points[i - 1].GetDistance(a_points[i]);
        float nextArc = std::fmod(total, a_spacing);
        while (nextArc < a_spacing * 0.5f) nextArc += a_spacing;

        float walked = 0.0f;
        for (std::size_t i = 1; i < a_points.size() && spots.size() < a_max; ++i) {
            const auto& a = a_points[i - 1];
            const auto& b = a_points[i];
            const float length = a.GetDistance(b);
            if (length < 1e-3f) continue;
            const RE::NiPoint3 dir = (b - a) / length;
            while (nextArc <= walked + length && spots.size() < a_max) {
                spots.push_back({ a + dir * (nextArc - walked), dir });
                nextArc += a_spacing;
            }
            walked += length;
        }
        return spots;
    }

    void QueueReleaseHazards() {
        g_hazardTaskQueued = true;
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            g_hazardTaskQueued = false;
            return;
        }
        tasks->AddTask([]() {
            ReleaseHazards();
            g_hazardTaskQueued = false;
        });
    }

    void QueuePlaceHazards(std::vector<HazardSpot> a_spots, float a_spacing, bool a_log) {
        g_hazardTaskQueued = true;
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            g_hazardTaskQueued = false;
            return;
        }
        tasks->AddTask([spots = std::move(a_spots), a_spacing, a_log]() {
            const auto now = Clock::now();
            const float matchRange = a_spacing * 0.4f;
            std::vector<PlacedHazard> kept;
            std::vector<char> covered(spots.size(), 0);
            int removed = 0;
            for (auto& piece : g_hazards) {
                auto ref = piece.handle.get();
                bool keep = ref && now < piece.placedAt + kHazardRenewAge;
                std::size_t match = spots.size();
                for (std::size_t i = 0; keep && i < spots.size(); ++i) {
                    if (!covered[i] && DistXY(spots[i].position, piece.position) < matchRange) {
                        match = i;
                        break;
                    }
                }
                if (keep && match < spots.size()) {
                    covered[match] = 1;
                    kept.push_back(piece);
                    continue;
                }
                if (ref) ReleaseHazard(ref.get());
                ++removed;
            }
            g_hazards = std::move(kept);

            auto* form = RE::TESForm::LookupByID<RE::BGSHazard>(kClairvoyanceHazard);
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->GetParentCell() : nullptr;
            int added = 0;
            if (form && cell) {
                for (std::size_t i = 0; i < spots.size(); ++i) {
                    if (covered[i]) continue;
                    HazardCreateParams params{};
                    params.hazard = form;
                    params.cell = cell;
                    params.position = spots[i].position;
                    params.normal = { 0.0f, 0.0f, 1.0f };
                    params.direction = spots[i].direction;
                    params.lifetime = kHazardLifetime;
                    params.skipThrottle = true;
                    if (auto* ref = CreateHazard(params)) {
                        g_hazards.push_back({ ref->CreateRefHandle(), spots[i].position, now });
                        ++added;
                    }
                }
            }
            if (a_log && (added || removed)) {
                logger::info("[NavRoute] hazards wanted={} kept={} added={} removed={} form={} cell={:08X}", spots.size(),
                             g_hazards.size() - added, added, removed, form != nullptr, cell ? cell->GetFormID() : 0);
            }
            g_hazardTaskQueued = false;
        });
    }

    void UpdateHazards(RE::FormID a_spaceID, const RE::NiPoint3& a_player, bool a_haveDestination, const RE::NiPoint3& a_to) {
        if (g_hazardsLost.exchange(false)) s_hazardsShown = false;
        if (g_hazardTaskQueued) return;

        if (!a_haveDestination) {
            if (s_hazardsShown) {
                QueueReleaseHazards();
                s_hazardsShown = false;
            }
            return;
        }

        const auto route = NavRoute::GetRoute();
        if (route.spaceID != a_spaceID || route.points.size() < 2 || route.target.GetDistance(a_to) > 1.0f) return;

        auto* settings = Settings::GetSingleton();
        const float spacing = settings->navRouteHazardSpacing;
        const auto now = Clock::now();
        const bool refresh = !s_hazardsShown || s_hazardTo.GetDistance(a_to) > 1.0f ||
                             s_hazardFrom.GetDistance(a_player) >= spacing * 0.5f || now >= s_hazardPlacedAt + kHazardRefresh;
        if (!refresh) return;

        s_hazardsShown = true;
        s_hazardFrom = a_player;
        s_hazardTo = a_to;
        s_hazardPlacedAt = now;
        QueuePlaceHazards(SpaceAlongRoute(route.points, spacing, static_cast<std::size_t>(settings->navRouteHazardCount)),
                          spacing, settings->navRouteLog);
    }

    RE::NavMeshInfoMap* GetInfoMap() {
        using Fn = RE::NavMeshInfoMap*(RE::TES*);
        static REL::Relocation<Fn> getMap{ REL::RelocationID(13252, 13403) };
        auto* tes = RE::TES::GetSingleton();
        auto* map = tes ? getMap(tes) : nullptr;
        return map && map->init ? map : nullptr;
    }

    std::shared_ptr<const WorldMap> CopyWorldMap(bool a_log) {
        auto* map = GetInfoMap();
        if (!map) return nullptr;
        const auto started = Clock::now();
        RE::BSTArray<RE::BSNavmeshInfo*> infos;
        map->GetAllNavMeshInfo(infos);
        auto world = std::make_shared<WorldMap>();
        world->reserve(infos.size());
        std::size_t edges = 0;
        for (const auto* info : infos) {
            if (!info) continue;
            MeshNode node;
            node.at = info->approxLocation;
            node.weight = std::max(1.0f - info->preferredPercent, 0.1f);
            if (info->adjacentMeshesArray) {
                node.next.assign(info->adjacentMeshesArray, info->adjacentMeshesArray + info->adjacentMeshCount);
            }
            edges += node.next.size();
            (*world)[info->navMeshID] = std::move(node);
        }
        if (a_log) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            logger::info("[NavRoute] world map meshes={} edges={} ms={:.2f}", world->size(), edges, ms);
            for (const RE::FormID id : { 0x001074A9u, 0x00100F4Bu }) {
                const auto it = world->find(id);
                if (it == world->end()) {
                    logger::info("[NavRoute] world mesh {:08X} missing", id);
                    continue;
                }
                std::string next;
                for (const auto n : it->second.next) next += fmt::format("{:08X} ", n);
                logger::info("[NavRoute] world mesh {:08X} at=({:.0f},{:.0f},{:.0f}) weight={:.2f} next={}", id, it->second.at.x,
                             it->second.at.y, it->second.at.z, it->second.weight, next);
            }
        }
        return world;
    }

    std::shared_ptr<const Places> CopyPlaces(RE::TESWorldSpace* a_world) {
        auto places = std::make_shared<Places>();
        places->worldID = a_world->GetFormID();
        if (auto* persistent = a_world->persistentCell) {
            persistent->ForEachReference([&places](RE::TESObjectREFR* a_ref) {
                auto* extra = a_ref ? a_ref->extraList.GetByType<RE::ExtraMapMarker>() : nullptr;
                if (extra && extra->mapData) {
                    if (const char* name = extra->mapData->locationName.GetFullName(); name && *name) {
                        places->list.push_back({ name, a_ref->GetPosition() });
                    }
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        return places;
    }

    std::shared_ptr<const Gates> CopyGates(RE::TESWorldSpace* a_world) {
        auto gates = std::make_shared<Gates>();
        gates->worldID = a_world->GetFormID();
        gates->copiedAt = Clock::now();
        if (auto* persistent = a_world->persistentCell) {
            persistent->ForEachReference([&gates, a_world](RE::TESObjectREFR* a_ref) {
                auto* teleport = a_ref ? a_ref->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
                RE::NiPointer<RE::TESObjectREFR> linked;
                if (teleport && teleport->teleportData) linked = teleport->teleportData->linkedDoor.get();
                auto* otherWorld = linked ? linked->GetWorldspace() : nullptr;
                if (otherWorld && otherWorld != a_world) {
                    const bool locked = a_ref->IsLocked() || linked->IsLocked();
                    gates->list.push_back({ a_ref->GetPosition(), otherWorld->GetFormID(), locked, linked->GetPosition() });
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        return gates;
    }

    bool FindGate(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::FormID a_playerWorld, RE::FormID a_destWorld,
                  RE::NiPoint3& a_out, Exit& a_exit) {
        std::shared_ptr<const Gates> gates;
        {
            std::scoped_lock lock(g_mutex);
            gates = g_gates;
        }
        if (!gates || gates->worldID != a_playerWorld) return false;
        constexpr float kLockedPenalty = 1.0e9f;
        float best = std::numeric_limits<float>::max();
        for (const auto& gate : gates->list) {
            if (gate.leadsTo != a_destWorld) continue;
            const float d = DistXY(a_from, gate.at) + DistXY(gate.at, a_to) + (gate.locked ? kLockedPenalty : 0.0f);
            if (d < best) {
                best = d;
                a_out = gate.at;
                a_exit = { true, gate.exterior, gate.leadsTo };
            }
        }
        return best < std::numeric_limits<float>::max();
    }

    ExitDoor FindExitDoor(RE::FormID a_cellID, const Destination& a_dest) {
        ExitDoor result{ a_cellID, a_dest, Clock::now() };
        auto* start = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_cellID);
        if (!start) return result;

        struct Step {
            RE::TESObjectCELL* cell;
            RE::NiPoint3       firstDoor;
            RE::FormID         firstDoorID;
            bool               locked;
            int                hops;
        };
        constexpr std::size_t kMaxCells = 16;
        constexpr float kHopCost = 1.0e6f;
        constexpr float kLockedPenalty = 1.0e9f;
        std::vector<Step> queue{ { start, {}, 0, false, 0 } };
        std::unordered_set<RE::TESObjectCELL*> seen{ start };
        float best = std::numeric_limits<float>::max();
        bool bestInDestCell = false;
        for (std::size_t i = 0; i < queue.size() && i < kMaxCells; ++i) {
            const Step step = queue[i];
            step.cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
                auto* teleport = a_ref ? a_ref->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
                RE::NiPointer<RE::TESObjectREFR> linked;
                if (teleport && teleport->teleportData) linked = teleport->teleportData->linkedDoor.get();
                if (!linked) return RE::BSContainer::ForEachResult::kContinue;

                const bool firstHop = step.hops == 0;
                const auto door = firstHop ? a_ref->GetPosition() : step.firstDoor;
                const auto doorID = firstHop ? a_ref->GetFormID() : step.firstDoorID;
                const bool locked = step.locked || a_ref->IsLocked() || linked->IsLocked();
                const int hops = step.hops + 1;
                auto* linkedWorld = linked->GetWorldspace();
                auto* linkedCell = linkedWorld ? nullptr : linked->GetParentCell();
                const bool inDestCell = linkedCell && a_dest.worldID == 0 && linkedCell->GetFormID() == a_dest.cellID;

                if ((inDestCell || linkedWorld) && (inDestCell || !bestInDestCell)) {
                    if (inDestCell && !bestInDestCell) best = std::numeric_limits<float>::max();
                    float score = hops * kHopCost + (locked ? kLockedPenalty : 0.0f);
                    if (linkedWorld && a_dest.worldID != 0 && CompassHook::WorldMatches(linkedWorld, a_dest.worldID)) {
                        score += DistXY(linked->GetPosition(), a_dest.position);
                    }
                    if (score < best) {
                        best = score;
                        bestInDestCell = inDestCell;
                        result.found = true;
                        result.door = door;
                        result.doorID = doorID;
                        result.hops = hops;
                        result.locked = locked;
                        result.outside = linkedWorld ? Exit{ true, linked->GetPosition(), linkedWorld->GetFormID() } : Exit{};
                    }
                }
                if (linkedCell && linkedCell->IsInteriorCell() && seen.insert(linkedCell).second) {
                    queue.push_back({ linkedCell, door, doorID, locked, hops });
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        return result;
    }

    bool SameDestination(const Destination& a, const Destination& b) {
        return a.worldID == b.worldID && a.cellID == b.cellID && DistXY(a.position, b.position) < 1.0f;
    }

    void QueueExitSearch(RE::FormID a_cellID, const Destination& a_dest) {
        if (g_exitQueued.exchange(true)) return;
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            g_exitQueued = false;
            return;
        }
        tasks->AddTask([a_cellID, a_dest]() {
            auto exit = std::make_shared<ExitDoor>(FindExitDoor(a_cellID, a_dest));
            if (Settings::GetSingleton()->navRouteLog) {
                logger::info("[NavRoute] exit cell={:08X} dest world={:08X} cell={:08X} found={} door={:08X} hops={} locked={}",
                             a_cellID, a_dest.worldID, a_dest.cellID, exit->found, exit->doorID, exit->hops, exit->locked);
            }
            std::scoped_lock lock(g_mutex);
            g_exit = std::move(exit);
            g_exitQueued = false;
        });
    }

    bool ExitDoorToward(RE::FormID a_cellID, const Destination& a_dest, RE::NiPoint3& a_out, Exit& a_exit) {
        std::shared_ptr<const ExitDoor> exit;
        {
            std::scoped_lock lock(g_mutex);
            exit = g_exit;
        }
        const bool sameKey = exit && exit->cellID == a_cellID && SameDestination(exit->dest, a_dest);
        constexpr auto kExitRefresh = std::chrono::seconds(10);
        if (!sameKey || Clock::now() - exit->foundAt > kExitRefresh) QueueExitSearch(a_cellID, a_dest);
        if (!sameKey || !exit->found) return false;
        a_out = exit->door;
        a_exit = exit->outside;
        return true;
    }

    std::string PlacesAlong(const std::vector<RE::NiPoint3>& a_points) {
        constexpr float kNearPlace = 3000.0f;
        std::shared_ptr<const Places> places;
        {
            std::scoped_lock lock(g_mutex);
            places = g_places;
        }
        if (!places) return {};
        std::string out;
        const Place* last = nullptr;
        for (const auto& point : a_points) {
            const Place* nearest = nullptr;
            float best = kNearPlace;
            for (const auto& place : places->list) {
                if (const float d = DistXY(place.at, point); d < best) {
                    best = d;
                    nearest = &place;
                }
            }
            if (nearest && nearest != last) {
                out += out.empty() ? nearest->name : " > " + nearest->name;
                last = nearest;
            }
        }
        return out;
    }

    void QueueSnapshot() {
        if (g_snapshotQueued.exchange(true)) return;
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            g_snapshotQueued = false;
            return;
        }
        tasks->AddTask([]() {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->GetParentCell() : nullptr;
            std::vector<RE::TESObjectCELL*> cells;
            RE::FormID spaceID = 0;
            if (cell && cell->IsInteriorCell()) {
                cells.push_back(cell);
                spaceID = cell->GetFormID();
            } else if (auto* world = player ? player->GetWorldspace() : nullptr; cell && world) {
                spaceID = world->GetFormID();
                if (auto* tes = RE::TES::GetSingleton()) {
                    tes->ForEachCell([&cells](RE::TESObjectCELL* a_cell) {
                        if (a_cell && a_cell->IsExteriorCell()) cells.push_back(a_cell);
                    });
                }
            }
            if (spaceID == 0) {
                g_snapshotQueued = false;
                return;
            }
            bool needWorld = false;
            {
                std::scoped_lock lock(g_mutex);
                needWorld = !g_world;
            }
            if (needWorld) {
                if (auto world = CopyWorldMap(Settings::GetSingleton()->navRouteLog)) {
                    std::scoped_lock lock(g_mutex);
                    g_world = std::move(world);
                }
            }
            if (auto* world = player->GetWorldspace(); world && cell->IsExteriorCell()) {
                bool needGates = false;
                {
                    std::scoped_lock lock(g_mutex);
                    constexpr auto kGateRefresh = std::chrono::seconds(10);
                    needGates = !g_gates || g_gates->worldID != world->GetFormID() ||
                                Clock::now() - g_gates->copiedAt > kGateRefresh;
                }
                if (needGates) {
                    auto gates = CopyGates(world);
                    if (Settings::GetSingleton()->navRouteLog) {
                        const auto locked = std::ranges::count_if(gates->list, [](const Gate& g) { return g.locked; });
                        logger::info("[NavRoute] gates world={:08X} count={} locked={}", gates->worldID, gates->list.size(), locked);
                    }
                    std::scoped_lock lock(g_mutex);
                    g_gates = std::move(gates);
                }
            }
            if (auto* world = player->GetWorldspace(); world && cell->IsExteriorCell() && Settings::GetSingleton()->navRouteLog) {
                bool needPlaces = false;
                {
                    std::scoped_lock lock(g_mutex);
                    needPlaces = !g_places || g_places->worldID != world->GetFormID();
                }
                if (needPlaces) {
                    auto places = CopyPlaces(world);
                    std::scoped_lock lock(g_mutex);
                    g_places = std::move(places);
                }
            }

            const auto signature = CellSignature(cells);
            {
                std::scoped_lock lock(g_mutex);
                if (g_graph && g_graph->spaceID == spaceID && g_graph->signature == signature) {
                    g_snapshotQueued = false;
                    return;
                }
            }
            auto graph = BuildGraph(cells, spaceID, signature, Settings::GetSingleton()->navRouteLog);
            std::scoped_lock lock(g_mutex);
            if (!g_graph || g_graph->spaceID != spaceID) g_route = {};
            g_graph = std::move(graph);
            ++g_graphVersion;
            g_snapshotQueued = false;
        });
    }

    bool InPlayerSpace(RE::FormID a_worldID, RE::FormID a_cellID, RE::FormID a_playerCellID, RE::TESWorldSpace* a_world) {
        if (a_world) return a_worldID != 0 && CompassHook::WorldMatches(a_world, a_worldID);
        return a_worldID == 0 && a_cellID == a_playerCellID;
    }

    bool FindDestination(Destination& a_out) {
        auto* markers = MarkerManager::GetSingleton();
        for (const auto& m : markers->GetMarkers()) {
            if (m.isDestination) {
                a_out = { m.position, m.worldSpaceID, m.cellID };
                return true;
            }
        }
        const auto vanilla = markers->GetVanillaDestination();
        if (vanilla.active) {
            a_out = { vanilla.position, vanilla.worldSpaceID, vanilla.cellID };
            return true;
        }
        return false;
    }

    void ClearAll() {
        if (s_cleared) return;
        if (s_hazardsShown) {
            QueueReleaseHazards();
            s_hazardsShown = false;
        }
        std::scoped_lock lock(g_mutex);
        g_graph.reset();
        g_route = {};
        s_haveRequest = false;
        s_lastSpaceID = 0;
        s_cleared = true;
    }
}

void NavRoute::Update() {
    if (!Settings::GetSingleton()->navRouteEnabled) {
        ClearAll();
        return;
    }
    const auto now = Clock::now();
    if (now < s_nextCheck) return;
    s_nextCheck = now + kCheckInterval;
    auto* ui = RE::UI::GetSingleton();
    const bool mapOnly = ui && ui->IsMenuOpen(RE::MapMenu::MENU_NAME) && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) &&
                         !ui->IsMenuOpen(RE::FaderMenu::MENU_NAME);
    if (!mapOnly && MenuUtils::IsBlockingMenuOpen()) return;

    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* cell = player ? player->GetParentCell() : nullptr;
    auto* world = cell && cell->IsExteriorCell() ? player->GetWorldspace() : nullptr;
    if (!cell || (cell->IsExteriorCell() && !world)) {
        ClearAll();
        return;
    }
    s_cleared = false;
    const auto spaceID = world ? world->GetFormID() : cell->GetFormID();

    if (spaceID != s_lastSpaceID) {
        s_lastSpaceID = spaceID;
        s_haveRequest = false;
        if (s_hazardsShown) {
            QueueReleaseHazards();
            s_hazardsShown = false;
        }
    }

    std::shared_ptr<const Graph> graph;
    std::shared_ptr<const WorldMap> worldMap;
    std::shared_ptr<const WorldMap> outsideMap;
    std::uint64_t version = 0;
    {
        std::scoped_lock lock(g_mutex);
        graph = g_graph;
        worldMap = world ? g_world : nullptr;
        outsideMap = g_world;
        version = g_graphVersion;
    }
    if (!graph || graph->spaceID != spaceID) {
        QueueSnapshot();
        return;
    }
    if ((world || graph->tris.empty()) && now >= s_nextResnapshot) {
        s_nextResnapshot = now + kResnapshotInterval;
        QueueSnapshot();
    }
    if (graph->tris.empty()) return;

    const auto from = player->GetPosition();
    Destination dest;
    bool haveDestination = FindDestination(dest);
    const Destination realDest = dest;
    Exit exit;
    if (haveDestination && !world && !InPlayerSpace(dest.worldID, dest.cellID, cell->GetFormID(), world)) {
        RE::NiPoint3 door;
        haveDestination = ExitDoorToward(cell->GetFormID(), dest, door, exit);
        if (haveDestination) dest = { door, 0, cell->GetFormID() };
    }
    if (haveDestination && !InPlayerSpace(dest.worldID, dest.cellID, cell->GetFormID(), world)) haveDestination = false;
    auto destination = dest.position;
    const RE::FormID destWorld = dest.worldID;
    if (!haveDestination) {
        if (s_haveRequest) {
            std::scoped_lock lock(g_mutex);
            g_route = {};
            s_haveRequest = false;
        }
        UpdateHazards(spaceID, from, false, destination);
        return;
    }
    if (world && destWorld != world->GetFormID()) {
        const auto destOffset = RimMarkerSource::RootOffset(RE::TESForm::LookupByID<RE::TESWorldSpace>(destWorld));
        const auto playerOffset = RimMarkerSource::RootOffset(world);
        destination.x += destOffset.x - playerOffset.x;
        destination.y += destOffset.y - playerOffset.y;
    }
    auto to = destination;
    if (world && destWorld != world->GetFormID() && !FindGate(from, destination, world->GetFormID(), destWorld, to, exit)) {
        auto* target = RE::TESForm::LookupByID<RE::TESWorldSpace>(destWorld);
        if (target && target->parentWorld) {
            FindGate(from, destination, world->GetFormID(), target->parentWorld->GetFormID(), to, exit);
        }
    }
    auto* exitWorld = exit.valid ? RE::TESForm::LookupByID<RE::TESWorldSpace>(exit.worldID) : nullptr;
    if (!exitWorld || realDest.worldID == 0 || !CompassHook::WorldMatches(exitWorld, realDest.worldID)) exit = {};
    RE::NiPoint3 outsideTo = realDest.position;
    if (exit.valid) {
        const auto destOffset = RimMarkerSource::RootOffset(RE::TESForm::LookupByID<RE::TESWorldSpace>(realDest.worldID));
        const auto exitOffset = RimMarkerSource::RootOffset(exitWorld);
        outsideTo.x += destOffset.x - exitOffset.x;
        outsideTo.y += destOffset.y - exitOffset.y;
    }
    const bool changed = !s_haveRequest || version != s_lastGraphVersion || destination.GetDistance(s_lastTo) > 1.0f ||
                         to.GetDistance(s_lastAim) > 1.0f || outsideTo.GetDistance(s_lastOutside) > 1.0f ||
                         from.GetDistance(s_lastFrom) > kReplanDistance;
    if (changed && !g_searchRunning.exchange(true)) {
        s_haveRequest = true;
        s_lastFrom = from;
        s_lastTo = destination;
        s_lastAim = to;
        s_lastOutside = outsideTo;
        s_lastGraphVersion = version;
        std::thread(RunSearch, graph, worldMap, outsideMap, from, to, destination, exit, outsideTo,
                    Settings::GetSingleton()->navRouteLog)
            .detach();
    }
    UpdateHazards(spaceID, from, Settings::GetSingleton()->navRouteShowMist, to);
}

NavRoute::Route NavRoute::GetRoute() {
    std::scoped_lock lock(g_mutex);
    return g_route;
}

std::vector<RE::NiPoint3> NavRoute::RestPoints(const Route& a_route, RE::TESWorldSpace* a_mapWorld) {
    std::vector<RE::NiPoint3> rest;
    if (!a_route.partial || a_route.points.empty()) return rest;
    const bool hasOutside = !a_route.outside.empty();
    const bool outsideHere = hasOutside && a_mapWorld && CompassHook::WorldMatches(a_mapWorld, a_route.outsideWorld);
    if (hasOutside && !outsideHere) return rest;
    rest.push_back(a_route.points.back());
    auto beyondEnd = a_route.beyond.end();
    if (hasOutside && !a_route.beyond.empty() && DistXY(a_route.beyond.back(), a_route.target) < 1.0f) --beyondEnd;
    rest.insert(rest.end(), a_route.beyond.begin(), beyondEnd);
    if (outsideHere) {
        const auto outsideOffset = RimMarkerSource::RootOffset(RE::TESForm::LookupByID<RE::TESWorldSpace>(a_route.outsideWorld));
        const auto mapOffset = RimMarkerSource::RootOffset(a_mapWorld);
        for (auto p : a_route.outside) {
            p.x += outsideOffset.x - mapOffset.x;
            p.y += outsideOffset.y - mapOffset.y;
            rest.push_back(p);
        }
    } else if (a_route.beyond.empty()) {
        rest.push_back(a_route.target);
    }
    return rest;
}

bool NavRoute::GetWalkingDistance(const RE::NiPoint3& a_target, float& a_units, bool& a_estimate) {
    constexpr float kSameTarget = 64.0f;
    std::scoped_lock lock(g_mutex);
    const auto& route = g_route;
    if (route.points.size() < 2 || DistXY(route.target, a_target) > kSameTarget) return false;

    float length = 0.0f;
    for (std::size_t i = 1; i < route.points.size(); ++i) length += route.points[i - 1].GetDistance(route.points[i]);
    for (std::size_t i = 1; i < route.lead.size(); ++i) length += DistXY(route.lead[i - 1], route.lead[i]);
    a_estimate = route.partial || !route.lead.empty();
    if (route.partial) {
        auto from = route.points.back();
        for (const auto& p : route.beyond) {
            length += DistXY(from, p);
            from = p;
        }
        if (!route.outside.empty()) {
            for (std::size_t i = 1; i < route.outside.size(); ++i) length += DistXY(route.outside[i - 1], route.outside[i]);
        } else if (route.beyond.empty()) {
            length += DistXY(from, route.target);
        }
    }
    a_units = length;
    return true;
}

void NavRoute::OnRevert() {
    g_hazards.clear();
    g_hazardsLost = true;
}
