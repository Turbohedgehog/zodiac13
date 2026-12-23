/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *     http://apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <expected>
#include <span>
#include <string>
#include <vector>

#include <primitives/blueprint.h>
#include "station_graph/graph.h"

namespace z13::editor::graph {

// A rectangle in the two grid axes following the circle's axial axis cyclically.
// Cuts apply to the lower axial side plate.
struct CircleClip {
  Eigen::Vector2i origin = Eigen::Vector2i::Zero();
  Eigen::Vector2i size = Eigen::Vector2i::Zero();
};

struct CircleBlueprint {
  building::primitives::BlueprintGridPart part;
  std::vector<building::primitives::BlueprintGravityZone> gravity;
};

// The shell requires a grid-aligned axis. Coordinates are graph-local.
std::expected<CircleBlueprint, std::string> BuildCircleBlueprint(
    const CircularTrajectory& circle, std::span<const CircleClip> clips,
    const building::primitives::Palette& palette);

}  // namespace z13::editor::graph