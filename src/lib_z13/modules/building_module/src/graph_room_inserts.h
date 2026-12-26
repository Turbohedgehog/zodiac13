// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <primitives/blueprint.h>
#include <station_graph/graph_room_features.h>

namespace z13::editor::graph {

struct RoomFeatureOutput {
  std::vector<station::Block> blocks;
  std::vector<building::primitives::BlueprintGravityZone> gravity_zones;
};

std::expected<void, std::string> AppendWallInsertBlocks(
    const Node& room, const building::primitives::Palette& palette, station::GridId grid,
    std::vector<station::Block>& output);

std::expected<RoomFeatureOutput, std::string> BuildRoomFeatures(
    const Node& room, int height, const building::primitives::Palette& palette);

}  // namespace z13::editor::graph
