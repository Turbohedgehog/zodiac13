// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "graph_room_inserts.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <numbers>

#include <primitives/palette.h>
#include <primitives/panel_prism.h>
#include <primitives/triangle_panel.h>

namespace z13::editor::graph {
using namespace building::primitives;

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
      if (!primitive || orientation < 0 || orientation > static_cast<int>(station::Orientation::kFaceNegZUpNegY) ||
          (size.array() <= 0).any() || size.maxCoeff() > palette.max_size_cells) {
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

std::expected<RoomFeatureOutput, std::string> BuildRoomFeatures(const Node& room, int height, const Palette& palette) {
  RoomFeatureOutput result;
  if (auto valid = ValidateRoomFeatures(room, height); !valid) {
    return std::unexpected(valid.error());
  }
  if (!room.features) {
    return result;
  }
  const auto& f = *room.features;
  if (auto inserted = AppendWallInsertBlocks(room, palette, station::kMainGrid, result.blocks); !inserted) {
    return std::unexpected(inserted.error());
  }
  if (f.twist) {
    const auto& twist = *f.twist;
    const auto& o = room.box.origin;
    const auto& size = room.box.size;
    const int start = o.x() + 1, end = o.x() + size.x() - 1;
    const int bottom = o.z() + 1, top = bottom + height;
    for (int sy : {1, -1}) {
      const int y = sy > 0 ? o.y() + 1 : o.y() + size.y() - 1;
      for (int sz : {1, -1}) {
        const int z = sz > 0 ? bottom : top;
        for (int x = start + 1; x < end - 1; x += twist.panel_run) {
          const int next = std::min(x + twist.panel_run, end - 1);
          Eigen::Vector3i a{x, y + sy * twist.chamfer, z + sz};
          Eigen::Vector3i b{next, a.y(), a.z()};
          Eigen::Vector3i c{next, y + sy, z + sz * twist.chamfer};
          Eigen::Vector3i d{x, c.y(), c.z()};
          if (sy != sz) {
            std::swap(a, d);
            std::swap(b, c);
          }
          for (const Triangle& triangle : {Triangle{a, b, c}, Triangle{a, c, d}}) {
            auto block = OutwardTriangleBlock(triangle, palette);
            if (!block) {
              return std::unexpected(block.error());
            }
            result.blocks.push_back(*block);
          }
        }
      }
    }
    const double cell = station::kCellSize;
    const auto station_at = [&](int i) {
      return static_cast<int>(std::nearbyint(start + double(i) * (end - start) / twist.steps));
    };
    for (int i = 0; i <= twist.steps; ++i) {
      const int low = i ? station_at(i - 1) : o.x();
      const int high = i < twist.steps ? station_at(i + 1) : o.x() + size.x();
      const double angle = 2 * std::numbers::pi * i / twist.steps;
      BlueprintGravityZone zone;
      zone.zone.gravity = {0, twist.gravity * std::sin(angle), -twist.gravity * std::cos(angle)};
      zone.zone.origin.z() = o.z() * cell;
      zone.zone.height = (height + 2) * cell;
      zone.zone.transition_width = (high - low) * cell / 2;
      zone.footprint = {{low * cell, o.y() * cell}, {high * cell, o.y() * cell},
                        {high * cell, (o.y() + size.y()) * cell}, {low * cell, (o.y() + size.y()) * cell}};
      result.gravity_zones.push_back(std::move(zone));
    }
  }
  return result;
}

}  // namespace z13::editor::graph
