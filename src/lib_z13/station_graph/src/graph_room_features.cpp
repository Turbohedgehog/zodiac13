// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "station_graph/graph_room_features.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace z13::editor::graph {
namespace {

constexpr int kWallMargin = 1;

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
                        .width = width, .sill = 0, .height = kFeatureDoorHeight});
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
      f.airlock->width > room.box.size[1 - f.airlock->axis] - 4 || height < kFeatureDoorHeight ||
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

}  // namespace z13::editor::graph
