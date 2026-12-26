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

#include "graph_station_blueprint.h"

#include <array>
#include <cstdint>
#include <iterator>
#include <utility>

#include "graph_blueprint.h"
#include "graph_circle_docks.h"
#include "station_graph/graph_geometry.h"
#include "station_graph/graph_json.h"
#include "graph_room_inserts.h"
#include "graph_wiring.h"

namespace z13::editor::graph {
namespace {

namespace primitives = z13::building::primitives;
using primitives::SceneBlueprint;

template <class Item>
void Append(std::vector<Item>& output, std::vector<Item> items) {
  output.insert(output.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
}

}  // namespace

std::expected<SceneBlueprint, std::string> CompileStationGraph(std::string_view text, const primitives::Palette& palette, int max_block_cells, GeneratedSlabRange* slabs) {
  const auto source = ParseGraph(text);
  if (!source) {
    return std::unexpected(source.error());
  }
  const auto schema = StationPropertySchema();
  if (!schema) {
    return std::unexpected(schema.error());
  }
  auto main = BuildGraphBlueprint(*source, *schema, palette, max_block_cells, slabs);
  if (!main) {
    return std::unexpected(main.error());
  }
  const auto block_count = main->blocks.size();
  auto circles = BuildCircleDocks(*source, *main, palette);
  if (!circles) {
    return std::unexpected(circles.error());
  }
  if (slabs) {
    const auto inserted = main->blocks.size() - block_count;
    slabs->begin += inserted;
    slabs->end += inserted;
  }
  SceneBlueprint scene {.main = std::move(*main), .grids = std::move(circles->grids), .docks = std::move(circles->docks),
                        .gravity = std::move(circles->gravity)};
  for (const auto& room : source->nodes) {
    auto features = BuildRoomFeatures(room, HeightOf(room, *schema), palette);
    if (!features) {
      return std::unexpected(features.error());
    }
    Append(scene.main.blocks, std::move(features->blocks));
    Append(scene.gravity, std::move(features->gravity_zones));
  }
  for (std::uint32_t i = 0; auto& gravity : scene.gravity) {
    gravity.zone.id = i++;
  }
  constexpr std::array<std::string_view, 4> kPoweredPrimitives {
      "Lamp", "WallDoor", "Reactor", "AirlockControllerWithoutEqualization"};
  constexpr std::string_view kCableKind = "Cable";
  const auto wire_grid = [&](const primitives::BlueprintGridPart& grid) {
    auto terminals = DoorCells(grid);
    Append(terminals, DockCells(grid.grid.id, scene.docks));
    Append(scene.conduits, WireNetwork(grid, palette, kPoweredPrimitives, terminals, kCableKind));
  };
  wire_grid(scene.main);
  for (const auto& grid : scene.grids) {
    wire_grid(grid);
  }
  return scene;
}

}  // namespace z13::editor::graph
