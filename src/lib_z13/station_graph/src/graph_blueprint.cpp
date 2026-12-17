/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://apache.org
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "station_graph/graph_blueprint.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>

#include <lib_core/utils/math.h>
#include <primitives/palette.h>
#include <primitives/wall_opening.h>

#include "station_graph/graph_diagnosis.h"
#include "station_graph/graph_editor.h"
#include "station_graph/graph_geometry.h"

namespace z13::editor::graph {
namespace {

using building::primitives::BlueprintGridPart;
using building::primitives::WallGeometry;
using station::OpeningKind;
using station::WallOpening;

using Cell = std::pair<int, int>;
using Slabs = std::map<int, std::set<Cell>>;

struct Side {
  WallGeometry wall;
  int along;
  bool hidden {};
  std::vector<WallOpening> openings;
};

Span Inner(const RoomBox& box, int axis) {
  const Span span = Along(box, axis);
  return {span.low + 1, span.high - 1};
}

Side MakeSide(const Node& room, int axis, bool upper, int height) {
  const int across = 1 - axis;
  const Span run = Inner(room.box, axis);
  const Span seam = Inner(room.box, across);
  Eigen::Vector3i a = room.box.origin;
  a[axis] = run.low;
  a[across] = upper ? seam.high : seam.low;
  ++a.z();
  Eigen::Vector3i b = a;
  b[axis] = run.high;
  return {.wall = {.node_a = a, .node_b = b, .stick_a = {.length = height}, .stick_b = {.length = height},
                   .thickness = upper ? 1 : -1},
          .along = axis};
}

bool Contains(Span outer, Span inner) {
  return outer.low <= inner.low && outer.high >= inner.high;
}

void AddBlock(BlueprintGridPart& result, uint32_t type, Eigen::Vector3i cell, Eigen::Vector3i size) {
  result.blocks.push_back({.spec = {.type_id = type, .size = size}, .cell = cell});
}

Status AddLamps(BlueprintGridPart& result, const Node& room, int height, int count,
                const building::primitives::Primitive& lamp) {
  const int along = room.box.size.x() >= room.box.size.y() ? 0 : 1;
  const Span run = Inner(room.box, along);
  const Span across = Inner(room.box, 1 - along);
  const Eigen::Vector3i size = lamp.min_size;
  if (count <= 0 || count * size[along] > run.Length() || size[1 - along] > across.Length() || size.z() > height) {
    return std::unexpected(std::format("room '{}' has no space for {} lamps", room.id, count));
  }
  Eigen::Vector3i cell = room.box.origin;
  cell[1 - along] = across.low + across.Length() / 2 - size[1 - along] / 2;
  cell.z() += height + 1 - size.z();
  for (int i = 0; i < count; ++i) {
    cell[along] = run.low + ((2 * i + 1) * run.Length()) / (2 * count) - size[along] / 2;
    AddBlock(result, lamp.id, cell, size);
  }
  return {};
}

void AddWall(BlueprintGridPart& result, Side& side) {
  constexpr int kMaxWallRun = 32;
  const int start = side.wall.node_a[side.along];
  const int length = side.wall.node_b[side.along] - start;
  std::ranges::sort(side.openings, {}, &WallOpening::offset);
  for (int first = 0; first < length;) {
    int last = std::min(first + kMaxWallRun, length);
    for (const auto& opening : side.openings) {
      if (opening.offset - 1 < last && last < opening.offset + opening.width + 1) {
        last = opening.offset - 1;
      }
    }
    auto piece = side.wall;
    piece.node_a[side.along] = start + first;
    piece.node_b[side.along] = start + last;
    std::vector<WallOpening> openings;
    for (auto opening : side.openings) {
      if (first <= opening.offset && opening.offset + opening.width <= last) {
        opening.offset -= first;
        openings.push_back(opening);
      }
    }
    result.walls.push_back(piece);
    result.openings.push_back(std::move(openings));
    first = last;
  }
}

void AddSlabs(BlueprintGridPart& result, Slabs slabs, const building::primitives::Primitive& floor) {
  for (auto& [z, cells] : slabs) {
    while (!cells.empty()) {
      const auto [y, x] = *cells.begin();
      int width = 1;
      while (width < floor.max_size.x() && cells.contains({y, x + width})) {
        ++width;
      }
      int depth = 1;
      for (; depth < floor.max_size.y(); ++depth) {
        bool full = true;
        for (int dx = 0; dx < width; ++dx) {
          full = full && cells.contains({y + depth, x + dx});
        }
        if (!full) {
          break;
        }
      }
      for (int dy = 0; dy < depth; ++dy) {
        for (int dx = 0; dx < width; ++dx) {
          cells.erase({y + dy, x + dx});
        }
      }
      AddBlock(result, floor.id, {x, y, z}, {width, depth, 1});
    }
  }
}

}  // namespace

std::expected<station::Grid, std::string> GraphGrid(const Graph& graph) {
  if (graph.frames.size() > 1) {
    return std::unexpected("the graph blueprint builder supports one frame");
  }
  if (graph.frames.empty()) {
    return station::Grid {};
  }
  const auto& frame = graph.frames.front();
  const Eigen::Vector3d cells = Eigen::Map<const Eigen::Vector3d>(frame.origin.data()) / station::kCellSize;
  const Eigen::Vector3d rounded = cells.array().round();
  constexpr double kGridOriginToleranceCells = 1e-6;
  if (!cells.allFinite() || (cells - rounded).cwiseAbs().maxCoeff() > kGridOriginToleranceCells ||
      rounded.minCoeff() < std::numeric_limits<int>::min() || rounded.maxCoeff() > std::numeric_limits<int>::max()) {
    return std::unexpected("the frame origin must be on the station cell grid");
  }
  const auto& q = frame.rotation;
  const Eigen::Quaterniond rotation(q[0], q[1], q[2], q[3]);
  if (!rotation.coeffs().allFinite() || std::abs(rotation.squaredNorm() - 1.) > z13::math::kEpsilon) {
    return std::unexpected("the frame rotation must be a unit quaternion");
  }
  const Eigen::Matrix3d r = rotation.normalized().toRotationMatrix();
  const double horizontal = std::hypot(r(0, 0), r(1, 0));
  constexpr double kGimbalTolerance = 1e-10;
  const bool vertical = horizontal <= kGimbalTolerance;
  return station::Grid {
      .origin = rounded.cast<int>(),
      .yaw_degrees = static_cast<float>(math::ToDegrees(std::atan2(vertical ? -r(0, 1) : r(1, 0),
                                                                 vertical ? r(1, 1) : r(0, 0)))),
      .pitch_degrees = static_cast<float>(math::ToDegrees(std::atan2(r(2, 0), horizontal))),
      .roll_degrees = vertical ? 0.f : static_cast<float>(math::ToDegrees(std::atan2(r(2, 1), r(2, 2))))};
}

std::expected<BlueprintGridPart, std::string> BuildGraphBlueprint(
    const Graph& graph, const PropertySchema& schema, const building::primitives::Palette& palette) {
  const auto grid = GraphGrid(graph);
  if (!grid) {
    return std::unexpected(grid.error());
  }

  const auto floor = palette.Find("Floor");
  const auto lamp = palette.Find("Lamp");
  const auto spawn = palette.Find("SpawnPoint");
  if (!floor || !lamp || !spawn) {
    return std::unexpected("the station palette needs Floor, Lamp and SpawnPoint");
  }

  std::vector<std::array<Side, 4>> walls;
  for (const Node& node : graph.nodes) {
    if (node.box.size.minCoeff() < kMinRoomCells || node.box.size.maxCoeff() > palette.max_size_cells ||
        node.box.origin.maxCoeff() > std::numeric_limits<int>::max() - palette.max_size_cells - 42) {
      return std::unexpected(std::format("room '{}' has unsupported bounds", node.id));
    }
    if (auto checked = CheckProperties(schema.node, node.properties); !checked) {
      return std::unexpected(checked.error());
    }
    const int height = HeightOf(node, schema);
    walls.push_back({MakeSide(node, 0, false, height), MakeSide(node, 0, true, height),
                     MakeSide(node, 1, false, height), MakeSide(node, 1, true, height)});
  }
  if (auto problems = Problems(graph, schema); !problems.empty()) {
    return std::unexpected(problems.front().message);
  }

  std::map<std::pair<std::size_t, std::size_t>, Side*> shared_sides;
  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    for (std::size_t j = i + 1; j < graph.nodes.size(); ++j) {
      const Node& a = graph.nodes[i];
      const Node& b = graph.nodes[j];
      const auto shared = SharedWall(a, b, schema);
      if (!shared) {
        continue;
      }
      const int axis = Overlap(Along(a.box, 0), Along(b.box, 0))->Length() == 1 ? 1 : 0;
      const bool a_lower = a.box.origin[1 - axis] < b.box.origin[1 - axis];
      Side* first = &walls[i][2 * axis + a_lower];
      Side* second = &walls[j][2 * axis + !a_lower];
      const Span first_run = Inner(a.box, axis);
      const Span second_run = Inner(b.box, axis);
      if (!Contains(first_run, second_run) && !Contains(second_run, first_run)) {
        return std::unexpected(std::format("rooms '{}' and '{}' share only part of both sides", a.id, b.id));
      }
      if (!Contains(first_run, second_run) ||
          (first_run.Length() == second_run.Length() && first->wall.stick_a.length < second->wall.stick_a.length)) {
        std::swap(first, second);
      }
      first->wall.stick_a.length = std::max(first->wall.stick_a.length, second->wall.stick_a.length);
      first->wall.stick_b.length = first->wall.stick_a.length;
      second->hidden = true;
      shared_sides.emplace(std::pair{i, j}, first);
    }
  }

  for (const Edge& edge : graph.edges) {
    const auto from = FindNode(graph, edge.from);
    const auto to = FindNode(graph, edge.to);
    if (!from || !to) {
      return std::unexpected(std::format("passage '{}' has unknown room", edge.id));
    }
    const auto owner = shared_sides.find(std::minmax(*from, *to));
    if (owner == shared_sides.end() || owner->second->hidden) {
      return std::unexpected(std::format("passage '{}' has no shared wall", edge.id));
    }
    if (auto checked = CheckProperties(schema.edge, edge.properties); !checked) {
      return std::unexpected(checked.error());
    }
    Side& side = *owner->second;
    const auto values = WithDefaults(schema.edge, edge.properties);
    const auto& kind = std::get<std::string>(values.at("kind"));
    const Span stretch = *Overlap(Inner(graph.nodes[*from].box, side.along), Inner(graph.nodes[*to].box, side.along));
    const int width = std::get<int>(values.at("width"));
    constexpr int kSideMargin = building::primitives::kMinSideSteps;
    if (width + 2 * kSideMargin > stretch.Length()) {
      return std::unexpected(std::format("opening '{}' is {} cells wide and needs {} cells of shared wall", edge.id,
                                         width, width + 2 * kSideMargin));
    }
    const int offset = stretch.low + (stretch.Length() - width) / 2 - side.wall.node_a[side.along];
    const WallOpening opening {.kind = kind == "Window" ? OpeningKind::kWindow :
                                       kind == "Door" ? OpeningKind::kDoor : OpeningKind::kPassage,
                               .offset = offset, .width = width, .sill = kind == "Window" ? 4 : 0,
                               .height = kind == "Window" ? 5 : 10};
    for (const auto& other : side.openings) {
      if (Overlap({opening.offset - kSideMargin, opening.offset + opening.width + kSideMargin},
                  {other.offset - kSideMargin, other.offset + other.width + kSideMargin})) {
        return std::unexpected(std::format("passage '{}' overlaps another opening", edge.id));
      }
    }
    side.openings.push_back(opening);
  }

  BlueprintGridPart result {.grid = *grid};
  Slabs floors;
  Slabs ceilings;
  for (const Node& node : graph.nodes) {
    const int z = node.box.origin.z();
    const int height = HeightOf(node, schema);
    const auto values = WithDefaults(schema.node, node.properties);
    const Span xs = Along(node.box, 0);
    const Span ys = Along(node.box, 1);
    for (int y = ys.low; y < ys.high; ++y) {
      for (int x = xs.low; x < xs.high; ++x) {
        floors[z].emplace(y, x);
        if (std::get<bool>(values.at("ceiling"))) {
          ceilings[z + height + 1].emplace(y, x);
        }
      }
    }
    if (std::get<bool>(values.at("lamp"))) {
      const auto lamps = AddLamps(result, node, height, std::get<int>(values.at("lamp_count")), lamp->get());
      if (!lamps) {
        return std::unexpected(lamps.error());
      }
    }
    if (std::get<bool>(values.at("spawn"))) {
      const Eigen::Vector2i center = node.box.origin.head<2>() + node.box.size / 2;
      AddBlock(result, spawn->get().id, {center.x() - 2, center.y() - 2, z + 1}, {4, 4, 1});
    }
  }

  for (auto& room : walls) {
    for (Side& side : room) {
      if (side.hidden) {
        continue;
      }
      const WallGeometry& wall = side.wall;
      const int across = wall.node_a[1 - side.along] + std::min(0, wall.thickness);
      for (auto layer = ceilings.lower_bound(wall.node_a.z());
           layer != ceilings.end() && layer->first < wall.node_a.z() + wall.stick_a.length; ++layer) {
        for (int along = wall.node_a[side.along]; along < wall.node_b[side.along]; ++along) {
          layer->second.erase(side.along == 0 ? Cell{across, along} : Cell{along, across});
        }
      }
      AddWall(result, side);
    }
  }
  AddSlabs(result, std::move(floors), floor->get());
  AddSlabs(result, std::move(ceilings), floor->get());
  return result;
}

}  // namespace z13::editor::graph
