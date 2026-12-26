// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <primitives/blueprint.h>
#include <station_graph/graph_room_features.h>

namespace z13::editor::graph {

std::expected<void, std::string> AppendWallInsertBlocks(
    const Node& room, const building::primitives::Palette& palette, station::GridId grid,
    std::vector<station::Block>& output);

std::expected<void, std::string> AppendRoomPanels(
    const Node& room, int height, const building::primitives::Palette& palette,
    building::primitives::BlueprintGridPart& part);
std::expected<void, std::string> AppendRoomGravity(
    const Node& room, int height, std::vector<building::primitives::BlueprintGravityZone>& output);

}  // namespace z13::editor::graph
