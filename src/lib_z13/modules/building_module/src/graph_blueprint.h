/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://apache.org
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <vector>

#include <primitives/blueprint.h>

#include <station_graph/graph.h>
#include <station_graph/graph_preview.h>
#include <station_graph/property_schema.h>

namespace z13::editor::graph {

struct GeneratedSlabRange {
  std::size_t begin {};
  std::size_t end {};
};

struct ProfileRoomSurfaces {
  std::vector<ProfileFace> walls;
  std::vector<ProfileFace> windows;
};

std::expected<ProfileRoomSurfaces, std::string> BuildProfileRoomPreview(
    const ProfileRoomContext& context, const building::primitives::Palette& palette);

std::expected<building::primitives::BlueprintGridPart, std::string> BuildGraphBlueprint(
    const Graph& graph, const PropertySchema& schema, const building::primitives::Palette& palette, int max_block_cells,
    GeneratedSlabRange* slabs = nullptr);

}  // namespace z13::editor::graph
