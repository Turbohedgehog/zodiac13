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
  for (const auto& insert : features.wall_inserts) {
    if (insert.axis == axis && insert.side == (upper ? 1 : -1)) {
      openings.push_back({.kind = static_cast<station::OpeningKind>(insert.kind), .offset = insert.offset - kWallMargin,
                          .width = insert.width, .sill = insert.sill, .height = insert.height});
    }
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
  for (const auto& insert : f.wall_inserts) {
    if (insert.kind < 0 || insert.kind > static_cast<int>(station::OpeningKind::kPassage) ||
        !valid_side(insert.axis, insert.side) || insert.offset < 2 || insert.width <= 0 ||
        insert.offset > room.box.size[1 - insert.axis] - 2 - insert.width || insert.sill < 0 ||
        insert.height <= 0 || insert.sill > height - insert.height) {
      return std::unexpected(std::format("room '{}' has an invalid wall insert", room.id));
    }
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
