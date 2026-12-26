// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "graph_room_inserts.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

#include <graph_frames/gravity_field.h>
#include <lib_core/utils/math.h>
#include <primitives/palette.h>
#include <primitives/panel_prism.h>
#include <primitives/triangle_panel.h>

namespace z13::editor::graph {
using namespace building::primitives;
namespace {

bool IsValidInsertBlock(int orientation, const Eigen::Vector3i& size, int max_cells) {
  return orientation >= 0 && orientation <= static_cast<int>(station::Orientation::kFaceNegZUpNegY) &&
         (size.array() > 0).all() && size.maxCoeff() <= max_cells;
}

bool HasGravityOnRoomAxis(const RouteNode& node, const std::array<double, 3>& first, int axis, double length) {
  const Eigen::Map<const Eigen::Vector3d> position(node.position.data());
  const int across = 1 - axis;
  return position.allFinite() && node.gravity && Eigen::Map<const Eigen::Vector3d>(node.gravity->data()).allFinite() &&
         position[axis] > 0 && position[axis] < length &&
         std::abs(position[across] - first[across]) <= math::kEpsilon &&
         std::abs(position.z() - first[2]) <= math::kEpsilon;
}

bool FollowsPreviousNode(const Route& route, std::size_t index, int axis) {
  if (index == 0) {
    return true;
  }
  const auto& prev = route.nodes[index - 1];
  const auto& node = route.nodes[index];
  const auto& link = route.links[index - 1];
  return prev.position[axis] < node.position[axis] && link.from == prev.id && link.to == node.id;
}

}  // namespace

std::expected<void, std::string> AppendWallInsertBlocks(const Node& room, const Palette& palette,
                                                       station::GridId grid, std::vector<station::Block>& output) {
  if (!room.features) {
    return {};
  }
  for (const auto& insert : room.features->wall_inserts) {
    if (!insert.blocks) {
      continue;
    }
    for (const auto& block : *insert.blocks) {
      const auto primitive = palette.Find(block.primitive);
      const Eigen::Vector3i size = Eigen::Map<const Eigen::Vector3i>(block.size.data());
      const int orientation = block.orientation.value_or(0);
      if (!primitive || !IsValidInsertBlock(orientation, size, palette.max_size_cells)) {
        return std::unexpected(std::format("room '{}' has an invalid wall insert block '{}'", room.id, block.primitive));
      }
      const Eigen::Matrix<std::int64_t, 3, 1> cell =
          room.box.origin.cast<std::int64_t>() + Eigen::Map<const Eigen::Vector3i>(block.cell.data()).cast<std::int64_t>();
      if (cell.minCoeff() < std::numeric_limits<int>::min() ||
          cell.maxCoeff() > std::numeric_limits<int>::max() - size.maxCoeff()) {
        return std::unexpected(std::format("room '{}' has a wall insert block outside the cell grid", room.id));
      }
      output.push_back({.spec = {.type_id = primitive->get().id, .size = size,
                                 .orientation = static_cast<station::Orientation>(orientation)},
                        .cell = cell.cast<int>(), .grid = grid});
    }
  }
  return {};
}

std::expected<void, std::string> AppendRoomPanels(
    const Node& room, int height, const Palette& palette, BlueprintGridPart& part) {
  if (!room.features || !room.features->panels) {
    return {};
  }
  const Eigen::Vector3i extent {room.box.size.x(), room.box.size.y(), height + 2};
  for (const auto& panel : *room.features->panels) {
    std::array<Eigen::Vector3i, 4> corners;
    for (std::size_t i = 0; i < corners.size(); ++i) {
      const Eigen::Map<const Eigen::Vector3i> local(panel[i].data());
      if ((local.array() < 0).any() || (local.array() > extent.array()).any()) {
        return std::unexpected(std::format("room '{}' has a panel corner outside the room", room.id));
      }
      corners[i] = room.box.origin + local;
    }
    const auto& [a, b, c, d] = corners;
    for (const Triangle& triangle : {Triangle{a, b, c}, Triangle{a, c, d}}) {
      auto block = OutwardTriangleBlock(triangle, palette);
      if (!block) {
        return std::unexpected(std::format("room '{}' has an invalid panel: {}", room.id, block.error()));
      }
      block->grid = part.grid.id;
      part.blocks.push_back(*block);
    }
  }
  return {};
}

std::expected<void, std::string> AppendRoomGravity(
    const Node& room, int height, std::vector<BlueprintGravityZone>& output) {
  if (!room.features || !room.features->gravity_route) {
    return {};
  }
  const auto& route = *room.features->gravity_route;
  if (route.nodes.size() < 2 || route.links.size() != route.nodes.size() - 1) {
    return std::unexpected(std::format("room '{}' needs an open chain of gravity nodes", room.id));
  }
  const auto& first = route.nodes.front().position;
  const auto& last = route.nodes.back().position;
  const int axis = std::abs(first[0] - last[0]) <= math::kEpsilon ? 1 : 0;
  const double cell = station::kCellSize;
  const Eigen::Vector3d origin = room.box.origin.cast<double>() * cell;
  const Eigen::Vector2d extent = room.box.size.cast<double>() * cell;
  std::set<std::string_view> ids;
  for (std::size_t i = 0; i < route.nodes.size(); ++i) {
    const auto& node = route.nodes[i];
    const bool unique_id = !node.id.empty() && ids.insert(node.id).second;
    if (!unique_id || !HasGravityOnRoomAxis(node, first, axis, extent[axis]) || !FollowsPreviousNode(route, i, axis)) {
      return std::unexpected(std::format("room '{}' needs ordered gravity nodes along a room axis", room.id));
    }
    if (i > 0 && !graph_frames::ValidGravityPair(Eigen::Map<const Eigen::Vector3d>(route.nodes[i - 1].gravity->data()),
                                                Eigen::Map<const Eigen::Vector3d>(node.gravity->data()))) {
      return std::unexpected(std::format("room '{}' needs an intermediate gravity node between '{}' and '{}'",
                                         room.id, route.nodes[i - 1].id, node.id));
    }
  }
  if (output.size() >= std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected("too many gravity zones for a route ID");
  }
  const auto route_id = static_cast<std::uint32_t>(output.size() + 1);
  for (std::size_t i = 0; i < route.nodes.size(); ++i) {
    const double low = i > 0 ? route.nodes[i - 1].position[axis] : 0.;
    const double high = i + 1 < route.nodes.size() ? route.nodes[i + 1].position[axis] : extent[axis];
    Eigen::Vector2d min = origin.head<2>();
    Eigen::Vector2d max = min + extent;
    min[axis] += low;
    max[axis] = origin[axis] + high;
    BlueprintGravityZone zone;
    zone.zone.gravity = Eigen::Map<const Eigen::Vector3d>(route.nodes[i].gravity->data());
    zone.zone.gravity_route = route_id;
    zone.zone.gravity_sample_position = origin + Eigen::Map<const Eigen::Vector3d>(route.nodes[i].position.data());
    zone.zone.origin.z() = origin.z();
    zone.zone.height = (height + 2) * cell;
    zone.zone.transition_width = (high - low) / 2;
    zone.footprint = {{min.x(), min.y()}, {max.x(), min.y()}, {max.x(), max.y()}, {min.x(), max.y()}};
    output.push_back(std::move(zone));
  }
  return {};
}

}  // namespace z13::editor::graph
