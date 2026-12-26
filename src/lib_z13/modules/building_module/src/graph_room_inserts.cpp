// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "graph_room_inserts.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

#include <primitives/palette.h>
#include <primitives/panel_prism.h>
#include <primitives/triangle_panel.h>

namespace z13::editor::graph {
namespace {

using namespace building::primitives;

void AddBlock(RoomFeatureOutput& result, uint32_t id, Eigen::Vector3i cell, Eigen::Vector3i size,
              station::Orientation orientation = {}) {
  result.blocks.push_back({.spec = {.type_id = id, .size = size, .orientation = orientation}, .cell = cell});
}

}  // namespace

std::expected<RoomFeatureOutput, std::string> BuildRoomFeatures(const Node& room, int height, const Palette& palette) {
  RoomFeatureOutput result;
  if (auto valid = ValidateRoomFeatures(room, height); !valid) {
    return std::unexpected(valid.error());
  }
  if (!room.features) {
    return result;
  }
  const auto& f = *room.features;
  if (f.airlock) {
    const auto reactor = palette.Find("Reactor");
    const auto controller = palette.Find("AirlockControllerWithoutEqualization");
    const auto hazard = palette.Find("WallHazard");
    if (!reactor || !controller || !hazard) {
      return std::unexpected("airlocks require Reactor, AirlockControllerWithoutEqualization and WallHazard");
    }
    const auto& lock = *f.airlock;
    const int axis = lock.axis;
    const int along = 1 - axis;
    const auto& origin = room.box.origin;
    const auto& size = room.box.size;
    Eigen::Vector3i cell = origin + Eigen::Vector3i{1, 1, 1};
    AddBlock(result, reactor->get().id, cell, {4, 4, 4});
    cell.x() += 4;
    AddBlock(result, controller->get().id, cell, {1, 1, 1});
    const int start = origin[along] + (size[along] - lock.width) / 2;
    const int approach = origin[axis] + (lock.side < 0 ? size[axis] : -1);
    const int inner = origin[axis] + (lock.side < 0 ? 1 : size[axis] - 2);
    for (int location : {approach, inner}) {
      cell = {0, 0, origin.z() + 1 + kFeatureDoorHeight};
      cell[axis] = location;
      cell[along] = start;
      AddBlock(result, hazard->get().id, cell, {lock.width, 1, 2}, axis == 0 ?
          station::Orientation::kFacePosYUpPosZ : station::Orientation::kFacePosXUpPosZ);
    }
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
