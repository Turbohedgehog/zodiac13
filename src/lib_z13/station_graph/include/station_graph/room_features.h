// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "station_graph/route_nodes.h"

namespace z13::editor::graph {

// Use the same numeric kind and orientation values as station blueprints.
struct WallInsertBlock {
  std::string primitive;
  std::array<int, 3> cell;
  std::array<int, 3> size;
  std::optional<int> orientation;
  bool operator==(const WallInsertBlock&) const = default;
};

// The axis is the wall normal. The offset runs from the room origin along the wall.
struct WallInsert {
  int axis {};
  int side {};
  int offset {};
  int width {};
  int sill {};
  int height {};
  int kind {};
  std::optional<std::vector<WallInsertBlock>> blocks;
  bool operator==(const WallInsert&) const = default;
};

using RoomPanelCorners = std::array<std::array<int, 3>, 4>;

struct RoomFeatures {
  std::vector<WallInsert> wall_inserts;
  std::optional<std::vector<RoomPanelCorners>> panels;
  std::optional<Route> gravity_route;
  std::optional<std::vector<std::array<double, 2>>> straight_profile;
  std::optional<std::array<double, 2>> straight_profile_size;
  bool operator==(const RoomFeatures&) const = default;
};

}  // namespace z13::editor::graph
