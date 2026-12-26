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

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <lib_core/utils/asset_source.h>
#include <z13/components/station/block.h>
#include <primitives/blueprint.h>
#include <primitives/occupancy.h>
#include <primitives/palette.h>
#include <primitives/station_assets.h>
#include <rooms/portal_source.h>
#include <rooms/room_sources.h>
#include <station_graph/graph_assets.h>
#include <station_graph/graph_json.h>
#include "../../../lib_z13/modules/building_module/src/graph_station_blueprint.h"
#include <station_graph/property_schema.h>

namespace z13::testing {

// assets/station/blueprints/site.json: a floor with one spawn point.
inline constexpr std::string_view kSiteScene = "site";
// assets/station/blueprints/test.json, from docs/station-layout/generate_layout.py.
inline constexpr std::string_view kTestScene = "test";
inline constexpr std::string_view kSpireScene = z13::building::primitives::kFeaturedScene;
// assets/station/blueprints/shard.json, from docs/station-layout/generate_shard.py.
inline constexpr std::string_view kShardScene = "shard";
inline constexpr std::string_view kHubScene = "hub";
inline constexpr std::string_view kDiscoveryScene = z13::building::primitives::kGraphBuiltScene;
// assets/station/blueprints/octant.json, from docs/station-layout/generate_octant.py.
inline constexpr std::string_view kOctantScene = z13::building::primitives::kOctantScene;
// assets/station/graph/prototype.json, the graph the editor's first stage builds (docs/station-editor-plan.md).
inline constexpr std::string_view kPrototypeGraph = "prototype";

// The source tree's assets/ and config/ (Z13_SOURCE_ASSETS_DIR, set for the test runner).
inline z13::AssetSource SourceAssets() {
  return z13::AssetSource(std::filesystem::path(Z13_SOURCE_ASSETS_DIR).parent_path());
}

// The properties a station graph's nodes and edges may have, and a graph file.
inline std::expected<z13::editor::graph::PropertySchema, std::string> ShippedPropertySchema() {
  return z13::editor::graph::StationPropertySchema();
}

inline std::expected<z13::editor::graph::Graph, std::string> ShippedGraph(std::string_view name) {
  return SourceAssets().ReadAsset(z13::editor::graph::GraphFile(name)).and_then([](const std::string& json) {
    return z13::editor::graph::ParseGraph(json);
  });
}

inline std::expected<z13::building::primitives::SceneBlueprint, std::string> ShippedCompiledGraph(
    std::string_view scene, const z13::building::primitives::Palette& palette,
    z13::editor::graph::GeneratedSlabRange* slabs = nullptr) {
  return SourceAssets().ReadAsset(z13::editor::graph::GraphFile(scene)).and_then([&](const std::string& json) {
    return z13::editor::graph::CompileStationGraph(json, palette, 64, slabs);
  });
}

inline std::vector<std::string> ShippedScenes() {
  auto scenes = z13::building::primitives::BlueprintScenes(
      SourceAssets().ListAssets(z13::building::primitives::BlueprintsDir()));
  scenes.insert(std::ranges::lower_bound(scenes, kDiscoveryScene), std::string(kDiscoveryScene));
  return scenes;
}

inline std::string ShippedSceneTestName(std::string_view scene, std::size_t index) {
  std::string name;
  bool needs_suffix = false;
  for (const unsigned char character : scene) {
    const bool alphanumeric = (character >= 'a' && character <= 'z') ||
                              (character >= 'A' && character <= 'Z') ||
                              (character >= '0' && character <= '9');
    if (alphanumeric) {
      name.push_back(static_cast<char>(character));
    } else {
      name.push_back('_');
      needs_suffix = true;
    }
  }
  if (needs_suffix || name.empty()) {
    // Include names with existing underscores so they cannot collide with renamed scenes.
    name += std::format("_{}", index);
  }
  return name;
}

// The palette and the fragments of every utility module, as a world with all of them loads it.
inline std::expected<z13::building::primitives::Palette, std::string> ShippedPalette() {
  const z13::AssetSource assets = SourceAssets();
  std::vector<z13::building::primitives::PaletteFragment> fragments;
  for (const std::string& file : assets.ListAssets(z13::building::primitives::PaletteFragmentsDir())) {
    auto json = assets.ReadAsset(z13::building::primitives::PaletteFragmentsDir() / file);
    if (!json) {
      return std::unexpected(json.error());
    }
    fragments.push_back({.file = file, .json = std::move(*json)});
  }
  return assets.ReadAsset(z13::building::primitives::PaletteFile()).and_then([&fragments](const std::string& json) {
    return z13::building::primitives::ParsePalette(json, fragments);
  });
}

inline std::expected<std::vector<z13::station::Block>, std::string> ShippedBlueprint(
    std::string_view scene, const z13::building::primitives::Palette& palette) {
  if (scene == kDiscoveryScene) {
    return ShippedCompiledGraph(scene, palette).transform([](auto&& graph) { return std::move(graph.main.blocks); });
  }
  return SourceAssets().ReadAsset(z13::building::primitives::BlueprintFile(scene))
      .and_then([&palette](const std::string& json) { return z13::building::primitives::ParseBlueprint(json, palette); });
}

// The wall segments of a blueprint, whose panels the scene derives apart from its blocks.
inline std::expected<std::vector<z13::building::primitives::WallGeometry>, std::string> ShippedBlueprintWalls(
    std::string_view scene) {
  return SourceAssets().ReadAsset(z13::building::primitives::BlueprintFile(scene))
      .and_then([](const std::string& json) { return z13::building::primitives::ParseBlueprintWalls(json); });
}

// The openings cut in each of those walls, in the same order.
inline std::expected<std::vector<std::vector<z13::station::WallOpening>>, std::string> ShippedBlueprintOpenings(
    std::string_view scene) {
  return SourceAssets().ReadAsset(z13::building::primitives::BlueprintFile(scene))
      .and_then([](const std::string& json) { return z13::building::primitives::ParseBlueprintOpenings(json); });
}

inline std::expected<std::vector<z13::building::primitives::BlueprintGridPart>, std::string> ShippedBlueprintGrids(
    std::string_view scene, const z13::building::primitives::Palette& palette) {
  return SourceAssets().ReadAsset(z13::building::primitives::BlueprintFile(scene))
      .and_then([&palette](const std::string& json) { return z13::building::primitives::ParseBlueprintGrids(json, palette); });
}

// What the room build reads from a station's blocks: the sealing ones and their portals.
inline z13::station::rooms::RoomSources RoomSourcesOf(const std::vector<z13::station::Block>& blocks,
                                                      const z13::building::primitives::Palette& palette) {
  z13::station::rooms::RoomSources sources;
  for (const z13::station::Block& block : blocks) {
    z13::station::rooms::AddBlockSources(block, palette, sources);
  }
  return sources;
}

}  // namespace z13::testing
