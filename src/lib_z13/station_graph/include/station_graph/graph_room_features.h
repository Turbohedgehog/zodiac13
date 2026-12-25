// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <expected>
#include <string>
#include <vector>

#include <primitives/blueprint.h>

#include "station_graph/graph.h"

namespace z13::editor::graph {

struct RoomFeatureOutput {
  std::vector<station::Block> blocks;
  std::vector<building::primitives::BlueprintGravityZone> gravity_zones;
};

std::expected<void, std::string> ValidateRoomFeatures(const Node& room, int height);
std::expected<std::vector<station::WallOpening>, std::string> RoomFeatureOpenings(
    const Node& room, int axis, bool upper, int height);
std::expected<RoomFeatureOutput, std::string> BuildRoomFeatures(
    const Node& room, int height, const building::primitives::Palette& palette);

}  // namespace z13::editor::graph
