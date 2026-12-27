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

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <lib_core/utils/file_io.h>
#include <station_graph/graph_geometry.h>
#include "../../../../lib_z13/modules/building_module/src/graph_blueprint.h"
#include "../../../../lib_z13/modules/building_module/src/graph_route_blueprint.h"
#include "../../../../lib_z13/modules/building_module/src/graph_route_docks.h"
#include <station_graph/graph_json.h>
#include <z13/components/station/grid_pose.h>
#include <z13_tests/shipped_station.h>

#include "../../../../lib_z13/modules/building_module/src/blueprint_walls.h"
#include "../../../../lib_z13/modules/building_module/src/graph_slab_clipping.h"

namespace z13::editor::graph {
namespace {

constexpr std::string_view kHall = "hall";
constexpr std::string_view kOtherVersion = R"({"version": 99, "nodes": [], "edges": []})";

TEST(GraphJsonTest, TheShippedPrototypeGraphReadsAndWritesBackTheSame) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kPrototypeGraph);
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_FALSE(graph->nodes.empty());
  ASSERT_FALSE(graph->edges.empty());

  const auto again = ParseGraph(WriteGraph(*graph));

  ASSERT_TRUE(again) << again.error();
  EXPECT_EQ(*again, *graph);
}

TEST(GraphJsonTest, DiscoveryOneStoresTheRingAndBothApproachesAsARoute) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_EQ(graph->routes.size(), 1U);
  const auto& ring = graph->routes.front();
  ASSERT_EQ(ring.nodes.size(), 32U);
  ASSERT_EQ(ring.links.size(), 34U);
  EXPECT_TRUE(graph->display_nodes.empty());
  EXPECT_TRUE(graph->display_edges.empty());

  const auto topology = BuildDisplayTopology(*graph);
  ASSERT_EQ(topology.nodes.size(), 32U);
  ASSERT_EQ(topology.edges.size(), 34U);
  EXPECT_EQ(topology.nodes.front().id, "ring-00");
  EXPECT_EQ(topology.nodes.back().id, "ring-31");
  EXPECT_EQ(topology.edges[31], (DisplayEdge {.from = "ring-31", .to = "ring-00"}));
  EXPECT_EQ(topology.edges[32], (DisplayEdge {.from = "centrifuge-airlock", .to = "ring-08"}));
  EXPECT_EQ(topology.edges[33], (DisplayEdge {.from = "port-centrifuge", .to = "ring-24"}));

  const auto again = ParseGraph(WriteGraph(*graph));
  ASSERT_TRUE(again) << again.error();
  EXPECT_EQ(*again, *graph);
}

TEST(GraphJsonTest, ReadsTheBoxAndThePropertiesOfARoom) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kPrototypeGraph);
  ASSERT_TRUE(graph) << graph.error();
  const auto hall = FindNode(*graph, kHall);
  ASSERT_TRUE(hall);

  const Node& node = graph->nodes[*hall];

  EXPECT_EQ(node.box.origin, Eigen::Vector3i::Zero());
  EXPECT_GT(node.box.size.x(), 0);
  EXPECT_TRUE(std::get<bool>(node.properties.at("spawn")));
}

TEST(GraphJsonTest, ReadsAnExplicitFrameAndPreservesRoomOwnership) {
  const auto graph = ParseGraph(R"({
    "version": 1,
    "frames": [{"id": "deck", "footprint": [[0, 0], [2, 0], [0, 2]], "height": 3,
                "transition_width": 0, "origin": [0, 0, 0], "rotation": [1, 0, 0, 0], "gravity": [0, 0, -9.81]}],
    "nodes": [{"id": "room", "frame": "deck", "box": {"x": 0, "y": 0, "z": 0, "w": 8, "d": 8}}],
    "edges": []
  })");
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_EQ(graph->frames.size(), 1U);
  EXPECT_EQ(graph->nodes.front().frame, "deck");
  const auto again = ParseGraph(WriteGraph(*graph));
  ASSERT_TRUE(again) << again.error();
  EXPECT_EQ(*again, *graph);
}

auto ParseGraphWithProfile(std::string_view profile) {
  return ParseGraph(std::format(R"({{
      "version": 1, "nodes": [], "edges": [],
      "routes": [{{"id": "route", "name": "Route", "profile_width": 8, "profile_height": 4,
        "lamp_count": 0, "nodes": [
          {{"id": "route-a", "position": [0, 0, 0], "rotation": [1, 0, 0, 0]}},
          {{"id": "route-b", "position": [1, 0, 0], "rotation": [1, 0, 0, 0]}}
        ], "links": []{}}}]
    }})", profile));
}

TEST(GraphJsonTest, ReadsWritesAndValidatesNormalizedRouteProfiles) {
  const std::string_view concave = R"(, "profile": [[-0.5, -0.5], [0.5, -0.5], [0.5, 0.5], [0, 0], [-0.5, 0.5]])";
  const auto graph = ParseGraphWithProfile(concave);
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_EQ(graph->routes.size(), 1U);
  ASSERT_TRUE(graph->routes.front().profile);
  EXPECT_EQ(*graph->routes.front().profile,
            (std::vector<std::array<double, 2>> {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {0, 0}, {-0.5, 0.5}}));
  const auto again = ParseGraph(WriteGraph(*graph));
  ASSERT_TRUE(again) << again.error();
  EXPECT_EQ(*again, *graph);

  const auto legacy = ParseGraphWithProfile("");
  ASSERT_TRUE(legacy) << legacy.error();
  EXPECT_FALSE(legacy->routes.front().profile);
  const auto legacy_again = ParseGraph(WriteGraph(*legacy));
  ASSERT_TRUE(legacy_again) << legacy_again.error();
  EXPECT_FALSE(legacy_again->routes.front().profile);
}

TEST(GraphJsonTest, RejectsInvalidRouteProfiles) {
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.5, -0.5], [0.5, 0.5], [-0.5, 0.5], [0.5, -0.5]])"));
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.5, -0.5], [0.5, -0.5], [0.5, 0.5], [0.5, -0.5], [-0.5, 0.5]])"));
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.6, -0.5], [0.5, -0.5], [0.5, 0.5], [-0.5, 0.5]])"));
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.4, -0.5], [0.5, -0.5], [0.5, 0.5], [-0.4, 0.5]])"));
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.5, -0.5], [0.5, -0.5], [0.5, 0.5], [-0.5, 0.5], [-0.5, -0.5]])"));
  EXPECT_FALSE(ParseGraphWithProfile(R"(, "profile": [[-0.5, -0.5], [0.5, -0.5], [0.5, 0.5], [-0.5, 0.5], [0, 0.1e999]])"));
}

TEST(GraphJsonTest, RoomRouteProfileSectionsRoundTripAndRequireDistinctConnectedLinks) {
  auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(graph) << graph.error();
  const auto index = FindNode(*graph, "spine-helix");
  ASSERT_TRUE(index);
  const auto& features = graph->nodes[*index].features;
  ASSERT_TRUE(features && features->gravity_route);
  auto& route = *graph->nodes[*index].features->gravity_route;
  ASSERT_TRUE(route.profile);
  ASSERT_GE(route.links.size(), 4u);
  EXPECT_FALSE(route.profile_sections);

  const RouteProfileSection section {.links = {route.links[1], route.links[2]}, .width = route.profile_width,
                                      .height = route.profile_height, .profile = *route.profile};
  route.profile_sections = std::vector {section};
  const auto read = ParseGraph(WriteGraph(*graph));
  ASSERT_TRUE(read) << read.error();
  EXPECT_EQ(*read, *graph);

  route.profile_sections->push_back(section);
  EXPECT_FALSE(ParseGraph(WriteGraph(*graph)));
  route.profile_sections = std::vector {section};
  route.profile_sections->front().links.back() = route.links[3];
  EXPECT_FALSE(ParseGraph(WriteGraph(*graph)));
  route.profile_sections->front().links = {{"unknown", route.links[1].to}};
  EXPECT_FALSE(ParseGraph(WriteGraph(*graph)));
}

TEST(GraphJsonTest, RejectsInvalidReferencesAndProperties) {
  EXPECT_FALSE(ParseGraph(R"({
    "version": 1, "nodes": [], "edges": [{"id": "door", "from": "a", "to": "b"}]
  })"));
  EXPECT_FALSE(ParseGraph(R"({
    "version": 1, "edges": [],
    "nodes": [{"id": "room", "box": {"x": 0, "y": 0, "z": 0, "w": 8, "d": 8},
               "properties": {"height": 1}}]
  })"));
}

TEST(GraphBlueprintTest, DiscoveryOneBuildsTheHelixProfileWithWindows) {
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  const auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(graph) << graph.error();
  const auto room_index = FindNode(*graph, "spine-helix");
  ASSERT_TRUE(room_index);
  const auto& room = graph->nodes[*room_index];
  ASSERT_TRUE(room.features && room.features->gravity_route);
  const auto& route = *room.features->gravity_route;
  ASSERT_TRUE(route.profile);
  ASSERT_EQ(route.profile->size(), 8U);
  EXPECT_FALSE(room.features->panels);

  const auto scene = z13::testing::ShippedCompiledGraph(z13::testing::kDiscoveryScene, *palette);
  ASSERT_TRUE(scene) << scene.error();
  const int first = room.box.origin.x() + 1;
  const int last = room.box.origin.x() + room.box.size.x() - 1;
  const auto profile_panels = std::ranges::count_if(scene->main.blocks, [&](const station::Block& block) {
    return block.spec.HasCorners() && block.cell.x() >= first && block.cell.x() < last;
  });
  constexpr std::size_t kWindowFaces = 2;
  constexpr std::size_t kTrianglesPerFace = 2;
  EXPECT_EQ(profile_panels, (route.profile->size() - kWindowFaces) * kTrianglesPerFace * route.links.size());

  std::size_t windows = 0;
  for (std::size_t i = 0; i < scene->main.walls.size(); ++i) {
    const auto& wall = scene->main.walls[i];
    if (wall.node_a.x() < first || wall.node_b.x() > last || wall.node_a.x() == wall.node_b.x()) {
      continue;
    }
    windows += std::ranges::count(scene->main.openings[i], station::OpeningKind::kWindow, &station::WallOpening::kind);
  }
  EXPECT_EQ(windows, room.features->wall_inserts.size());
}

TEST(GraphBlueprintTest, DiscoveryOneRingWallsMatchTheShippedBlueprint) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_TRUE(palette) << palette.error();
  ASSERT_EQ(graph->routes.size(), 1U);
  building::primitives::SceneBlueprint scene;
  const auto built = AppendRouteShell(graph->routes.front(), {}, *palette, scene, 1);
  const auto fixture = std::filesystem::path(Z13_SOURCE_ASSETS_DIR).parent_path() /
                       "docs/station-layout/discovery-one-reference.json";
  const auto shipped = z13::ReadFile(fixture).and_then([&](const std::string& json) {
    return building::primitives::ParseBlueprintGrids(json, *palette);
  });
  ASSERT_TRUE(built) << built.error();
  ASSERT_TRUE(shipped) << shipped.error();
  ASSERT_EQ(shipped->size(), 1U);

  const auto endpoints = [](const building::primitives::BlueprintGridPart& part) {
    const auto pose = station::GridToWorld(part.grid);
    using Cell = std::tuple<long, long, long>;
    std::set<std::pair<Cell, Cell>> result;
    const auto to_world_cell = [&](const Eigen::Vector3i& point) -> Cell {
      const Eigen::Vector3f local_meters = point.cast<float>() * station::kCellSize;
      const Eigen::Vector3f world = (pose * local_meters) / station::kCellSize;
      return {std::lround(world.x()), std::lround(world.y()), std::lround(world.z())};
    };
    for (const auto& wall : part.walls) {
      const Cell a = to_world_cell(wall.node_a);
      const Cell b = to_world_cell(wall.node_b);
      const auto [first, last] = std::minmax(a, b);
      result.emplace(first, last);
    }
    return result;
  };
  ASSERT_EQ(scene.grids.size(), 1U);
  EXPECT_EQ(scene.grids.front().walls.size(), shipped->front().walls.size());
  EXPECT_EQ(endpoints(scene.grids.front()), endpoints(shipped->front()));
  EXPECT_EQ(scene.gravity.size(), graph->routes.front().nodes.size());
}

TEST(GraphBlueprintTest, DiscoveryOneRouteConnectsBothApproaches) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  auto main = BuildGraphBlueprint(*graph, *schema, *palette, BuildingTuning {}.max_block_cells);
  ASSERT_TRUE(main) << main.error();
  building::primitives::SceneBlueprint scene {.main = std::move(*main)};
  const auto docks = AppendRouteDocks(*graph, scene, *palette);
  ASSERT_TRUE(docks) << docks.error();
  ASSERT_EQ(scene.grids.size(), 1U);
  ASSERT_EQ(scene.docks.size(), 2U);
  EXPECT_EQ(scene.docks[0].b.grid, scene.grids[0].grid.id);
  EXPECT_EQ(scene.docks[1].b.grid, scene.grids[0].grid.id);
  EXPECT_NE(scene.docks[0].b.cell, scene.docks[1].b.cell);
}

TEST(GraphBlueprintTest, ConvertsAFramePoseToGridAxes) {
  constexpr double kQuarterTurn = 90.;
  constexpr double kHalfSqrtTwo = 0.7071067811865476;
  const Graph graph {.frames = {{.id = "frame", .origin = {1., 2., 3.},
                                  .rotation = {kHalfSqrtTwo, 0., -kHalfSqrtTwo, 0.}}}};
  const auto grid = GraphGrid(graph);
  ASSERT_TRUE(grid) << grid.error();
  EXPECT_EQ(grid->origin, Eigen::Vector3i(4, 8, 12));
  EXPECT_FLOAT_EQ(grid->pitch_degrees, kQuarterTurn);
  EXPECT_FLOAT_EQ(grid->roll_degrees, 0.f);
}

TEST(GraphBlueprintTest, PrototypeMatchesThePythonBlueprint) {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kPrototypeGraph);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(graph) << graph.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();

  GeneratedSlabRange slabs;
  auto built = BuildGraphBlueprint(*graph, *schema, *palette, BuildingTuning {}.max_block_cells, &slabs);
  const auto blocks = z13::testing::ShippedBlueprint(z13::testing::kPrototypeGraph, *palette);
  const auto walls = z13::testing::ShippedBlueprintWalls(z13::testing::kPrototypeGraph);
  const auto openings = z13::testing::ShippedBlueprintOpenings(z13::testing::kPrototypeGraph);
  ASSERT_TRUE(built) << built.error();
  ASSERT_TRUE(blocks) << blocks.error();
  ASSERT_TRUE(walls) << walls.error();
  ASSERT_TRUE(openings) << openings.error();

  const auto occupied = [](const std::vector<station::Block>& blueprint) {
    std::set<std::tuple<uint32_t, int, int, int>> cells;
    for (const auto& [spec, cell, grid] : blueprint) {
      for (int z = 0; z < spec.size.z(); ++z) {
        for (int y = 0; y < spec.size.y(); ++y) {
          for (int x = 0; x < spec.size.x(); ++x) {
            cells.emplace(spec.type_id, cell.x() + x, cell.y() + y, cell.z() + z);
          }
        }
      }
    }
    return cells;
  };
  const auto panels = building::BlueprintPanels(built->walls, *palette, BuildingTuning {}, built->openings);
  ASSERT_TRUE(panels) << panels.error();
  building::ClipGraphSlabs(*built, slabs, *panels, *palette);
  EXPECT_EQ(occupied(built->blocks), occupied(*blocks));
  ASSERT_EQ(built->walls.size(), walls->size());
  for (std::size_t i = 0; i < walls->size(); ++i) {
    EXPECT_EQ(built->walls[i].node_a, (*walls)[i].node_a);
    EXPECT_EQ(built->walls[i].node_b, (*walls)[i].node_b);
    EXPECT_EQ(built->walls[i].stick_a, (*walls)[i].stick_a);
    EXPECT_EQ(built->walls[i].stick_b, (*walls)[i].stick_b);
    EXPECT_EQ(built->walls[i].thickness, (*walls)[i].thickness);
  }
  EXPECT_EQ(built->openings, *openings);
}

TEST(GraphJsonTest, AFileOfAnotherVersionOrOutOfShapeIsRefused) {
  EXPECT_FALSE(ParseGraph(kOtherVersion));
  EXPECT_FALSE(ParseGraph("not json"));
  EXPECT_FALSE(ParseGraph(R"({"version": 1, "nodes": [{"id": "a"}], "edges": []})"));
}

}  // namespace
}  // namespace z13::editor::graph
