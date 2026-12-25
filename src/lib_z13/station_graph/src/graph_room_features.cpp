// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "station_graph/graph_room_features.h"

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
constexpr int kDoorHeight = 10;
constexpr int kWallMargin = 1;

void AddBlock(RoomFeatureOutput& result, uint32_t id, Eigen::Vector3i cell, Eigen::Vector3i size,
              station::Orientation orientation = {}) {
  result.blocks.push_back({.spec = {.type_id = id, .size = size, .orientation = orientation}, .cell = cell});
}

}  // namespace

std::expected<std::vector<station::WallOpening>, std::string> RoomFeatureOpenings(
    const Node& room, int axis, bool upper, int height) {
  std::vector<station::WallOpening> openings;
  if (!room.features) {
    return openings;
  }
  const auto& features = *room.features;
  if (axis < 0 || axis > 1 || (features.twist && features.twist->panel_run < 6)) {
    return std::unexpected("invalid room feature axis or panel run");
  }
  const int along = 1 - axis;
  const int length = room.box.size[along];
  for (const auto& window : features.windows) {
    if (window.axis == axis && window.side == (upper ? 1 : -1)) {
      openings.push_back({.kind = station::OpeningKind::kWindow, .offset = window.offset - kWallMargin,
                          .width = window.width, .sill = window.sill, .height = window.height});
    }
  }
  if (features.airlock && features.airlock->axis == axis && features.airlock->side == (upper ? 1 : -1)) {
    const int width = features.airlock->width;
    openings.push_back({.kind = station::OpeningKind::kDoor, .offset = (length - width) / 2 - kWallMargin,
                        .width = width, .sill = 0, .height = kDoorHeight});
  }
  if (features.twist && axis == 1) {
    const auto& twist = *features.twist;
    const int end = length - 1;
    for (int start = 1; start < end - 4; start += twist.panel_run) {
      openings.push_back({.kind = station::OpeningKind::kWindow, .offset = start + 1,
                          .width = std::min(start + twist.panel_run, end) - start - 4,
                          .sill = twist.chamfer, .height = height - 2 * twist.chamfer});
    }
  }
  std::ranges::sort(openings, {}, &station::WallOpening::offset);
  int last = 0;
  for (const auto& opening : openings) {
    if (opening.offset <= last || opening.width <= 0 || opening.offset + opening.width >= length - 2 ||
        opening.sill < 0 || opening.height <= 0 || opening.sill + opening.height > height) {
      return std::unexpected(std::format("room '{}' has an invalid feature opening", room.id));
    }
    last = opening.offset + opening.width;
  }
  return openings;
}

std::expected<void, std::string> ValidateRoomFeatures(const Node& room, int height) {
  if (!room.features) {
    return {};
  }
  const auto& f = *room.features;
  const auto valid_side = [](int axis, int side) { return (axis == 0 || axis == 1) && (side == -1 || side == 1); };
  for (const auto& w : f.windows) {
    if (!valid_side(w.axis, w.side) || w.offset < 2 || w.width <= 0 ||
        w.offset > room.box.size[1 - w.axis] - 2 - w.width || w.sill < 0 || w.height <= 0 ||
        w.sill > height - w.height) {
      return std::unexpected(std::format("room '{}' has an invalid window", room.id));
    }
  }
  if (f.airlock && (!valid_side(f.airlock->axis, f.airlock->side) || f.airlock->width <= 0 ||
      f.airlock->width > room.box.size[1 - f.airlock->axis] - 4 || height < kDoorHeight ||
      room.box.size.minCoeff() < 10)) {
    return std::unexpected(std::format("room '{}' has an invalid airlock", room.id));
  }
  if (f.twist && (f.twist->chamfer < 2 || f.twist->chamfer * 2 >= height || f.twist->panel_run < 6 ||
      f.twist->steps < 2 || f.twist->steps > 4096 || !std::isfinite(f.twist->gravity) || f.twist->gravity < 0 ||
      room.box.size.y() < 2 * f.twist->chamfer + 4)) {
    return std::unexpected(std::format("room '{}' has an invalid twist", room.id));
  }
  for (int axis = 0; axis < 2; ++axis) {
    for (bool upper : {false, true}) {
      if (auto openings = RoomFeatureOpenings(room, axis, upper, height); !openings) {
        return std::unexpected(openings.error());
      }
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
      cell = {0, 0, origin.z() + 1 + kDoorHeight};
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
