#pragma once
#include "HoldAreas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace HoldBorders {
    using HoldAreas::BorderLine;
    using HoldAreas::HoldGrid;

    inline constexpr int   kSmoothPasses  = 8;
    inline constexpr int   kHeightPasses  = 12;
    inline constexpr int   kRoundPasses   = 2;
    inline constexpr float kMaxShift      = 0.7f;
    inline constexpr int   kMinSmoothLoop = 12;

    struct Side {
        int  col = 0, row = 0;
        bool alongRow = false;

        bool operator==(const Side&) const = default;
    };

    struct GridCorner {
        int col = 0, row = 0;

        bool operator==(const GridCorner&) const = default;
    };

    inline std::array<RE::FormID, 2> SideOwners(const HoldGrid& a_grid, const Side& a_side) {
        if (a_side.alongRow) return { a_grid.OwnerAt(a_side.col, a_side.row - 1), a_grid.OwnerAt(a_side.col, a_side.row) };
        return { a_grid.OwnerAt(a_side.col - 1, a_side.row), a_grid.OwnerAt(a_side.col, a_side.row) };
    }

    inline GridCorner OtherEnd(const Side& a_side, const GridCorner& a_from) {
        const GridCorner start{ a_side.col, a_side.row };
        if (!(a_from == start)) return start;
        return a_side.alongRow ? GridCorner{ a_side.col + 1, a_side.row } : GridCorner{ a_side.col, a_side.row + 1 };
    }

    struct CrossedSides {
        std::array<Side, 4> sides;
        int                 count = 0;
    };

    inline CrossedSides CrossedAt(const HoldGrid& a_grid, const GridCorner& a_corner) {
        const Side around[4] = { { a_corner.col, a_corner.row, true }, { a_corner.col, a_corner.row, false },
                                 { a_corner.col - 1, a_corner.row, true }, { a_corner.col, a_corner.row - 1, false } };
        CrossedSides out;
        for (const auto& side : around) {
            const auto owners = SideOwners(a_grid, side);
            if (owners[0] != owners[1]) out.sides[out.count++] = side;
        }
        return out;
    }

    inline RE::NiPoint3 GridPoint(const HoldGrid& a_grid, float a_col, float a_row) {
        const int   c = std::clamp(static_cast<int>(a_col), 0, a_grid.cols - 1);
        const int   r = std::clamp(static_cast<int>(a_row), 0, a_grid.rows - 1);
        const float fc = a_col - c, fr = a_row - r;
        const float low  = a_grid.CornerZ(c, r) * (1.0f - fc) + a_grid.CornerZ(c + 1, r) * fc;
        const float high = a_grid.CornerZ(c, r + 1) * (1.0f - fc) + a_grid.CornerZ(c + 1, r + 1) * fc;
        return { a_col, a_row, low * (1.0f - fr) + high * fr };
    }

    inline RE::NiPoint3 SideMiddle(const HoldGrid& a_grid, const Side& a_side) {
        return GridPoint(a_grid, a_side.col + (a_side.alongRow ? 0.5f : 0.0f), a_side.row + (a_side.alongRow ? 0.0f : 0.5f));
    }

    inline RE::NiPoint3 Blend(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, float a_share) {
        return { a_from.x + (a_to.x - a_from.x) * a_share, a_from.y + (a_to.y - a_from.y) * a_share,
                 a_from.z + (a_to.z - a_from.z) * a_share };
    }

    inline void SmoothHeights(HoldGrid& a_grid) {
        const auto blurAlong = [&](int a_stepCol, int a_stepRow) {
            const auto before = a_grid.vertexZ;
            const auto at = [&](int a_col, int a_row) {
                return before[static_cast<std::size_t>(std::clamp(a_row, 0, a_grid.rows)) * (a_grid.cols + 1) + std::clamp(a_col, 0, a_grid.cols)];
            };
            for (int r = 0; r <= a_grid.rows; ++r) {
                for (int c = 0; c <= a_grid.cols; ++c) {
                    a_grid.vertexZ[static_cast<std::size_t>(r) * (a_grid.cols + 1) + c] =
                        (at(c - a_stepCol, r - a_stepRow) + 2.0f * at(c, r) + at(c + a_stepCol, r + a_stepRow)) * 0.25f;
                }
            }
        };
        for (int pass = 0; pass < kHeightPasses; ++pass) {
            blurAlong(1, 0);
            blurAlong(0, 1);
        }
    }

    inline std::vector<BorderLine> TraceBorders(const HoldGrid& a_grid) {
        const std::size_t cornerCount = static_cast<std::size_t>(a_grid.cols + 1) * (a_grid.rows + 1);
        std::vector<std::uint8_t> walked(cornerCount * 2, 0);
        const auto walkedAt = [&](const Side& a_side) -> std::uint8_t& {
            return walked[(static_cast<std::size_t>(a_side.row) * (a_grid.cols + 1) + a_side.col) * 2 + (a_side.alongRow ? 1 : 0)];
        };
        const auto walk = [&](Side a_side, GridCorner a_from, bool a_fromJunction) {
            BorderLine line;
            const auto owners = SideOwners(a_grid, a_side);
            line.holdA = owners[0];
            line.holdB = owners[1];
            if (a_fromJunction) line.points.push_back(GridPoint(a_grid, static_cast<float>(a_from.col), static_cast<float>(a_from.row)));
            while (!walkedAt(a_side)) {
                walkedAt(a_side) = 1;
                line.points.push_back(SideMiddle(a_grid, a_side));
                a_from = OtherEnd(a_side, a_from);
                const auto crossed = CrossedAt(a_grid, a_from);
                if (crossed.count != 2) {
                    line.points.push_back(GridPoint(a_grid, static_cast<float>(a_from.col), static_cast<float>(a_from.row)));
                    return line;
                }
                a_side = crossed.sides[0] == a_side ? crossed.sides[1] : crossed.sides[0];
            }
            line.closed = true;
            return line;
        };

        std::vector<BorderLine> lines;
        for (const bool loops : { false, true }) {
            for (int r = 0; r <= a_grid.rows; ++r) {
                for (int c = 0; c <= a_grid.cols; ++c) {
                    const GridCorner corner{ c, r };
                    const auto crossed = CrossedAt(a_grid, corner);
                    if (!loops && crossed.count < 3) continue;
                    for (int i = 0; i < crossed.count; ++i) {
                        if (!walkedAt(crossed.sides[i])) lines.push_back(walk(crossed.sides[i], corner, !loops));
                    }
                }
            }
        }
        return lines;
    }

    inline void SmoothLine(const HoldGrid& a_grid, BorderLine& a_line) {
        auto& points = a_line.points;
        const std::size_t count = points.size();
        if (count < 3 || (a_line.closed && count < kMinSmoothLoop)) return;
        const auto original = points;
        const auto fixed = [&](std::size_t i) {
            if (!a_line.closed && (i == 0 || i + 1 == count)) return true;
            const auto& p = original[i];
            return p.x <= 0.0f || p.y <= 0.0f || p.x >= static_cast<float>(a_grid.cols) || p.y >= static_cast<float>(a_grid.rows);
        };
        std::vector<RE::NiPoint3> next = points;
        for (int pass = 0; pass < kSmoothPasses; ++pass) {
            for (std::size_t i = 0; i < count; ++i) {
                if (fixed(i)) continue;
                const auto sides = Blend(points[(i + count - 1) % count], points[(i + 1) % count], 0.5f);
                auto p = Blend(points[i], sides, 0.5f);
                const float dx = p.x - original[i].x, dy = p.y - original[i].y;
                const float shift = std::sqrt(dx * dx + dy * dy);
                if (shift > kMaxShift) {
                    p.x = original[i].x + dx * kMaxShift / shift;
                    p.y = original[i].y + dy * kMaxShift / shift;
                }
                next[i] = p;
            }
            points = next;
        }
    }

    inline void RoundCorners(BorderLine& a_line) {
        for (int pass = 0; pass < kRoundPasses; ++pass) {
            const auto points = std::move(a_line.points);
            const std::size_t count = points.size();
            const std::size_t spans = a_line.closed ? count : count - 1;
            std::vector<RE::NiPoint3> rounded;
            rounded.reserve(spans * 2 + 2);
            if (!a_line.closed) rounded.push_back(points.front());
            for (std::size_t i = 0; i < spans; ++i) {
                const auto& from = points[i];
                const auto& to = points[(i + 1) % count];
                rounded.push_back(Blend(from, to, 0.25f));
                rounded.push_back(Blend(from, to, 0.75f));
            }
            if (!a_line.closed) rounded.push_back(points.back());
            a_line.points = std::move(rounded);
        }
    }

    inline void MeasureTintFade(HoldGrid& a_grid) {
        constexpr float fade  = HoldAreas::kFadeCells;
        constexpr int   reach = static_cast<int>(fade) + 1;
        const int stride = a_grid.cols + 1;
        std::vector<float> nearestSq(static_cast<std::size_t>(stride) * (a_grid.rows + 1), fade * fade);
        for (const auto& line : a_grid.borders) {
            for (const auto& p : line.points) {
                const int c0 = (std::max)(0, static_cast<int>(p.x) - reach), c1 = (std::min)(a_grid.cols, static_cast<int>(p.x) + reach + 1);
                const int r0 = (std::max)(0, static_cast<int>(p.y) - reach), r1 = (std::min)(a_grid.rows, static_cast<int>(p.y) + reach + 1);
                for (int r = r0; r <= r1; ++r) {
                    for (int c = c0; c <= c1; ++c) {
                        const float dx = c - p.x, dy = r - p.y;
                        auto& nearest = nearestSq[static_cast<std::size_t>(r) * stride + c];
                        nearest = (std::min)(nearest, dx * dx + dy * dy);
                    }
                }
            }
        }
        a_grid.cornerFade.assign(nearestSq.size(), 0.0f);
        for (int r = 0; r <= a_grid.rows; ++r) {
            for (int c = 0; c <= a_grid.cols; ++c) {
                if (CrossedAt(a_grid, { c, r }).count > 0) continue;
                const std::size_t i = static_cast<std::size_t>(r) * stride + c;
                const float t = (std::min)(1.0f, std::sqrt(nearestSq[i]) / fade);
                a_grid.cornerFade[i] = t * t * (3.0f - 2.0f * t);
            }
        }
    }

    inline void ToWorld(HoldGrid& a_grid) {
        for (auto& line : a_grid.borders) {
            for (auto& p : line.points) {
                p.z = GridPoint(a_grid, p.x, p.y).z;
                p.x = a_grid.originX + p.x * HoldAreas::kCellUnits;
                p.y = a_grid.originY + p.y * HoldAreas::kCellUnits;
            }
        }
    }

    inline void BuildOutlines(HoldGrid& a_grid) {
        const auto samePlace = [](const RE::NiPoint3& a, const RE::NiPoint3& b) { return a.x == b.x && a.y == b.y; };
        std::vector<RE::FormID> holds;
        for (const RE::FormID owner : a_grid.owner) {
            if (owner && std::ranges::find(holds, owner) == holds.end()) holds.push_back(owner);
        }
        for (const RE::FormID hold : holds) {
            std::vector<const BorderLine*> open;
            for (const auto& line : a_grid.borders) {
                if (line.holdA != hold && line.holdB != hold) continue;
                if (line.closed) {
                    a_grid.outlines.push_back({ hold, 0, true, line.points });
                } else {
                    open.push_back(&line);
                }
            }
            while (!open.empty()) {
                BorderLine outline{ hold, 0, false, open.back()->points };
                open.pop_back();
                while (!samePlace(outline.points.front(), outline.points.back())) {
                    const auto next = std::ranges::find_if(open, [&](const BorderLine* a_line) {
                        return samePlace(a_line->points.front(), outline.points.back()) || samePlace(a_line->points.back(), outline.points.back());
                    });
                    if (next == open.end()) break;
                    const auto& points = (*next)->points;
                    if (samePlace(points.front(), outline.points.back())) {
                        outline.points.insert(outline.points.end(), points.begin() + 1, points.end());
                    } else {
                        outline.points.insert(outline.points.end(), points.rbegin() + 1, points.rend());
                    }
                    open.erase(next);
                }
                if (samePlace(outline.points.front(), outline.points.back())) {
                    outline.points.pop_back();
                    outline.closed = true;
                }
                a_grid.outlines.push_back(std::move(outline));
            }
        }
    }

    inline void Build(HoldGrid& a_grid) {
        SmoothHeights(a_grid);
        a_grid.borders = TraceBorders(a_grid);
        for (auto& line : a_grid.borders) {
            SmoothLine(a_grid, line);
            RoundCorners(line);
        }
        MeasureTintFade(a_grid);
        ToWorld(a_grid);
        BuildOutlines(a_grid);
    }
}
