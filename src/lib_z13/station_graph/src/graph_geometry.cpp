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

#include "station_graph/graph_geometry.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include <lib_core/utils/math.h>
#include <z13/components/station/block_spec.h>

namespace z13::editor::graph {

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

namespace {

// The floor slab and the ceiling slab around a room's free height.
constexpr int kSlabsCells = 2;

// Between the wall rings of the room.
Span Inside(const RoomBox& box, int axis) {
  const Span whole = Along(box, axis);
  return {.low = whole.low + 1, .high = whole.high - 1};
}

// The wall across `axis` the boxes share, if they meet by one cell along it.
std::optional<CellBox> WallAcross(const RoomBox& a, const RoomBox& b, int axis, int height) {
  const int other = 1 - axis;
  const auto touching = Overlap(Along(a, axis), Along(b, axis));
  const auto stretch = Overlap(Inside(a, other), Inside(b, other));
  if (!touching || touching->Length() != 1 || !stretch) {
    return std::nullopt;
  }
  CellBox wall {.extent = Eigen::Vector3i::Ones()};
  wall.min[axis] = touching->low;
  wall.min[other] = stretch->low;
  wall.extent[other] = stretch->Length();
  wall.min.z() = a.origin.z();
  wall.extent.z() = height + kSlabsCells;
  return wall;
}

}  // namespace

std::optional<Span> Overlap(const Span& a, const Span& b) {
  const Span common {.low = std::max(a.low, b.low), .high = std::min(a.high, b.high)};
  if (common.Length() <= 0) {
    return std::nullopt;
  }
  return common;
}

Span Along(const RoomBox& box, int axis) {
  return {.low = box.origin[axis], .high = box.origin[axis] + box.size[axis]};
}

int HeightOf(const Node& node, const PropertySchema& schema) {
  const PropertyMap values = WithDefaults(schema.node, node.properties);
  const auto height = values.find(std::string(kHeightProperty));
  return height != values.end() ? std::get<int>(height->second) : 0;
}

bool HasProfileRoute(const Node& node) {
  return node.features && node.features->gravity_route && node.features->gravity_route->profile;
}

bool CanEditRoomProfile(const Node& node) {
  return HasProfileRoute(node) || !node.features || (!node.features->panels && !node.features->gravity_route);
}

Route StraightRoomRoute(const Node& node, const PropertySchema& schema) {
  constexpr double cell = station::kCellSize;
  constexpr int kWallCells = 2;
  const double width = (node.box.size.y() - kWallCells) * cell;
  const double height = HeightOf(node, schema) * cell;
  const double y = node.box.size.y() * cell / 2.;
  const double z = cell + height / 2.;
  const std::string start = node.id + "-start";
  const std::string end = node.id + "-end";
  using Point = ProfileCoordinates;
  const std::vector rectangle {Point {-0.5, -0.5}, Point {0.5, -0.5}, Point {0.5, 0.5}, Point {-0.5, 0.5}};
  const auto& outline = node.features && node.features->straight_profile ? *node.features->straight_profile : rectangle;
  Eigen::Vector2d size {width, height};
  if (node.features && node.features->straight_profile_size) {
    size = Eigen::Map<const Eigen::Vector2d>(node.features->straight_profile_size->data());
  }
  return {.id = node.id, .name = node.name,
          .nodes = {{.id = start, .position = {cell, y, z}},
                    {.id = end, .position = {(node.box.size.x() - 1) * cell, y, z}}},
          .links = {{.from = start, .to = end}}, .profile_width = size.x(), .profile_height = size.y(), .profile = outline};
}

CellBox CellsOfRoom(const Node& node, const PropertySchema& schema) {
  return {.min = node.box.origin,
          .extent = {node.box.size.x(), node.box.size.y(), HeightOf(node, schema) + kSlabsCells}};
}

std::optional<CellBox> SharedWall(const Node& a, const Node& b, const PropertySchema& schema) {
  if (a.box.origin.z() != b.box.origin.z()) {
    return std::nullopt;
  }
  const int height = std::max(HeightOf(a, schema), HeightOf(b, schema));
  for (const int axis : {0, 1}) {
    if (const auto wall = WallAcross(a.box, b.box, axis, height)) {
      return wall;
    }
  }
  return std::nullopt;
}

}  // namespace z13::editor::graph
