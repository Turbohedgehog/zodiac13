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

#include "station_graph/graph_circle_docks.h"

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

std::expected<int, std::string> AddHatch(
    building::primitives::BlueprintGridPart& part, int x, int y, int z) {
  if (part.walls.size() != part.openings.size()) {
    return std::unexpected("wall openings do not match walls");
  }
  std::vector<size_t> selected;
  for (size_t i = 0; i < part.walls.size(); ++i) {
    const auto& w = part.walls[i];
    if (w.stick_a.axis == station::WallAxis::kZ && w.node_a.x() == x && w.node_b.x() == x &&
        w.node_a.z() == z && w.node_b.z() == z && w.node_a.y() < y + kDoorSpan + 1 &&
        w.node_b.y() > y - 1 && w.node_a.y() < w.node_b.y()) {
      selected.push_back(i);
    }
  }
  if (selected.empty()) {
    return std::unexpected("circle dock has no wall");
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
    if (w.node_a.y() != high || w.thickness != base.thickness ||
        w.stick_a != base.stick_a || w.stick_b != base.stick_b) {
      return std::unexpected("circle dock crosses incompatible wall pieces");
    }
    high = w.node_b.y();
    for (auto opening : part.openings[i]) {
      opening.offset += w.node_a.y() - low;
      if (opening.offset < y - low + kDoorSpan && y - low < opening.offset + opening.width) {
        return std::unexpected("circle dock overlaps an existing opening");
      }
      openings.push_back(opening);
    }
  }
  if (low >= y || high <= y + kDoorSpan || base.stick_a.length < kDoorSpan) {
    return std::unexpected("circle dock does not fit its wall");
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
      return std::unexpected("circle dock cannot be split into wall panels");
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
void AddTransition(CircleDocks& result, const Node& room, int ring_x,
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

std::expected<CircleDocks, std::string> BuildCircleDocks(
    const Graph& graph, building::primitives::BlueprintGridPart& main,
    const building::primitives::Palette& palette, station::GridId first_grid) {
  if (first_grid == station::kMainGrid ||
      graph.circles.size() > std::numeric_limits<station::GridId>::max() - first_grid) {
    return std::unexpected("invalid circle grid id");
  }
  const auto door = palette.Find("WallDoor");
  if (!graph.circles.empty() && !door) {
    return std::unexpected("the station palette needs WallDoor");
  }
  auto edited = main;
  CircleDocks result;
  const double cell = station::kCellSize;
  for (size_t ci = 0; ci < graph.circles.size(); ++ci) {
    const auto& circle = graph.circles[ci];
    // The dock construction uses the two lateral cardinal points of an X-axis ring.
    if (circle.axis != std::array<double, 3>{1, 0, 0} || circle.samples <= 0) {
      return std::unexpected("circle docks require a positive X axis");
    }
    const double x_cell = (circle.center[0] - circle.profile_width / 2) / cell;
    const double y_cell = circle.center[1] / cell;
    const double outer = (circle.radius + circle.profile_height / 2) / cell;
    if (!std::isfinite(x_cell) || !std::isfinite(y_cell) || !std::isfinite(outer) ||
        std::abs(x_cell - std::round(x_cell)) > kTolerance ||
        std::abs(y_cell - std::round(y_cell)) > kTolerance ||
        std::abs(outer - std::round(outer)) > kTolerance ||
        std::abs(x_cell) + std::abs(y_cell) + std::abs(outer) > std::numeric_limits<int>::max() / 2) {
      return std::unexpected("circle dock dimensions must be on the grid");
    }
    const int ring_x = static_cast<int>(std::round(x_cell));
    const int center_y = static_cast<int>(std::round(y_cell));
    const int outer_cells = static_cast<int>(std::round(outer));
    const auto grid_id = first_grid + static_cast<station::GridId>(ci);
    std::vector<CircleClip> clips;
    for (const auto& connection : circle.connections) {
      const auto room_index = FindNode(graph, connection.room);
      if (!room_index || connection.sample < 0 || connection.sample >= circle.samples) {
        return std::unexpected("invalid circle connection");
      }
      const auto& room = graph.nodes[*room_index];
      const double angle = 2 * std::numbers::pi * connection.sample / circle.samples;
      const Eigen::Vector3d axis {circle.axis[0], circle.axis[1], circle.axis[2]};
      const Eigen::Vector3d start {circle.radial_start[0], circle.radial_start[1], circle.radial_start[2]};
      const Eigen::Vector3d radial = std::cos(angle) * start + std::sin(angle) * axis.cross(start);
      if (std::abs(std::abs(radial.y()) - 1) > kTolerance) {
        return std::unexpected("circle docks must meet the lateral cardinal points");
      }
      const int side = radial.y() > 0 ? 1 : -1;
      const int wall_x = room.box.origin.x() + room.box.size.x() - 1;
      const int door_y = center_y + (side > 0 ? outer_cells - kDoorSpan : -outer_cells);
      const int door_z = room.box.origin.z() + kSlab;
      if (wall_x + 1 != ring_x || door_y <= room.box.origin.y() ||
          door_y + kDoorSpan >= room.box.origin.y() + room.box.size.y() ||
          ring_x <= room.box.origin.x() + kLeadIn) {
        return std::unexpected(std::format("room '{}' does not meet its circle dock", room.id));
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
      AddTransition(result, room, ring_x, center_y, outer_cells, side, height, circle.gravity);
    }
    auto shell = BuildCircleBlueprint(circle, clips, palette);
    if (!shell) {
      return std::unexpected(shell.error());
    }
    shell->part.grid.id = grid_id;
    for (auto& block : shell->part.blocks) {
      block.grid = grid_id;
    }
    for (size_t i = 0; i < clips.size(); ++i) {
      const auto& clip = clips[i];
      const int side = clip.origin.x() >= center_y ? 1 : -1;
      shell->part.blocks.push_back({.spec = {.type_id = door->get().id, .size = {kDoorSpan, kDoorSpan, 1},
                                            .orientation = side > 0 ? station::Orientation::kFacePosZUpPosX
                                                                    : station::Orientation::kFaceNegZUpPosX},
                                    .cell = {ring_x, clip.origin.x(), clip.origin.y()}, .grid = grid_id});
    }
    result.grids.push_back(std::move(shell->part));
    result.gravity.insert(result.gravity.end(), std::make_move_iterator(shell->gravity.begin()),
                          std::make_move_iterator(shell->gravity.end()));
  }
  main = std::move(edited);
  return result;
}

}  // namespace z13::editor::graph