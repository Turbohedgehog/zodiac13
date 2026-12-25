// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <array>
#include <optional>
#include <vector>

namespace z13::editor::graph {

// Axis is the wall normal (0 = X, 1 = Y), side is -1 or +1.
// Window offset is measured from the room origin along the other axis, in cells.
struct RoomWindow {
  int axis {};
  int side {};
  int offset {};
  int width {};
  int sill {};
  int height {};
  bool operator==(const RoomWindow&) const = default;
};

struct RoomAirlock {
  int axis {};
  int side {};
  int width {};
  bool operator==(const RoomAirlock&) const = default;
};

struct RoomTwist {
  int chamfer {};
  int panel_run {};
  int steps {};
  double gravity {};
  bool operator==(const RoomTwist&) const = default;
};

struct RoomFeatures {
  std::vector<RoomWindow> windows;
  std::optional<RoomAirlock> airlock;
  std::optional<RoomTwist> twist;
  bool operator==(const RoomFeatures&) const = default;
};

}  // namespace z13::editor::graph
