// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <expected>
#include <string>
#include <vector>

#include <z13/components/station/wall.h>

#include "station_graph/graph.h"

namespace z13::editor::graph {

inline constexpr int kFeatureDoorHeight = 10;

std::expected<void, std::string> ValidateRoomFeatures(const Node& room, int height);
std::expected<std::vector<station::WallOpening>, std::string> RoomFeatureOpenings(
    const Node& room, int axis, bool upper, int height);
}  // namespace z13::editor::graph
