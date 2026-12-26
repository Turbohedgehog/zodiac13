// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <z13/components/station/block_spec.h>
#include <z13/components/station/wall.h>

namespace z13::editor::graph {

struct WallInsertBlock {
  std::string primitive;
  std::array<int, 3> cell;
  std::array<int, 3> size;
  std::optional<station::Orientation> orientation;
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
  station::OpeningKind kind {};
  std::optional<std::vector<WallInsertBlock>> blocks;
  bool operator==(const WallInsert&) const = default;
};

struct RoomTwist {
  int chamfer {};
  int panel_run {};
  int steps {};
  double gravity {};
  bool operator==(const RoomTwist&) const = default;
};

struct RoomFeatures {
  std::vector<WallInsert> wall_inserts;
  std::optional<RoomTwist> twist;
  bool operator==(const RoomFeatures&) const = default;
};

}  // namespace z13::editor::graph
