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
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <primitives/blueprint.h>
#include <primitives/geometry.h>
#include <primitives/placement.h>
#include <primitives/wall_panel.h>
#include <station_graph/graph_geometry.h>
#include <z13_tests/shipped_station.h>
#include <z13_settings/building_tuning.h>

#include "../src/blueprint_walls.h"
#include "../src/build_validation.h"
#include "../src/graph_blueprint.h"
#include "../src/graph_route_blueprint.h"

namespace z13::building {
namespace {

using z13::building::primitives::WallGeometry;
using z13::station::WallAxis;

constexpr int kFloorStick = 1;
constexpr int kBandWidth = 4;

// Two horizontal bands one after another, meeting at (20, 0) at 45 degrees.
const std::vector<WallGeometry> kBands {
    {.node_a = {0, 0, 0}, .node_b = {20, 0, 0}, .stick_a = {WallAxis::kZ, kFloorStick},
     .stick_b = {WallAxis::kZ, kFloorStick}, .thickness = kBandWidth},
    {.node_a = {20, 0, 0}, .node_b = {40, 20, 0}, .stick_a = {WallAxis::kZ, kFloorStick},
     .stick_b = {WallAxis::kZ, kFloorStick}, .thickness = kBandWidth},
};

TEST(BlueprintWallsTest, WallsAreReadFromTheJson) {
  const std::string json = R"({"blocks": [], "walls": [
      {"node_a": {"x": 1, "y": 2, "z": 3}, "node_b": {"x": 11, "y": 2, "z": 3}, "length_a": 5, "length_b": 5,
       "thickness": 2}]})";
  const auto walls = z13::building::primitives::ParseBlueprintWalls(json);
  ASSERT_TRUE(walls.has_value()) << walls.error();
  ASSERT_EQ(walls->size(), 1u);
  EXPECT_EQ((*walls)[0].node_a, Eigen::Vector3i(1, 2, 3));
  EXPECT_EQ((*walls)[0].node_b, Eigen::Vector3i(11, 2, 3));
  EXPECT_EQ((*walls)[0].stick_a.axis, WallAxis::kZ);
  EXPECT_EQ((*walls)[0].stick_b.length, 5);
  EXPECT_EQ((*walls)[0].thickness, 2);
}

TEST(BlueprintWallsTest, ProfileWallsFollowTwoLinksAndRejectACollapsedLinkAtomically) {
  namespace graph = z13::editor::graph;
  constexpr double kHalf = 0.5;
  constexpr double kChamfer = 0.25;
  constexpr double kWidth = 4.0;
  constexpr double kRun = 2.0;
  constexpr double kHalfTurn = 0.3826834323650898;  // Sine of half the 45-degree heading change.
  constexpr double kTurnScalar = 0.9238795325112867;
  graph::Route route {
      .nodes = {{.id = "start"}, {.id = "bend", .position = {kRun, 0.0, 0.0}},
                {.id = "end", .position = {2 * kRun, kRun, 0.0}, .rotation = {kTurnScalar, 0.0, 0.0, kHalfTurn}}},
      .links = {{.from = "start", .to = "bend"}, {.from = "bend", .to = "end"}},
      .profile_width = kWidth,
      .profile_height = kWidth,
  };
  route.profile = std::vector<std::array<double, 2>> {{-kChamfer, -kHalf}, {kChamfer, -kHalf}, {kHalf, -kChamfer}, {kHalf, kChamfer},
                   {kChamfer, kHalf}, {-kChamfer, kHalf}, {-kHalf, kChamfer}, {-kHalf, -kChamfer}};
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  primitives::BlueprintGridPart part;
  const auto built = graph::AppendProfileWalls(route, *palette, part);
  ASSERT_TRUE(built) << built.error();
  const auto count = 2 * route.profile->size() * route.links.size();
  ASSERT_EQ(part.blocks.size(), count);

  route.nodes.back().position = route.nodes[1].position;
  route.nodes.back().rotation = route.nodes[1].rotation;
  EXPECT_FALSE(graph::AppendProfileWalls(route, *palette, part));
  EXPECT_EQ(part.blocks.size(), count);
}

TEST(BlueprintWallsTest, ProfileWallsBuildConcaveOutlinesAndRejectCrossingLinks) {
  namespace graph = z13::editor::graph;
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  graph::Route route {
      .nodes = {{.id = "start"}, {.id = "end", .position = {4.0, 0.0, 0.0}}},
      .links = {{.from = "start", .to = "end"}},
      .profile_width = 4.0,
      .profile_height = 4.0,
      .profile = std::vector<std::array<double, 2>> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {0.0, 0.0}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart part;
  ASSERT_TRUE(graph::AppendProfileWalls(route, *palette, part));
  ASSERT_EQ(part.blocks.size(), 2 * route.profile->size());

  route.profile = std::vector<std::array<double, 2>> {
      {-0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}, {0.5, -0.5}, {0.0, -0.25}};
  EXPECT_FALSE(graph::AppendProfileWalls(route, *palette, part));
  EXPECT_EQ(part.blocks.size(), 2 * route.profile->size());

  graph::Route crossing_route {
      .nodes = {{.id = "west", .position = {-2.0, 0.0, 0.0}},
                {.id = "east", .position = {2.0, 0.0, 0.0}},
                {.id = "south", .position = {0.0, -2.0, 0.0}},
                {.id = "north", .position = {0.0, 2.0, 0.0}}},
      .links = {{.from = "west", .to = "east"}, {.from = "south", .to = "north"}},
      .profile_width = 4.0,
      .profile_height = 4.0,
      .profile = std::vector<std::array<double, 2>> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart crossing_part;
  const auto crossing = graph::AppendProfileWalls(crossing_route, *palette, crossing_part);
  ASSERT_FALSE(crossing);
  EXPECT_EQ(crossing.error(), "profile links 'south' to 'north' and 'west' to 'east' cross");
  EXPECT_TRUE(crossing_part.blocks.empty());
}

TEST(BlueprintWallsTest, ProfileWallsRejectCrossingSurfacesWithSeparatedCenterlines) {
  namespace graph = z13::editor::graph;
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  constexpr double kHalfTurn = 0.7071067811865476;
  graph::Route route {
      .nodes = {{.id = "west", .position = {-4.0, 0.0, 0.0}},
                {.id = "east", .position = {4.0, 0.0, 0.0}},
                {.id = "south", .position = {0.0, -4.0, 3.0}, .rotation = {kHalfTurn, 0.0, 0.0, kHalfTurn}},
                {.id = "north", .position = {0.0, 4.0, 3.0}, .rotation = {kHalfTurn, 0.0, 0.0, kHalfTurn}}},
      .links = {{.from = "west", .to = "east"}, {.from = "south", .to = "north"}},
      .profile_width = 4.0,
      .profile_height = 4.0,
      .profile = std::vector<std::array<double, 2>> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart part;
  const auto crossing = graph::AppendProfileWalls(route, *palette, part);
  ASSERT_FALSE(crossing);
  EXPECT_EQ(crossing.error(), "profile surfaces cross at link 'south' to 'north'");
  EXPECT_TRUE(part.blocks.empty());

  route.nodes[2].position = {0.0, -4.0, 8.0};
  route.nodes[3].position = {0.0, 4.0, 8.0};
  ASSERT_TRUE(graph::AppendProfileWalls(route, *palette, part));
  EXPECT_EQ(part.blocks.size(), 2 * route.profile->size() * route.links.size());
}

TEST(BlueprintWallsTest, ProfileWallsRejectCoplanarOverlapButAllowSharedSeams) {
  namespace graph = z13::editor::graph;
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  graph::Route route {
      .nodes = {{.id = "start", .position = {-4.0, 0.0, 0.0}},
                {.id = "joint", .position = {4.0, 0.0, 0.0}},
                {.id = "end", .position = {0.0, 0.0, 0.0}}},
      .links = {{.from = "start", .to = "joint"}, {.from = "joint", .to = "end"}},
      .profile_width = 4.0,
      .profile_height = 4.0,
      .profile = std::vector<std::array<double, 2>> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart part;
  const auto overlap = graph::AppendProfileWalls(route, *palette, part);
  ASSERT_FALSE(overlap);
  EXPECT_EQ(overlap.error(), "profile surfaces cross at link 'joint' to 'end'");
  EXPECT_TRUE(part.blocks.empty());

  route.nodes.back().position = {8.0, 0.0, 0.0};
  ASSERT_TRUE(graph::AppendProfileWalls(route, *palette, part));
  EXPECT_EQ(part.blocks.size(), 2 * route.profile->size() * route.links.size());
}

TEST(BlueprintWallsTest, ProfileWallsRejectTransverseContactAlongAnUnsharedEdge) {
  namespace graph = z13::editor::graph;
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(palette) << palette.error();
  constexpr double kQuarterTurnQuaternion = 0.7071067811865476;
  graph::Route route {
      .nodes = {{.id = "west", .position = {-4.0, 0.0, 0.0}},
                {.id = "east", .position = {4.0, 0.0, 0.0}},
                {.id = "south", .position = {0.0, -8.0, 0.0},
                 .rotation = {kQuarterTurnQuaternion, 0.0, 0.0, kQuarterTurnQuaternion}},
                {.id = "end", .position = {0.0, -2.0, 0.0},
                 .rotation = {kQuarterTurnQuaternion, 0.0, 0.0, kQuarterTurnQuaternion}}},
      .links = {{.from = "west", .to = "east"}, {.from = "south", .to = "end"}},
      .profile_width = 4.0,
      .profile_height = 4.0,
      .profile = std::vector<std::array<double, 2>> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart part;
  const auto overlap = graph::AppendProfileWalls(route, *palette, part);
  ASSERT_FALSE(overlap);
  EXPECT_EQ(overlap.error(), "profile surfaces cross at link 'south' to 'end'");
  EXPECT_TRUE(part.blocks.empty());

  route.nodes.back().position = {0.0, -3.0, 0.0};
  ASSERT_TRUE(graph::AppendProfileWalls(route, *palette, part));
}

TEST(BlueprintWallsTest, DiscoveryProfilePreviewIncludesWindowsAndLeavesBothPassagesOpen) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  const graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "spine-helix"};
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  const auto& room = context.graph.nodes[*index];
  ASSERT_TRUE(room.features);
  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();

  const auto windows = std::ranges::count_if(room.features->wall_inserts, [](const auto& insert) {
    return insert.kind == static_cast<int>(station::OpeningKind::kWindow);
  });
  ASSERT_GT(windows, 0);
  constexpr std::size_t kTrianglesPerPane = 2;
  EXPECT_EQ(preview->windows.size(), kTrianglesPerPane * static_cast<std::size_t>(windows));

  const double middle_y = room.box.origin.y() + room.box.size.y() / 2.0;
  const int passage_z = room.box.origin.z() + 2;
  std::set<int> end_planes;
  for (const auto& face : preview->walls) {
    const auto& [a, b, c] = face;
    if (a.x() != b.x() || a.x() != c.x()) {
      continue;
    }
    end_planes.insert(a.x());
    const bool reaches_middle = std::min({a.y(), b.y(), c.y()}) < middle_y &&
                                std::max({a.y(), b.y(), c.y()}) > middle_y;
    const bool reaches_passage_height = std::min({a.z(), b.z(), c.z()}) <= passage_z &&
                                        std::max({a.z(), b.z(), c.z()}) >= passage_z;
    EXPECT_FALSE(reaches_middle && reaches_passage_height);
  }
  constexpr std::size_t kCorridorEnds = 2;
  EXPECT_EQ(end_planes.size(), kCorridorEnds);
}

TEST(BlueprintWallsTest, SlopedSpineForwardKeepsItsEndOpenings) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "spine-forward"};
  const auto baseline = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  const auto route = graph::StraightRoomRoute(room, *schema);
  room.features.emplace();
  room.features->straight_profile = route.profile;
  auto& outline = *room.features->straight_profile;
  const double height_step = station::kCellSize / route.profile_height;
  const double width_step = station::kCellSize / route.profile_width;
  outline[1][1] += height_step;
  outline[2][0] -= width_step;
  outline[2][1] -= height_step;

  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();
  const auto is_end_wall = [](const auto& face) {
    return face[0].x() == face[1].x() && face[0].x() == face[2].x();
  };
  std::vector<graph::ProfileFace> original_ends;
  std::vector<graph::ProfileFace> changed_ends;
  std::ranges::copy_if(baseline->walls, std::back_inserter(original_ends), is_end_wall);
  std::ranges::copy_if(preview->walls, std::back_inserter(changed_ends), is_end_wall);
  ASSERT_FALSE(original_ends.empty());
  EXPECT_EQ(original_ends, changed_ends);
  EXPECT_NE(preview->walls, baseline->walls);
  const auto rebuilt = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  EXPECT_TRUE(rebuilt) << rebuilt.error();
}

TEST(BlueprintWallsTest, ConcaveCommandCeilingKeepsTheSharedDoors) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "command"};
  const auto baseline = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  const auto route = graph::StraightRoomRoute(room, *schema);
  const double height_step = station::kCellSize / route.profile_height;
  const double width_step = station::kCellSize / route.profile_width;
  constexpr double kHalf = 0.5;
  constexpr int kNotchHalfWidthCells = 6;
  const double right = kHalf - kNotchHalfWidthCells * width_step;
  const double left = -right;
  using Point = std::array<double, 2>;
  if (!room.features) {
    room.features.emplace();
  }
  room.features->straight_profile = std::vector {
      Point {-kHalf, -kHalf}, Point {kHalf, -kHalf}, Point {kHalf, kHalf - height_step},
      Point {right, kHalf}, Point {right, kHalf - 2 * height_step}, Point {left, kHalf - 2 * height_step},
      Point {left, kHalf}, Point {-kHalf, kHalf - height_step}};

  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();
  EXPECT_FALSE(preview->walls.empty());
  const auto rebuilt = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(rebuilt) << rebuilt.error();
  EXPECT_EQ(rebuilt->walls, baseline->walls);
  EXPECT_EQ(rebuilt->openings, baseline->openings);
}

TEST(BlueprintWallsTest, SlopedCommandWallKeepsTheHalDoor) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "command"};
  const auto baseline = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  const auto route = graph::StraightRoomRoute(room, *schema);
  if (!room.features) {
    room.features.emplace();
  }
  room.features->straight_profile = route.profile;
  constexpr int kInsetCells = 2;
  (*room.features->straight_profile)[2][0] -= kInsetCells * station::kCellSize / route.profile_width;

  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();
  EXPECT_FALSE(preview->walls.empty());
  const auto rebuilt = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(rebuilt) << rebuilt.error();
  EXPECT_EQ(rebuilt->walls, baseline->walls);
  EXPECT_EQ(rebuilt->openings, baseline->openings);
}

TEST(BlueprintWallsTest, SlopedBridgeWallKeepsItsWindow) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "bridge"};
  const auto baseline = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  ASSERT_TRUE(room.features);
  const auto route = graph::StraightRoomRoute(room, *schema);
  room.features->straight_profile = route.profile;
  constexpr int kInsetCells = 2;
  (*room.features->straight_profile)[2][0] -= kInsetCells * station::kCellSize / route.profile_width;
  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();
  ASSERT_FALSE(baseline->windows.empty());
  EXPECT_EQ(preview->windows, baseline->windows);
  EXPECT_NE(preview->walls, baseline->walls);
}

TEST(BlueprintWallsTest, BridgeProfileCanCrossEndAndSideOpenings) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "bridge"};
  const auto baseline = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  ASSERT_TRUE(room.features);
  const auto route = graph::StraightRoomRoute(room, *schema);
  room.features->straight_profile = route.profile;
  constexpr int kInsetCells = 2;
  constexpr int kLoweredCells = 4;
  auto& corner = (*room.features->straight_profile)[3];
  corner[0] += kInsetCells * station::kCellSize / route.profile_width;
  corner[1] -= kLoweredCells * station::kCellSize / route.profile_height;
  const auto preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(preview) << preview.error();
  ASSERT_FALSE(baseline->windows.empty());
  EXPECT_EQ(preview->windows, baseline->windows);
  EXPECT_NE(preview->walls, baseline->walls);
  const int middle = room.box.origin.x() + room.box.size.x() / 2;
  EXPECT_TRUE(std::ranges::any_of(preview->walls, [&](const auto& face) {
    const auto [near, far] = std::ranges::minmax_element(face, {}, [](const auto& point) { return point.x(); });
    const auto [low, high] = std::ranges::minmax_element(face, {}, [](const auto& point) { return point.z(); });
    const bool spans_middle = near->x() < middle && far->x() > middle;
    const int ceiling = room.box.origin.z() + 1 + graph::HeightOf(room, *schema);
    return spans_middle && low->z() > room.box.origin.z() + 1 && low->z() < ceiling && high->z() == ceiling;
  }));
  const auto original = graph::BuildGraphBlueprint(*source, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(original) << original.error();
  const auto rebuilt = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(rebuilt) << rebuilt.error();
  EXPECT_EQ(rebuilt->walls, original->walls);
  EXPECT_EQ(rebuilt->openings, original->openings);
}

TEST(BlueprintWallsTest, ProfileSectionChangesInteriorSliceAndKeepsBothBoundarySlices) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "spine-helix"};
  const auto baseline = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(baseline) << baseline.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  ASSERT_TRUE(room.features && room.features->gravity_route);
  auto& route = *room.features->gravity_route;
  ASSERT_TRUE(route.profile);
  ASSERT_GE(route.profile->size(), 6u);
  ASSERT_GE(route.links.size(), 3u);
  auto profile = *route.profile;
  constexpr double kNarrowerCeilingHalfWidthCells = 3.5;
  const double half_width = kNarrowerCeilingHalfWidthCells * station::kCellSize / route.profile_width;
  profile[4][0] = half_width;
  profile[5][0] = -half_width;
  route.profile_sections = std::vector {graph::RouteProfileSection {
      .links = {route.links[1], route.links[2]}, .width = route.profile_width,
      .height = route.profile_height, .profile = profile}};
  const auto adjusted = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(adjusted) << adjusted.error();
  const auto slice_at = [&](const graph::ProfileRoomSurfaces& surfaces, std::size_t node) {
    const long x = room.box.origin.x() + std::lround(route.nodes[node].position[0] / station::kCellSize);
    std::set<std::array<int, 2>> slice;
    for (const auto& face : surfaces.walls) {
      for (const auto& point : face) {
        if (point.x() == x) {
          slice.insert({point.y(), point.z()});
        }
      }
    }
    return slice;
  };
  EXPECT_EQ(slice_at(*adjusted, 1), slice_at(*baseline, 1));
  EXPECT_NE(slice_at(*adjusted, 2), slice_at(*baseline, 2));
  EXPECT_EQ(slice_at(*adjusted, 3), slice_at(*baseline, 3));
  EXPECT_EQ(adjusted->windows.size(), baseline->windows.size());
}

constexpr std::string_view kDistrictJson = R"({"blocks": [], "grids": [{"id": 3,
    "origin": {"x": -40, "y": 8, "z": 0}, "yaw_degrees": 30.0, "pitch_degrees": 4.0, "roll_degrees": 8.0,
    "blocks": [{"primitive": "Panel", "cell": {"x": 1, "y": 2, "z": 3}, "size": {"x": 4, "y": 1, "z": 5}}],
    "walls": [{"node_a": {"x": 1, "y": 2, "z": 3}, "node_b": {"x": 11, "y": 2, "z": 3}, "length_a": 5, "length_b": 5,
               "thickness": 2}]}]})";

TEST(BlueprintWallsTest, AGridIsReadWithItsPoseBlocksAndWalls) {
  const auto grids = z13::building::primitives::ParseBlueprintGrids(kDistrictJson, z13::testing::ShippedPalette().value());
  ASSERT_TRUE(grids.has_value()) << grids.error();
  ASSERT_EQ(grids->size(), 1u);
  const z13::building::primitives::BlueprintGridPart& district = (*grids)[0];
  EXPECT_EQ(district.grid.id, 3u);
  EXPECT_EQ(district.grid.origin, Eigen::Vector3i(-40, 8, 0));
  EXPECT_FLOAT_EQ(district.grid.yaw_degrees, 30.f);
  EXPECT_FLOAT_EQ(district.grid.pitch_degrees, 4.f);
  EXPECT_FLOAT_EQ(district.grid.roll_degrees, 8.f);
  ASSERT_EQ(district.blocks.size(), 1u);
  EXPECT_EQ(district.blocks[0].grid, 3u);
  EXPECT_EQ(district.walls.size(), 1u);
  EXPECT_EQ(district.openings.size(), 1u);
}

TEST(BlueprintWallsTest, AGravityZoneIsReadFromTheBlueprint) {
  const auto zones = z13::building::primitives::ParseBlueprintGravityZones(R"({
    "gravity_zones": [{
      "footprint": [{"x": 0, "y": 0}, {"x": 2, "y": 0}, {"x": 0, "y": 2}],
      "roll_degrees": 30, "height": 4, "transition_width": 0.5,
      "gravity": {"x": 0, "y": -5, "z": -8}
    }]
  })");
  ASSERT_TRUE(zones.has_value()) << zones.error();
  ASSERT_EQ(zones->size(), 1u);
  EXPECT_EQ(zones->front().footprint.size(), 3u);
  EXPECT_EQ(zones->front().zone.angles.z(), 30.0);
  EXPECT_EQ(zones->front().zone.gravity, Eigen::Vector3d(0.0, -5.0, -8.0));
}

TEST(BlueprintWallsTest, AGridWithTheMainGridsIdOrARepeatedOneIsRefused) {
  const auto palette = z13::testing::ShippedPalette().value();
  EXPECT_FALSE(z13::building::primitives::ParseBlueprintGrids(R"({"grids": [{"id": 0}]})", palette).has_value());
  EXPECT_FALSE(z13::building::primitives::ParseBlueprintGrids(R"({"grids": [{"id": 2}, {"id": 2}]})", palette)
                   .has_value());
}

TEST(BlueprintWallsTest, ABlueprintWithoutWallsHasNone) {
  const auto walls = z13::building::primitives::ParseBlueprintWalls(R"({"blocks": []})");
  ASSERT_TRUE(walls.has_value()) << walls.error();
  EXPECT_TRUE(walls->empty());
}

TEST(BlueprintWallsTest, WallsMeetingAtANodeAreStitchedAndPlaceable) {
  const auto palette = z13::testing::ShippedPalette().value();
  const auto panels = BlueprintPanels(kBands, palette, BuildingTuning {});
  ASSERT_TRUE(panels.has_value()) << panels.error();
  ASSERT_EQ(panels->size(), kBands.size());

  const auto lone = z13::building::primitives::WallPanelBlock(kBands[0], palette);
  ASSERT_TRUE(lone.has_value()) << lone.error();
  EXPECT_NE((*panels)[0], *lone);

  EXPECT_TRUE(ValidateBlueprint({}, palette, BuildingTuning {}, *panels).has_value());
}

TEST(BlueprintWallsTest, AnOpeningCutsItsWallIntoPieces) {
  const std::string json = R"({"blocks": [], "walls": [
      {"node_a": {"x": 0, "y": 0, "z": 0}, "node_b": {"x": 20, "y": 0, "z": 0}, "length_a": 12, "length_b": 12,
       "thickness": 2, "openings": [{"kind": "Door", "offset": 8, "width": 4, "height": 8}]},
      {"node_a": {"x": 0, "y": 10, "z": 0}, "node_b": {"x": 20, "y": 10, "z": 0}, "length_a": 12, "length_b": 12,
       "thickness": 2}]})";
  const auto walls = z13::building::primitives::ParseBlueprintWalls(json);
  const auto openings = z13::building::primitives::ParseBlueprintOpenings(json);
  ASSERT_TRUE(walls.has_value()) << walls.error();
  ASSERT_TRUE(openings.has_value()) << openings.error();
  ASSERT_EQ(openings->size(), walls->size());
  ASSERT_EQ((*openings)[0].size(), 1u);
  EXPECT_EQ((*openings)[0][0].kind, z13::station::OpeningKind::kDoor);
  EXPECT_EQ((*openings)[0][0].offset, 8);
  EXPECT_EQ((*openings)[0][0].width, 4);
  EXPECT_TRUE((*openings)[1].empty());

  const auto palette = z13::testing::ShippedPalette().value();
  const auto panels = BlueprintPanels(*walls, palette, BuildingTuning {}, *openings);
  ASSERT_TRUE(panels.has_value()) << panels.error();
  constexpr size_t kPiecesAroundADoor = 4;  // beside it twice, over it, and the door's own panel
  EXPECT_EQ(panels->size(), kPiecesAroundADoor + 1);
}

TEST(BlueprintWallsTest, APanelOnABlockIsRefused) {
  const auto palette = z13::testing::ShippedPalette().value();
  const auto panels = BlueprintPanels(kBands, palette, BuildingTuning {});
  ASSERT_TRUE(panels.has_value()) << panels.error();
  const z13::station::Block floor {
      .spec = {.type_id = palette.Find("Floor").value().get().id, .size = {10, 10, 1}}, .cell = {5, 0, 0}};
  const std::vector<z13::station::Block> blocks {floor};
  const auto valid = ValidateBlueprint(blocks, palette, BuildingTuning {}, *panels);
  ASSERT_FALSE(valid.has_value());
  EXPECT_NE(valid.error().find("wall panel"), std::string::npos) << valid.error();
}


// A refused joint squares the walls' ends and leaves wedge-shaped gaps between them.
TEST(BlueprintWallsTest, TheWallsOfEveryShippedBlueprintAreStitchedWithoutRefusal) {
  const auto assets = z13::testing::SourceAssets();
  const auto scenes = primitives::BlueprintScenes(assets.ListAssets(primitives::BlueprintsDir()));
  for (const std::string& scene : scenes) {
    const auto walls = z13::testing::ShippedBlueprintWalls(scene);
    ASSERT_TRUE(walls.has_value()) << scene << ": " << walls.error();
    EXPECT_TRUE(BlueprintJointRefusals(*walls, BuildingTuning {}).empty()) << scene;
  }
}


// Writes the wall panels of the shipped hub, seams and openings as the scene derives them, to $Z13_DUMP_PANELS for
// blender/model_scripts/hub_blueprint.py (draw_dump); skipped without it.
TEST(BlueprintWallsTest, DumpPanels) {
  const char* path = std::getenv("Z13_DUMP_PANELS");
  if (path == nullptr) {
    GTEST_SKIP();
  }
  const auto palette = z13::testing::ShippedPalette().value();
  const auto walls = z13::testing::ShippedBlueprintWalls("hub").value();
  const auto openings = z13::testing::ShippedBlueprintOpenings("hub").value();
  const auto panels = BlueprintPanels(walls, palette, BuildingTuning {}, openings).value();
  std::ofstream out(path);
  out << "[";
  bool first_solid = true;
  for (const z13::station::Block& panel : panels) {
    const auto pose = z13::building::primitives::PoseOf(panel);
    const auto solids = z13::building::primitives::BlockSolids(
        palette, z13::building::primitives::ShapeKeyOf(panel.spec));
    for (const auto& solid : solids) {
      out << (first_solid ? "" : ",") << "[";
      first_solid = false;
      for (size_t i = 0; i < solid.vertices.size(); ++i) {
        const Eigen::Vector3f v = pose.origin.cast<float>() + pose.rotation.cast<float>() * solid.vertices[i];
        out << (i ? "," : "") << std::format("[{},{},{}]", v.x(), v.y(), v.z());
      }
      out << "]";
    }
  }
  out << "]";
}

}  // namespace
}  // namespace z13::building
