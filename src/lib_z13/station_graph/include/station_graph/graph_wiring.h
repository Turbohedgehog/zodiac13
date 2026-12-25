/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <span>
#include <string_view>
#include <vector>

#include <Eigen/Dense>

#include <primitives/blueprint.h>

namespace z13::editor::graph {

// Cells at the middle of each door opening on a vertical wall.
std::vector<Eigen::Vector3i> DoorCells(const building::primitives::BlueprintGridPart& grid);
std::vector<Eigen::Vector3i> DockCells(station::GridId grid, std::span<const station::Dock> docks);

// Connect the selected block origins and extra cells with straight runs. Runs are split at the palette limit.
std::vector<building::primitives::BlueprintConduit> WireNetwork(
    const building::primitives::BlueprintGridPart& grid, const building::primitives::Palette& palette,
    std::span<const std::string_view> primitive_names, std::span<const Eigen::Vector3i> extra_cells,
    std::string_view kind);

}  // namespace z13::editor::graph
