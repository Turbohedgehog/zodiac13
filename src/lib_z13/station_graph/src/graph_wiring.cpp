/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "station_graph/graph_wiring.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

#include <primitives/palette.h>

namespace z13::editor::graph {
namespace {

using Cell = std::array<int, 3>;
using CellAxis = std::pair<Cell, int>;
using building::primitives::BlueprintConduit;
using building::primitives::BlueprintGridPart;

Cell CellOf(const Eigen::Vector3i& cell) {
  return {cell.x(), cell.y(), cell.z()};
}

long long Distance(const Cell& a, const Cell& b) {
  long long distance = 0;
  for (int axis = 0; axis < 3; ++axis) {
    distance += std::abs(static_cast<long long>(a[axis]) - b[axis]);
  }
  return distance;
}

// Prim's algorithm, with lexicographic ties so the generated runs are reproducible.
std::vector<std::pair<Cell, Cell>> SpanningEdges(const std::set<Cell>& points) {
  std::vector<std::pair<Cell, Cell>> edges;
  if (points.size() < 2) {
    return edges;
  }
  const Cell first = *points.begin();
  std::map<Cell, std::pair<long long, Cell>> best;
  for (auto point = std::next(points.begin()); point != points.end(); ++point) {
    best.emplace(*point, std::pair {Distance(first, *point), first});
  }
  while (!best.empty()) {
    const auto nearest = std::ranges::min_element(best, [](const auto& a, const auto& b) {
      return std::pair {a.second.first, a.first} < std::pair {b.second.first, b.first};
    });
    const Cell point = nearest->first;
    edges.emplace_back(nearest->second.second, point);
    best.erase(nearest);
    for (auto& [candidate, route] : best) {
      const auto distance = Distance(point, candidate);
      if (distance < route.first) {
        route = {distance, point};
      }
    }
  }
  return edges;
}

// Each leg includes its end cells, so perpendicular runs meet at the bend.
void AddLegs(std::set<CellAxis>& cells, Cell here, const Cell& end) {
  for (int axis = 0; axis < 3; ++axis) {
    const int step = here[axis] <= end[axis] ? 1 : -1;
    while (here[axis] != end[axis]) {
      cells.emplace(here, axis);
      here[axis] += step;
    }
    cells.emplace(here, axis);
  }
}

std::vector<BlueprintConduit> Runs(const std::set<CellAxis>& cells, station::GridId grid,
                                   std::string_view kind, int limit) {
  using Line = std::pair<int, std::array<int, 2>>;
  std::map<Line, std::set<int>> lines;
  for (const auto& [cell, axis] : cells) {
    std::array<int, 2> other {};
    int index = 0;
    for (int i = 0; i < 3; ++i) {
      if (i != axis) {
        other[index++] = cell[i];
      }
    }
    lines[{axis, other}].insert(cell[axis]);
  }
  std::vector<BlueprintConduit> runs;
  for (const auto& [line, positions] : lines) {
    const auto& [axis, other] = line;
    auto at = positions.begin();
    while (at != positions.end()) {
      const int start = *at;
      int end = start;
      ++at;
      while (at != positions.end() && static_cast<long long>(*at) == static_cast<long long>(end) + 1) {
        end = *at++;
      }
      for (long long offset = start; offset <= end; offset += limit) {
        Eigen::Vector3i cell;
        int index = 0;
        for (int i = 0; i < 3; ++i) {
          cell[i] = i == axis ? static_cast<int>(offset) : other[index++];
        }
        runs.push_back({.kind = std::string(kind), .grid = grid, .cell = cell,
                        .axis = static_cast<conduit::ConduitAxis>(axis),
                        .length = static_cast<int>(std::min<long long>(limit, static_cast<long long>(end) - offset + 1))});
      }
    }
  }
  return runs;
}

}  // namespace

std::vector<Eigen::Vector3i> DoorCells(const BlueprintGridPart& grid) {
  std::vector<Eigen::Vector3i> cells;
  for (std::size_t i = 0; i < grid.walls.size() && i < grid.openings.size(); ++i) {
    const auto& wall = grid.walls[i];
    if (wall.stick_a.axis != station::WallAxis::kZ) {
      continue;
    }
    const auto span = (wall.node_b - wall.node_a).eval();
    const int steps = std::gcd(std::abs(span.x()), std::abs(span.y()));
    if (steps == 0) {
      continue;
    }
    const Eigen::Vector3i step {span.x() / steps, span.y() / steps, 0};
    Eigen::Vector3i base = wall.node_a;
    if (wall.stick_a.length <= 0) {
      --base.z();
    }
    for (const auto& opening : grid.openings[i]) {
      if (opening.kind == station::OpeningKind::kDoor) {
        cells.push_back(base + (opening.offset + opening.width / 2) * step);
      }
    }
  }
  return cells;
}

std::vector<Eigen::Vector3i> DockCells(station::GridId grid, std::span<const station::Dock> docks) {
  std::vector<Eigen::Vector3i> cells;
  for (const auto& dock : docks) {
    if (dock.a.grid == grid) {
      cells.push_back(dock.a.cell);
    }
    if (dock.b.grid == grid) {
      cells.push_back(dock.b.cell);
    }
  }
  return cells;
}

std::vector<BlueprintConduit> WireNetwork(const BlueprintGridPart& grid, const building::primitives::Palette& palette,
                                          std::span<const std::string_view> primitive_names,
                                          std::span<const Eigen::Vector3i> extra_cells, std::string_view kind) {
  if (palette.max_size_cells <= 0) {
    return {};
  }
  std::set<Cell> points;
  for (const auto& block : grid.blocks) {
    const auto primitive = palette.Find(block.spec.type_id);
    if (primitive && std::ranges::find(primitive_names, primitive->get().name) != primitive_names.end()) {
      points.insert(CellOf(block.cell));
    }
  }
  for (const auto& cell : extra_cells) {
    points.insert(CellOf(cell));
  }
  std::set<CellAxis> cells;
  for (const auto& point : points) {
    cells.emplace(point, 2);
  }
  for (const auto& [a, b] : SpanningEdges(points)) {
    AddLegs(cells, a, b);
  }
  return Runs(cells, grid.grid.id, kind, palette.max_size_cells);
}

}  // namespace z13::editor::graph
