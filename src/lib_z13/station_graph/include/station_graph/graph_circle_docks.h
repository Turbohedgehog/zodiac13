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
#include <string>
#include <vector>

#include "station_graph/graph_circle_blueprint.h"

namespace z13::editor::graph {

struct CircleDocks {
  std::vector<building::primitives::BlueprintGridPart> grids;
  std::vector<station::Dock> docks;
  std::vector<building::primitives::BlueprintGravityZone> gravity;
};

// Adds the main-grid hatches and doors after all connections have been checked.
std::expected<CircleDocks, std::string> BuildCircleDocks(
    const Graph& graph, building::primitives::BlueprintGridPart& main,
    const building::primitives::Palette& palette, station::GridId first_grid = 1);

}  // namespace z13::editor::graph