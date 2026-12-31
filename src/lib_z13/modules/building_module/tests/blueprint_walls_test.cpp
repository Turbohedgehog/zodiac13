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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <primitives/blueprint.h>
#include <primitives/geometry.h>
#include <primitives/occupancy.h>
#include <primitives/placement.h>
#include <primitives/wall_opening.h>
#include <primitives/wall_panel.h>
#include <rooms/room_builder.h>
#include <station_graph/graph_editor.h>
#include <station_graph/graph_geometry.h>
#include <z13_tests/shipped_station.h>
#include <z13_settings/building_tuning.h>

#include "../src/blueprint_walls.h"
#include "../src/build_validation.h"
#include "../src/graph_blueprint.h"
#include "../src/graph_route_blueprint.h"
#include "../src/graph_slab_clipping.h"
#include "../src/graph_station_blueprint.h"

namespace z13::building {
namespace {

using z13::building::primitives::WallGeometry;
using z13::editor::graph::ProfileCoordinates;
using z13::station::WallAxis;

constexpr int kFloorStick = 1;
constexpr int kBandWidth = 4;
constexpr int kProfileEndTransitionCells = 2;

struct ProfileCellOrder {
  bool operator()(const Eigen::Vector2i& a, const Eigen::Vector2i& b) const {
    return a.x() == b.x() ? a.y() < b.y() : a.x() < b.x();
  }
};

std::set<Eigen::Vector2i, ProfileCellOrder> ProfileSliceAt(const z13::editor::graph::ProfileRoomSurfaces& surfaces, int x) {
  std::set<Eigen::Vector2i, ProfileCellOrder> slice;
  for (const auto& face : surfaces.walls) {
    for (const auto& point : face) {
      if (point.x() == x) {
        slice.emplace(point.y(), point.z());
      }
    }
  }
  return slice;
}

auto WallsWithOpenings(const primitives::BlueprintGridPart& part) {
  std::vector<std::pair<WallGeometry, std::vector<station::WallOpening>>> walls;
  for (std::size_t index = 0; index < part.walls.size(); ++index) {
    if (!part.openings[index].empty()) {
      walls.emplace_back(part.walls[index], part.openings[index]);
    }
  }
  return walls;
}

auto OpeningFootprints(const primitives::BlueprintGridPart& part) {
  std::vector<std::array<int, 8>> footprints;
  for (std::size_t index = 0; index < part.walls.size(); ++index) {
    const auto& wall = part.walls[index];
    Eigen::Vector3i span = wall.node_b - wall.node_a;
    const auto axis = static_cast<int>(wall.stick_a.axis);
    span[axis] = 0;
    const int steps = primitives::WallSteps(wall);
    if (steps <= 0) {
      continue;
    }
    const Eigen::Vector3i unit = span / steps;
    const int direction = std::clamp(wall.stick_a.length, -1, 1);
    for (const auto& opening : part.openings[index]) {
      Eigen::Vector3i start = wall.node_a + unit * opening.offset;
      start[axis] += direction * opening.sill;
      Eigen::Vector3i end = start + unit * opening.width;
      if ((end.array() < start.array()).any()) {
        std::swap(start, end);
      }
      footprints.push_back({start.x(), start.y(), start.z(), end.x(), end.y(), end.z(),
                            static_cast<int>(opening.kind), opening.height});
    }
  }
  std::ranges::sort(footprints);
  return footprints;
}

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
  route.profile = std::vector<ProfileCoordinates> {{-kChamfer, -kHalf}, {kChamfer, -kHalf}, {kHalf, -kChamfer}, {kHalf, kChamfer},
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
      .profile = std::vector<ProfileCoordinates> {
          {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {0.0, 0.0}, {-0.5, 0.5}}};
  primitives::BlueprintGridPart part;
  ASSERT_TRUE(graph::AppendProfileWalls(route, *palette, part));
  ASSERT_EQ(part.blocks.size(), 2 * route.profile->size());

  route.profile = std::vector<ProfileCoordinates> {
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
      .profile = std::vector<ProfileCoordinates> {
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
      .profile = std::vector<ProfileCoordinates> {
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
      .profile = std::vector<ProfileCoordinates> {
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
      .profile = std::vector<ProfileCoordinates> {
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
  using Point = ProfileCoordinates;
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
  EXPECT_EQ(WallsWithOpenings(*rebuilt), WallsWithOpenings(*baseline));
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
  const auto baseline_preview = graph::BuildProfileRoomPreview(context, *palette);
  ASSERT_TRUE(baseline) << baseline.error();
  ASSERT_TRUE(baseline_preview) << baseline_preview.error();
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
  EXPECT_NE(rebuilt->blocks, baseline->blocks);
  EXPECT_EQ(WallsWithOpenings(*rebuilt), WallsWithOpenings(*baseline));

  const int end_x = room.box.origin.x() + 1;
  EXPECT_EQ(ProfileSliceAt(*preview, end_x), ProfileSliceAt(*baseline_preview, end_x));
  EXPECT_NE(ProfileSliceAt(*preview, end_x + kProfileEndTransitionCells),
            ProfileSliceAt(*baseline_preview, end_x + kProfileEndTransitionCells));
}

TEST(BlueprintWallsTest, StraightProfileEndTransitionsSupportTriangleAndClockwiseOctagon) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  graph::ProfileRoomContext context {.graph = *source, .schema = *schema, .room_id = "command"};
  const auto baseline_preview = graph::BuildProfileRoomPreview(context, *palette);
  const auto baseline_blueprint = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(baseline_preview) << baseline_preview.error();
  ASSERT_TRUE(baseline_blueprint) << baseline_blueprint.error();
  const auto index = graph::FindNode(context.graph, context.room_id);
  ASSERT_TRUE(index);
  auto& room = context.graph.nodes[*index];
  if (!room.features) {
    room.features.emplace();
  }
  const std::vector<std::vector<ProfileCoordinates>> outlines {
      {{-0.5, -0.5}, {0.5, -0.5}, {0.0, 0.5}},
      {{-0.5, -0.35}, {-0.5, 0.35}, {-0.35, 0.5}, {0.35, 0.5}, {0.5, 0.35},
       {0.5, -0.35}, {0.35, -0.5}, {-0.35, -0.5}}};
  const int end_x = room.box.origin.x() + 1;
  const auto rectangular_end = ProfileSliceAt(*baseline_preview, end_x);
  ASSERT_FALSE(rectangular_end.empty());
  const auto [min_y_point, max_y_point] =
      std::ranges::minmax(rectangular_end, {}, [](const Eigen::Vector2i& point) { return point.x(); });
  const auto [min_z_point, max_z_point] =
      std::ranges::minmax(rectangular_end, {}, [](const Eigen::Vector2i& point) { return point.y(); });
  for (const auto& outline : outlines) {
    room.features->straight_profile = outline;
    const auto preview = graph::BuildProfileRoomPreview(context, *palette);
    ASSERT_TRUE(preview) << preview.error();
    const auto endpoint = ProfileSliceAt(*preview, end_x);
    EXPECT_TRUE(std::ranges::all_of(rectangular_end, [&](const auto& point) { return endpoint.contains(point); }));
    EXPECT_TRUE(std::ranges::all_of(endpoint, [&](const auto& point) {
      if (rectangular_end.contains(point)) {
        return true;
      }
      const bool on_side = point.x() == min_y_point.x() || point.x() == max_y_point.x();
      const bool on_deck = point.y() == min_z_point.y() || point.y() == max_z_point.y();
      return on_side || on_deck;
    }));
    bool has_changed_interior_slice = false;
    const int far_end_x = room.box.origin.x() + room.box.size.x() - 1;
    for (int x = end_x + 1; x < far_end_x; ++x) {
      if (ProfileSliceAt(*preview, x) != ProfileSliceAt(*baseline_preview, x)) {
        has_changed_interior_slice = true;
        break;
      }
    }
    EXPECT_TRUE(has_changed_interior_slice);
    const auto blueprint = graph::BuildGraphBlueprint(context.graph, *schema, *palette, palette->max_size_cells);
    ASSERT_TRUE(blueprint) << blueprint.error();
    EXPECT_NE(blueprint->blocks, baseline_blueprint->blocks);
  }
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

TEST(BlueprintWallsTest, BridgeProfileTrimsTheWallAroundAnUnchangedWindowAperture) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  const auto room_index = graph::FindNode(*source, "bridge");
  ASSERT_TRUE(room_index);
  auto edited = *source;
  auto& room = edited.nodes[*room_index];
  const graph::Route base_route = graph::StraightRoomRoute(room, *schema);
  room.features->straight_profile = *base_route.profile;
  const double roof_drop = station::kCellSize / base_route.profile_height;
  (*room.features->straight_profile)[2][1] -= roof_drop;
  (*room.features->straight_profile)[3][1] -= roof_drop;

  const graph::ProfileRoomContext base_context {.graph = *source, .schema = *schema, .room_id = room.id};
  const graph::ProfileRoomContext edited_context {.graph = edited, .schema = *schema, .room_id = room.id};
  const auto base_preview = graph::BuildProfileRoomPreview(base_context, *palette);
  const auto edited_preview = graph::BuildProfileRoomPreview(edited_context, *palette);
  ASSERT_TRUE(base_preview) << base_preview.error();
  ASSERT_TRUE(edited_preview) << edited_preview.error();
  ASSERT_FALSE(base_preview->windows.empty());
  EXPECT_EQ(edited_preview->windows, base_preview->windows);

  const auto base_blueprint = graph::BuildGraphBlueprint(*source, *schema, *palette, palette->max_size_cells);
  const auto edited_blueprint = graph::BuildGraphBlueprint(edited, *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(base_blueprint) << base_blueprint.error();
  ASSERT_TRUE(edited_blueprint) << edited_blueprint.error();
  EXPECT_NE(edited_blueprint->walls, base_blueprint->walls);
  auto base_panels = BlueprintPanels(base_blueprint->walls, *palette, BuildingTuning {}, base_blueprint->openings);
  auto edited_panels = BlueprintPanels(edited_blueprint->walls, *palette, BuildingTuning {}, edited_blueprint->openings);
  ASSERT_TRUE(base_panels) << base_panels.error();
  ASSERT_TRUE(edited_panels) << edited_panels.error();
  const auto glass_panels = [](const auto& panels) {
    std::vector<station::Block> glass;
    for (const auto& block : panels) {
      if (block.spec.type_id == station::kGlassPanelPrimitiveId) {
        glass.push_back(block);
      }
    }
    return glass;
  };
  EXPECT_TRUE(std::ranges::is_permutation(glass_panels(*edited_panels), glass_panels(*base_panels)));

  std::size_t trimmed_window_walls = 0;
  const int bridge_low_y = room.box.origin.y() + 1;
  const int bridge_high_y = room.box.origin.y() + room.box.size.y() - 1;
  for (std::size_t i = 0; i < edited_blueprint->walls.size(); ++i) {
    if (edited_blueprint->openings[i].empty()) {
      continue;
    }
    const auto& wall = edited_blueprint->walls[i];
    const bool on_bridge_side = wall.node_a.y() == bridge_low_y || wall.node_a.y() == bridge_high_y;
    const bool within_bridge_run = wall.node_a.x() >= room.box.origin.x() &&
                                   wall.node_b.x() <= room.box.origin.x() + room.box.size.x();
    if (wall.node_a.x() == wall.node_b.x() || !on_bridge_side || !within_bridge_run) {
      continue;
    }
    const auto& openings = edited_blueprint->openings[i];
    ASSERT_EQ(openings.size(), 1u);
    if (openings.front().kind != station::OpeningKind::kWindow) {
      continue;
    }
    ++trimmed_window_walls;
    EXPECT_EQ(wall.node_a.x(), room.box.origin.x() + 2);
    EXPECT_EQ(wall.node_b.x(), room.box.origin.x() + room.box.size.x() - 2);
    EXPECT_EQ(wall.stick_a.length, graph::HeightOf(room, *schema) - 1);
    EXPECT_EQ(wall.stick_b.length, graph::HeightOf(room, *schema) - 1);
    EXPECT_EQ(openings.front().offset, 1);
    EXPECT_EQ(openings.front().sill, 2);
  }
  EXPECT_EQ(trimmed_window_walls, 2u);
}

TEST(BlueprintWallsTest, AProfileReplacesPlainSideWallsAndRetainsWindowWalls) {
  namespace graph = z13::editor::graph;
  auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();

  const auto index = graph::FindNode(*source, "bridge");
  ASSERT_TRUE(index);
  auto& bridge = source->nodes[*index];
  ASSERT_TRUE(bridge.features);
  std::erase_if(bridge.features->wall_inserts, [](const auto& insert) {
    return insert.axis == 1 && insert.side < 0;
  });

  const BuildingTuning tuning;
  auto before = graph::BuildGraphBlueprint(*source, *schema, *palette, tuning.max_block_cells);
  ASSERT_TRUE(before) << before.error();
  bridge.features->straight_profile = std::vector<ProfileCoordinates> {
      {-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {0.0, 0.5}, {-0.5, 0.0}};
  auto after = graph::BuildGraphBlueprint(*source, *schema, *palette, tuning.max_block_cells);
  ASSERT_TRUE(after) << after.error();

  const auto find_side = [&](const auto& part, int y) {
    return std::ranges::find_if(part.walls, [&](const auto& wall) {
      return wall.node_a.x() == bridge.box.origin.x() + 1 && wall.node_b.x() > wall.node_a.x() &&
             wall.node_a.y() == y && wall.node_b.y() == y;
    });
  };
  const int low_y = bridge.box.origin.y() + 1;
  const int high_y = bridge.box.origin.y() + bridge.box.size.y() - 1;
  ASSERT_NE(find_side(*before, low_y), before->walls.end());
  EXPECT_EQ(find_side(*after, low_y), after->walls.end());
  const auto window_wall = find_side(*after, high_y);
  ASSERT_NE(window_wall, after->walls.end());
  EXPECT_FALSE(after->openings[window_wall - after->walls.begin()].empty());
}

TEST(BlueprintWallsTest, WholeHelixProfileKeepsTerminalPassagesAndWindowWalls) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  const auto index = graph::FindNode(*source, "spine-helix");
  ASSERT_TRUE(index);
  const auto& room = source->nodes[*index];
  const auto original = *room.features->gravity_route;
  ASSERT_TRUE(original.profile);
  auto edited_outline = *original.profile;
  edited_outline[4][0] = 0.15;
  edited_outline[5][0] = -0.15;

  graph::GraphEditor editor(*source, *schema);
  const graph::RouteProfileSection edit {.width = original.profile_width,
                                         .height = original.profile_height,
                                         .profile = edited_outline};
  ASSERT_TRUE(editor.ApplyRoomRouteProfile(room.id, edit));
  const auto& edited_room = editor.graph().nodes[*index];
  const auto& edited_route = *edited_room.features->gravity_route;
  ASSERT_TRUE(edited_route.profile_sections);
  ASSERT_EQ(edited_route.profile_sections->size(), 1u);
  EXPECT_EQ(edited_route.profile, original.profile);
  EXPECT_EQ(edited_route.profile_sections->front().links, original.links);

  graph::ProfileRoomContext original_context {.graph = *source, .schema = *schema, .room_id = room.id};
  graph::ProfileRoomContext edited_context {.graph = editor.graph(), .schema = *schema, .room_id = room.id};
  const auto original_preview = graph::BuildProfileRoomPreview(original_context, *palette);
  const auto edited_preview = graph::BuildProfileRoomPreview(edited_context, *palette);
  ASSERT_TRUE(original_preview) << original_preview.error();
  ASSERT_TRUE(edited_preview) << edited_preview.error();
  EXPECT_EQ(edited_preview->windows, original_preview->windows);
  const int start_x = room.box.origin.x() +
                      static_cast<int>(std::lround(original.nodes.front().position[0] / station::kCellSize));
  const int end_x = room.box.origin.x() +
                    static_cast<int>(std::lround(original.nodes.back().position[0] / station::kCellSize));
  const int first_interior_x = room.box.origin.x() +
                               static_cast<int>(std::lround(original.nodes[1].position[0] / station::kCellSize));
  EXPECT_EQ(ProfileSliceAt(*edited_preview, start_x), ProfileSliceAt(*original_preview, start_x));
  EXPECT_NE(ProfileSliceAt(*edited_preview, first_interior_x), ProfileSliceAt(*original_preview, first_interior_x));
  EXPECT_EQ(ProfileSliceAt(*edited_preview, end_x), ProfileSliceAt(*original_preview, end_x));

  const auto original_blueprint = graph::BuildGraphBlueprint(*source, *schema, *palette, palette->max_size_cells);
  const auto edited_blueprint =
      graph::BuildGraphBlueprint(editor.graph(), *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(original_blueprint) << original_blueprint.error();
  ASSERT_TRUE(edited_blueprint) << edited_blueprint.error();
  EXPECT_NE(edited_blueprint->blocks, original_blueprint->blocks);
  EXPECT_EQ(WallsWithOpenings(*edited_blueprint), WallsWithOpenings(*original_blueprint));

  namespace rooms = z13::station::rooms;
  graph::GeneratedSlabRange slabs;
  const auto compiled = graph::CompileStationGraph(editor.graph(), *schema, *palette,
                                                   palette->max_size_cells, &slabs);
  ASSERT_TRUE(compiled) << compiled.error();
  auto part = compiled->main;
  const auto panels = BlueprintPanels(part.walls, *palette, BuildingTuning {}, part.openings);
  ASSERT_TRUE(panels) << panels.error();
  ClipGraphSlabs(part, slabs, *panels, *palette);
  rooms::RoomSources sources;
  for (const auto blocks : {std::span<const station::Block>(part.blocks),
                            std::span<const station::Block>(*panels)}) {
    for (const auto& block : blocks) {
      rooms::AddBlockSources(block, *palette, sources);
    }
  }
  const auto topology = rooms::BuildRooms(sources);
  ASSERT_TRUE(topology) << topology.error();
  for (const Eigen::Vector3i point : {Eigen::Vector3i {49, 0, 8}, Eigen::Vector3i {52, 0, 8},
                                      Eigen::Vector3i {300, 0, 8}, Eigen::Vector3i {304, 0, 8}}) {
    const auto containing_room = topology->RoomAt(point);
    ASSERT_TRUE(containing_room) << point.transpose();
    EXPECT_NE(*containing_room, rooms::kVacuumRoom) << point.transpose();
  }
}

TEST(BlueprintWallsTest, SingleLinkProfileTransitionsKeepBothEndsAndFitInsideTheRoute) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();
  const auto room_index = graph::FindNode(*source, "spine-helix");
  ASSERT_TRUE(room_index);
  auto single_graph = *source;
  auto& room = single_graph.nodes[*room_index];
  graph::Route& route = *room.features->gravity_route;
  const graph::Route authored = route;
  const auto start = std::ranges::find(authored.nodes, authored.links.front().from, &graph::RouteNode::id);
  const auto end = std::ranges::find(authored.nodes, authored.links.back().to, &graph::RouteNode::id);
  ASSERT_NE(start, authored.nodes.end());
  ASSERT_NE(end, authored.nodes.end());
  route.nodes = {*start, *end};
  route.links = {{.from = start->id, .to = end->id}};
  route.profile_sections.reset();
  const graph::Route original = route;
  auto edited_outline = *route.profile;
  edited_outline[4][0] = 0.15;
  edited_outline[5][0] = -0.15;
  graph::GraphEditor editor(single_graph, *schema);
  const graph::RouteProfileSection edit {.width = route.profile_width,
                                         .height = route.profile_height,
                                         .profile = edited_outline};
  ASSERT_TRUE(editor.ApplyRoomRouteProfile(room.id, edit));
  const auto& edited_route = *editor.graph().nodes[*room_index].features->gravity_route;
  ASSERT_TRUE(edited_route.profile_sections);
  ASSERT_EQ(edited_route.profile_sections->front().links, original.links);
  EXPECT_EQ(edited_route.nodes, original.nodes);
  EXPECT_EQ(edited_route.links, original.links);

  const graph::ProfileRoomContext base_context {.graph = single_graph, .schema = *schema, .room_id = room.id};
  const graph::ProfileRoomContext edited_context {.graph = editor.graph(), .schema = *schema, .room_id = room.id};
  const auto base = graph::BuildProfileRoomPreview(base_context, *palette);
  const auto changed = graph::BuildProfileRoomPreview(edited_context, *palette);
  ASSERT_TRUE(base) << base.error();
  ASSERT_TRUE(changed) << changed.error();
  const int start_x = room.box.origin.x() + static_cast<int>(std::lround(start->position[0] / station::kCellSize));
  const int end_x = room.box.origin.x() + static_cast<int>(std::lround(end->position[0] / station::kCellSize));
  const int middle_x = room.box.origin.x() +
                       static_cast<int>(std::lround((start->position[0] + end->position[0]) /
                                                    (2.0 * station::kCellSize)));
  EXPECT_EQ(ProfileSliceAt(*changed, start_x), ProfileSliceAt(*base, start_x));
  EXPECT_NE(ProfileSliceAt(*changed, middle_x), ProfileSliceAt(*base, middle_x));
  EXPECT_EQ(ProfileSliceAt(*changed, end_x), ProfileSliceAt(*base, end_x));
  primitives::BlueprintGridPart route_panels;
  ASSERT_TRUE(graph::AppendProfileWalls(edited_route, *palette, route_panels));
  ASSERT_FALSE(route_panels.blocks.empty());
  const int local_start_x = static_cast<int>(std::lround(start->position[0] / station::kCellSize));
  const int local_end_x = static_cast<int>(std::lround(end->position[0] / station::kCellSize));
  for (const auto& block : route_panels.blocks) {
    const auto occupied = primitives::OccupiedCells(block);
    EXPECT_GE(occupied.min.x(), std::min(local_start_x, local_end_x));
    EXPECT_LE(occupied.End().x(), std::max(local_start_x, local_end_x) + 1);
  }

  const auto base_blueprint = graph::BuildGraphBlueprint(single_graph, *schema, *palette, palette->max_size_cells);
  const auto edited_blueprint = graph::BuildGraphBlueprint(editor.graph(), *schema, *palette, palette->max_size_cells);
  ASSERT_TRUE(base_blueprint) << base_blueprint.error();
  ASSERT_TRUE(edited_blueprint) << edited_blueprint.error();
  EXPECT_NE(edited_blueprint->blocks, base_blueprint->blocks);
  EXPECT_EQ(WallsWithOpenings(*edited_blueprint), WallsWithOpenings(*base_blueprint));

  graph::Route short_route = original;
  short_route.nodes = {{.id = "short-start"}, {.id = "short-end", .position = {station::kCellSize, 0, 0}}};
  short_route.links = {{.from = "short-start", .to = "short-end"}};
  short_route.profile_sections = std::vector {graph::RouteProfileSection {
      .links = short_route.links, .width = short_route.profile_width, .height = short_route.profile_height,
      .profile = edited_outline}};
  primitives::BlueprintGridPart rejected_part;
  const auto rejected = graph::AppendProfileWalls(short_route, *palette, rejected_part);
  ASSERT_FALSE(rejected);
  EXPECT_EQ(rejected.error(), "the route link is too short for two distinct profile transitions on the grid");
  EXPECT_TRUE(rejected_part.blocks.empty());
}

TEST(BlueprintWallsTest, BridgeProfileTransitionsKeepTheRoomSealed) {
  namespace graph = z13::editor::graph;
  namespace rooms = z13::station::rooms;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();

  const std::vector<std::vector<ProfileCoordinates>> profiles {
      {{-0.5, -0.5}, {0.375494, -0.318182}, {0.5, 0.5}, {-0.5, 0.5}},
      {{-0.5, -0.5}, {0.5, -0.495868}, {0.5, 0.5}, {-0.003234, 0.5}, {-0.496137, 0.014463}},
      {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {0.025692, 0.5}, {-0.5, 0.018595}},
      {{-0.25, -0.5}, {0.25, -0.5}, {0.5, -0.25}, {0.5, 0.25},
       {0.25, 0.5}, {-0.25, 0.5}, {-0.5, 0.25}, {-0.5, -0.25}}};
  const BuildingTuning tuning;
  const Eigen::Vector3i bridge_interior {-79, -1, 10};
  for (const auto& outline : profiles) {
    SCOPED_TRACE(::testing::PrintToString(outline));
    auto candidate = *source;
    const auto room_index = graph::FindNode(candidate, "bridge");
    ASSERT_TRUE(room_index);
    auto& bridge = candidate.nodes[*room_index];
    ASSERT_TRUE(bridge.features);
    bridge.features->straight_profile = outline;

    graph::GeneratedSlabRange slabs;
    auto scene = graph::CompileStationGraph(candidate, *schema, *palette, tuning.max_block_cells, &slabs);
    ASSERT_TRUE(scene) << scene.error();
    auto& part = scene->main;
    const int outer_y_low = bridge.box.origin.y();
    const int outer_y_high = bridge.box.origin.y() + bridge.box.size.y();
    const int outer_z_low = bridge.box.origin.z();
    const int outer_z_high = bridge.box.origin.z() + 1 + graph::HeightOf(bridge, *schema) + 1;
    std::size_t profile_panels = 0;
    for (const auto& block : part.blocks) {
      const auto cells = z13::building::primitives::OccupiedCells(block);
      if (!block.spec.HasCorners() || cells.min.x() <= bridge.box.origin.x() ||
          cells.End().x() >= bridge.box.origin.x() + bridge.box.size.x() || cells.min.y() >= outer_y_high ||
          cells.End().y() <= outer_y_low) {
        continue;
      }
      ++profile_panels;
      EXPECT_GE(cells.min.y(), outer_y_low) << block.cell.transpose();
      EXPECT_LE(cells.End().y(), outer_y_high) << block.cell.transpose();
      EXPECT_GE(cells.min.z(), outer_z_low) << block.cell.transpose();
      EXPECT_LE(cells.End().z(), outer_z_high) << block.cell.transpose();
    }
    EXPECT_GT(profile_panels, 0);
    const auto panels = BlueprintPanels(part.walls, *palette, tuning, part.openings);
    ASSERT_TRUE(panels) << panels.error();
    ClipGraphSlabs(part, slabs, *panels, *palette);

    rooms::RoomSources sources;
    for (const auto blocks : {std::span<const station::Block>(part.blocks), std::span<const station::Block>(*panels)}) {
      for (const auto& block : blocks) {
        rooms::AddBlockSources(block, *palette, sources);
      }
    }
    const auto topology = rooms::BuildRooms(sources);
    ASSERT_TRUE(topology) << topology.error();
    const auto room = topology->RoomAt(bridge_interior);
    ASSERT_TRUE(room);
    EXPECT_NE(*room, rooms::kVacuumRoom);
  }

  auto expanded = *source;
  const auto room_index = graph::FindNode(expanded, "bridge");
  ASSERT_TRUE(room_index);
  auto& bridge = expanded.nodes[*room_index];
  ASSERT_TRUE(bridge.features);
  bridge.features->straight_profile = profiles[1];
  bridge.features->straight_profile_size = std::array {7.0, 3.5};
  const auto expanded_blueprint = graph::BuildGraphBlueprint(expanded, *schema, *palette, tuning.max_block_cells);
  ASSERT_TRUE(expanded_blueprint) << expanded_blueprint.error();
  const int original_low_y = bridge.box.origin.y();
  const int original_high_y = bridge.box.origin.y() + bridge.box.size.y();
  EXPECT_TRUE(std::ranges::any_of(expanded_blueprint->blocks, [&](const auto& block) {
    if (!block.spec.HasCorners()) {
      return false;
    }
    const auto cells = z13::building::primitives::OccupiedCells(block);
    return cells.min.x() > bridge.box.origin.x() &&
           cells.End().x() < bridge.box.origin.x() + bridge.box.size.x() &&
           (cells.min.y() < original_low_y || cells.End().y() > original_high_y);
  }));
}

TEST(BlueprintWallsTest, CommandProfileTransitionsKeepTheRoomSealedAndPreserveOpenings) {
  namespace graph = z13::editor::graph;
  namespace rooms = z13::station::rooms;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  ASSERT_TRUE(palette) << palette.error();

  auto candidate = *source;
  const auto room_index = graph::FindNode(candidate, "command");
  ASSERT_TRUE(room_index);
  auto& command = candidate.nodes[*room_index];
  if (!command.features) {
    command.features.emplace();
  }
  const std::vector<std::vector<ProfileCoordinates>> profiles {
      {{-0.5, -0.5}, {0.5, -0.5}, {0.280347, 0.42692}, {-0.135838, 0.431792}, {-0.421387, 0.21924}},
      {{-0.5, -0.35}, {-0.5, 0.35}, {-0.35, 0.5}, {0.35, 0.5}, {0.5, 0.35},
       {0.5, -0.35}, {0.35, -0.5}, {-0.35, -0.5}}};
  const BuildingTuning tuning;
  const auto baseline = graph::CompileStationGraph(*source, *schema, *palette, tuning.max_block_cells);
  ASSERT_TRUE(baseline) << baseline.error();
  for (const auto& profile : profiles) {
    SCOPED_TRACE(::testing::PrintToString(profile));
    command.features->straight_profile = profile;
    graph::GeneratedSlabRange slabs;
    auto scene = graph::CompileStationGraph(candidate, *schema, *palette, tuning.max_block_cells, &slabs);
    ASSERT_TRUE(scene) << scene.error();
    auto& part = scene->main;
    EXPECT_EQ(OpeningFootprints(part), OpeningFootprints(baseline->main));

    const auto panels = BlueprintPanels(part.walls, *palette, tuning, part.openings);
    ASSERT_TRUE(panels) << panels.error();
    ClipGraphSlabs(part, slabs, *panels, *palette);
    rooms::RoomSources sources;
    for (const auto blocks : {std::span<const station::Block>(part.blocks),
                              std::span<const station::Block>(*panels)}) {
      for (const auto& block : blocks) {
        rooms::AddBlockSources(block, *palette, sources);
      }
    }
    const auto topology = rooms::BuildRooms(sources);
    ASSERT_TRUE(topology) << topology.error();
    const Eigen::Vector3i interior = command.box.origin +
        Eigen::Vector3i {command.box.size.x() / 2, command.box.size.y() / 2, graph::HeightOf(command, *schema) / 2};
    const auto room = topology->RoomAt(interior);
    ASSERT_TRUE(room) << interior.transpose();
    EXPECT_NE(*room, rooms::kVacuumRoom) << interior.transpose();
  }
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
    std::set<Eigen::Vector2i, ProfileCellOrder> slice;
    for (const auto& face : surfaces.walls) {
      for (const auto& point : face) {
        if (point.x() == x) {
          slice.emplace(point.y(), point.z());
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

TEST(BlueprintWallsTest, ProfileSectionStitchesDifferentVertexCountsAndWinding) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto palette = z13::testing::ShippedPalette();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(palette) << palette.error();
  const auto index = graph::FindNode(*source, "spine-helix");
  ASSERT_TRUE(index);
  ASSERT_TRUE(source->nodes[*index].features && source->nodes[*index].features->gravity_route);
  graph::Route route = *source->nodes[*index].features->gravity_route;
  ASSERT_TRUE(route.profile);
  ASSERT_GE(route.links.size(), 3u);
  const auto append_faces = [&](const graph::Route& candidate) {
    z13::building::primitives::BlueprintGridPart part;
    std::vector<z13::building::primitives::Triangle> faces;
    const auto added = graph::AppendProfileWalls(candidate, *palette, part, graph::ProfileWallOptions {
        .inner_faces = &faces, .prototype = true});
    return std::pair {added, faces};
  };
  const auto baseline = append_faces(route);
  ASSERT_TRUE(baseline.first) << baseline.first.error();

  std::vector<ProfileCoordinates> triangle {
      {-0.5, -0.5}, {0.5, -0.5}, {0.0, 0.5}};
  route.profile_sections = std::vector {graph::RouteProfileSection {
      .links = {route.links[1], route.links[2]}, .width = route.profile_width, .height = route.profile_height,
      .profile = triangle}};
  const auto canonical = append_faces(route);
  ASSERT_TRUE(canonical.first) << canonical.first.error();

  std::ranges::reverse(triangle);
  std::rotate(triangle.begin(), triangle.begin() + 1, triangle.end());
  route.profile_sections->front().profile = triangle;
  const auto adjusted = append_faces(route);
  ASSERT_TRUE(adjusted.first) << adjusted.first.error();
  EXPECT_EQ(adjusted.second, canonical.second);
  EXPECT_NE(canonical.second, baseline.second);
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
