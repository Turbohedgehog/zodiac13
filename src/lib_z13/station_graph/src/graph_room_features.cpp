// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "station_graph/graph_room_features.h"

#include <algorithm>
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
  if (axis < 0 || axis > 1) {
    return std::unexpected("invalid room feature axis");
  }
  const int along = 1 - axis;
  const int length = room.box.size[along];
  for (const auto& insert : features.wall_inserts) {
    if (insert.axis == axis && insert.side == (upper ? 1 : -1)) {
      openings.push_back({.kind = static_cast<station::OpeningKind>(insert.kind), .offset = insert.offset - kWallMargin,
                          .width = insert.width, .sill = insert.sill, .height = insert.height});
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
