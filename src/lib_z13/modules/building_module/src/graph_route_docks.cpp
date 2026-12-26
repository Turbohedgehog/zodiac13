/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *     http://apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "graph_route_docks.h"
#include "graph_route_blueprint.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <span>
#include <cmath>
#include <limits>
#include <numbers>

#include <primitives/palette.h>
#include <z13/components/station/block_spec.h>

namespace z13::editor::graph {
namespace {

constexpr int kDoorSpan = 10;
constexpr int kLeadIn = 3;
constexpr int kRingOverlap = 6;
constexpr int kSlab = 1;
constexpr double kTolerance = 1e-6;

using building::primitives::WallGeometry;

bool CoversHatch(const WallGeometry& wall, int x, int y, int z) {
  return wall.stick_a.axis == station::WallAxis::kZ && wall.node_a.x() == x && wall.node_b.x() == x &&
         wall.node_a.z() == z && wall.node_b.z() == z && wall.node_a.y() < y + kDoorSpan + 1 &&
         wall.node_b.y() > y - 1 && wall.node_a.y() < wall.node_b.y();
}

bool ContinuesHatchWall(const WallGeometry& wall, const WallGeometry& base, int previous_end) {
  return wall.node_a.y() == previous_end && wall.thickness == base.thickness &&
         wall.stick_a == base.stick_a && wall.stick_b == base.stick_b;
}

bool IsGridCoordinate(double value) {
  return std::isfinite(value) && std::abs(value - std::round(value)) <= kTolerance;
}

bool FitsDockGrid(double x, double y, double outer) {
  return IsGridCoordinate(x) && IsGridCoordinate(y) && IsGridCoordinate(outer) &&
         std::abs(x) + std::abs(y) + std::abs(outer) <= std::numeric_limits<int>::max() / 2;
}

bool RoomMeetsDock(const RoomBox& box, int wall_x, int ring_x, int door_y) {
  return wall_x + 1 == ring_x && door_y > box.origin.y() &&
         door_y + kDoorSpan < box.origin.y() + box.size.y() && ring_x > box.origin.x() + kLeadIn;
}

std::expected<int, std::string> AddHatch(
    building::primitives::BlueprintGridPart& part, int x, int y, int z) {
  if (part.walls.size() != part.openings.size()) {
    return std::unexpected("wall openings do not match walls");
  }
  std::vector<size_t> selected;
  for (size_t i = 0; i < part.walls.size(); ++i) {
    const auto& w = part.walls[i];
    if (CoversHatch(w, x, y, z)) {
      selected.push_back(i);
    }
  }
  if (selected.empty()) {
    return std::unexpected("route dock has no wall");
  }
  std::ranges::sort(selected, [&](size_t a, size_t b) {
    return part.walls[a].node_a.y() < part.walls[b].node_a.y();
  });
  const auto base = part.walls[selected.front()];
  const int low = base.node_a.y();
  int high = low;
  std::vector<station::WallOpening> openings;
  for (size_t i : selected) {
    const auto& w = part.walls[i];
    if (!ContinuesHatchWall(w, base, high)) {
      return std::unexpected("route dock crosses incompatible wall pieces");
    }
    high = w.node_b.y();
    for (auto opening : part.openings[i]) {
      opening.offset += w.node_a.y() - low;
      if (opening.offset < y - low + kDoorSpan && y - low < opening.offset + opening.width) {
        return std::unexpected("route dock overlaps an existing opening");
      }
      openings.push_back(opening);
    }
  }
  if (low >= y || high <= y + kDoorSpan || base.stick_a.length < kDoorSpan) {
    return std::unexpected("route dock does not fit its wall");
  }
  openings.push_back({.kind = station::OpeningKind::kPassage, .offset = y - low,
                      .width = kDoorSpan, .height = kDoorSpan});
  std::ranges::sort(openings, {}, &station::WallOpening::offset);
  building::primitives::BlueprintGridPart rebuilt;
  for (size_t i = 0; i < part.walls.size(); ++i) {
    if (std::ranges::find(selected, i) == selected.end()) {
      rebuilt.walls.push_back(part.walls[i]);
      rebuilt.openings.push_back(part.openings[i]);
    }
  }
  constexpr int kMaxWallRun = 32;
  for (int first = 0; first < high - low;) {
    int last = std::min(first + kMaxWallRun, high - low);
    for (const auto& opening : openings) {
      if (opening.offset - 1 < last && last < opening.offset + opening.width + 1) {
        last = opening.offset - 1;
      }
    }
    if (last <= first) {
      return std::unexpected("route dock cannot be split into wall panels");
    }
    auto wall = base;
    wall.node_a.y() = low + first;
    wall.node_b.y() = low + last;
    std::vector<station::WallOpening> local;
    for (auto opening : openings) {
      if (opening.offset >= first && opening.offset + opening.width <= last) {
        opening.offset -= first;
        local.push_back(opening);
      }
    }
    rebuilt.walls.push_back(wall);
    rebuilt.openings.push_back(std::move(local));
    first = last;
  }
  part.walls = std::move(rebuilt.walls);
  part.openings = std::move(rebuilt.openings);
  return base.stick_a.length;
}
void AddTransition(building::primitives::SceneBlueprint& result, const Node& room, int ring_x,
                   int center_y, int outer_cells, int side, int height, double gravity) {
  const double cell = station::kCellSize;
  const int a = std::min(side * room.box.origin.y(), side * (room.box.origin.y() + room.box.size.y()));
  const int b = std::max(side * room.box.origin.y(), side * (room.box.origin.y() + room.box.size.y()));
  const int start = room.box.origin.x();
  const int lead = start + kLeadIn;
  const double width = (ring_x - lead) * cell / 2;
  const auto zone = [&](std::span<const Eigen::Vector2d> outline, Eigen::Vector3d pull) {
    building::primitives::BlueprintGravityZone entry;
    entry.zone.origin.z() = room.box.origin.z() * cell;
    entry.zone.height = (height + 2 * kSlab) * cell;
    entry.zone.transition_width = width;
    entry.zone.gravity = pull;
    for (const auto& p : outline) {
      entry.footprint.emplace_back(p.x() * cell, side * p.y() * cell);
    }
    result.gravity.push_back(std::move(entry));
  };
  const std::array<Eigen::Vector2d, 4> down {{{double(start), double(a)}, {double(ring_x), double(a)},
                                            {double(ring_x), double(b)}, {double(start), double(b)}}};
  const std::array<Eigen::Vector2d, 5> turn {{{double(lead), double(a)}, {double(ring_x + kRingOverlap), double(a)},
                                            {double(ring_x + kRingOverlap), double(side * center_y + outer_cells)},
                                            {double(ring_x), double(b)}, {double(lead), double(b)}}};
  zone(down, {0, 0, -gravity});
  zone(turn, {0, side * gravity, 0});
}

}  // namespace

z13::Status AppendRouteDocks(
    const Graph& graph, building::primitives::SceneBlueprint& scene,
    const building::primitives::Palette& palette, station::GridId first_grid) {
  if (graph.routes.empty()) {
    return {};
  }
  if (first_grid == station::kMainGrid ||
      graph.routes.size() > std::numeric_limits<station::GridId>::max() - first_grid) {
    return std::unexpected("invalid route grid id");
  }
  const auto door = palette.Find("WallDoor");
  if (!graph.routes.empty() && !door) {
    return std::unexpected("the station palette needs WallDoor");
  }
  building::primitives::SceneBlueprint result {.main = scene.main};
  auto& edited = result.main;
  const double cell = station::kCellSize;
  for (std::size_t ci = 0; ci < graph.routes.size(); ++ci) {
    const auto& route = graph.routes[ci];
    const auto center_value = RouteCenter(route);
    if (!center_value) {
      return std::unexpected("route docks require a closed planar route");
    }
    const Eigen::Vector3d center = *center_value;
    const auto first = PoseOf(route.nodes.front());
    const Eigen::Vector3d axis = first.orientation.col(2);
    const double radius = (first.position - center).norm();
    if ((axis - Eigen::Vector3d::UnitX()).norm() > kTolerance) {
      return std::unexpected("route docks require a positive X axis");
    }
    const double x_cell = (center.x() - route.profile_width / 2) / cell;
    const double y_cell = center.y() / cell;
    const double outer = (radius + route.profile_height / 2) / cell;
    if (!FitsDockGrid(x_cell, y_cell, outer)) {
      return std::unexpected("route dock dimensions must be on the grid");
    }
    const int ring_x = static_cast<int>(std::round(x_cell));
    const int center_y = static_cast<int>(std::round(y_cell));
    const int outer_cells = static_cast<int>(std::round(outer));
    const auto grid_id = first_grid + static_cast<station::GridId>(ci);
    std::vector<RouteClip> clips;
    for (const auto& connection : route.links) {
      auto room_index = FindNode(graph, connection.from);
      auto node = std::ranges::find(route.nodes, connection.to, &RouteNode::id);
      if (!room_index || node == route.nodes.end()) {
        room_index = FindNode(graph, connection.to);
        node = std::ranges::find(route.nodes, connection.from, &RouteNode::id);
      }
      if (!room_index || node == route.nodes.end()) {
        continue;
      }
      const auto& room = graph.nodes[*room_index];
      const Eigen::Vector3d radial = PoseOf(*node).orientation.col(0);
      if (std::abs(std::abs(radial.y()) - 1) > kTolerance) {
        return std::unexpected("route docks must meet the lateral cardinal points");
      }
      const int side = radial.y() > 0 ? 1 : -1;
      const int wall_x = room.box.origin.x() + room.box.size.x() - 1;
      const int door_y = center_y + (side > 0 ? outer_cells - kDoorSpan : -outer_cells);
      const int door_z = room.box.origin.z() + kSlab;
      if (!RoomMeetsDock(room.box, wall_x, ring_x, door_y)) {
        return std::unexpected(std::format("room '{}' does not meet its route dock", room.id));
      }
      const auto hatch = AddHatch(edited, wall_x, door_y, door_z);
      if (!hatch) {
        return std::unexpected(std::format("room '{}': {}", room.id, hatch.error()));
      }
      const int height = *hatch;
      // The dock uses the door with the lower name as the lead. Number the main-grid doors first.
      edited.blocks.insert(edited.blocks.begin(),
                            station::Block {.spec = {.type_id = door->get().id, .size = {kDoorSpan, kDoorSpan, 1},
                                                     .orientation = station::Orientation::kFacePosYUpPosX},
                                            .cell = {wall_x, door_y, door_z}, .grid = edited.grid.id});
      clips.push_back({.origin = {door_y, door_z}, .size = {kDoorSpan, kDoorSpan}});
      result.docks.push_back({.a = {.grid = edited.grid.id, .cell = {wall_x - 1, door_y + kDoorSpan / 2,
                                                                 door_z + kDoorSpan / 2}},
                              .b = {.grid = grid_id, .cell = {ring_x + kSlab, door_y + kDoorSpan / 2,
                                                              door_z + kDoorSpan / 2}}});
      const double gravity = node->gravity ? Eigen::Map<const Eigen::Vector3d>(node->gravity->data()).norm() : 0.;
      AddTransition(result, room, ring_x, center_y, outer_cells, side, height, gravity);
    }
    if (auto shell = AppendRouteShell(route, clips, palette, result, grid_id); !shell) {
      return std::unexpected(shell.error());
    }
    auto& shell = result.grids.back();
    for (size_t i = 0; i < clips.size(); ++i) {
      const auto& clip = clips[i];
      const int side = clip.origin.x() >= center_y ? 1 : -1;
      shell.blocks.push_back({.spec = {.type_id = door->get().id, .size = {kDoorSpan, kDoorSpan, 1},
                                            .orientation = side > 0 ? station::Orientation::kFacePosZUpPosX
                                                                    : station::Orientation::kFaceNegZUpPosX},
                                    .cell = {ring_x, clip.origin.x(), clip.origin.y()}, .grid = grid_id});
    }
  }
  scene.main = std::move(result.main);
  scene.grids.insert(scene.grids.end(), std::make_move_iterator(result.grids.begin()),
                     std::make_move_iterator(result.grids.end()));
  scene.docks.insert(scene.docks.end(), result.docks.begin(), result.docks.end());
  scene.gravity.insert(scene.gravity.end(), std::make_move_iterator(result.gravity.begin()),
                       std::make_move_iterator(result.gravity.end()));
  return {};
}

}  // namespace z13::editor::graph