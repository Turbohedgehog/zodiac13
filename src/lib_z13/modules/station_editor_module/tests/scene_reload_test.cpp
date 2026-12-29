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
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Dense>

#include <lib_core/commands/command_registry.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/math.h>
#include <player/gameplay_entities.h>
#include <primitives/lights.h>
#include <primitives/palette.h>
#include <primitives/placement.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gui/gui_panels.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/station/block.h>
#include <z13/components/station/door.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/wall.h>
#include <z13_tests/shipped_station.h>
#include "../../building_module/src/graph_blueprint.h"
#include <station_graph/graph_geometry.h>
#include <station_graph/graph_json.h>
#include <station_graph/property_schema.h>
#include <rooms/room_cache.h>
#include <z13/components/station/rooms.h>
#include <z13_settings/building_tuning.h>

#include "../../z13_module/tests/support/z13_test_world.h"
#include "editor_test_support.h"

namespace z13::station_editor {
namespace {

using z13::testing::Z13TestWorld;

constexpr std::string_view kEditorTagName = "editor";
constexpr std::string_view kScene = z13::testing::kPrototypeGraph;
constexpr std::string_view kMarkerName = "ReloadMarker";
constexpr float kMovedBy = 3.F;
constexpr float kPoseTolerance = 1e-4F;  // a position is copied, not computed: only float noise

CommandResult Reload(Z13TestWorld& test_world, std::string_view scene = {}) {
  rfl::Generic::Object arguments;
  arguments["scene"] = rfl::Generic(std::string(scene));
  std::optional<CommandResult> reply;
  const Status submitted = SubmitCommand(test_world.World(), {.tags = {std::string(kEditorTagName)}},
                                         "editor_reload_scene", rfl::Generic(std::move(arguments)),
                                         [&reply](CommandResult result) { reply = std::move(result); });
  if (!submitted) {
    return std::unexpected(submitted.error());
  }
  test_world.Tick();
  return reply.value_or(std::unexpected("no reply"));
}

flecs::entity LocalPlayerEntity(Z13TestWorld& test_world) {
  const auto id = test_world.World().get<z13::gameplay::LocalPlayer>().id;
  return test_world.World().lookup(z13::gameplay::PlayerEntityName(id.value()).c_str());
}

TEST(SceneReloadTest, TheSceneIsBuiltAgainAndThePlayerStaysWhereItStood) {
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), std::string(kScene)});
  test_world.Tick();
  flecs::world world = test_world.World();
  const int blocks = world.count<z13::station::Block>();
  ASSERT_GT(blocks, 0);
  Eigen::Matrix4f moved = LocalPlayerEntity(test_world).get<Eigen::Matrix4f>();
  moved(0, 3) += kMovedBy;
  LocalPlayerEntity(test_world).set<Eigen::Matrix4f>(moved);
  world.entity(kMarkerName.data()).add<z13::flecs_tools::StateEntity>();

  const CommandResult reply = Reload(test_world);
  test_world.Tick();  // Gameplay is added
  test_world.Tick();  // the player is put back

  ASSERT_TRUE(reply) << reply.error();
  EXPECT_TRUE(world.has<z13::gameplay::Gameplay>());
  EXPECT_FALSE(world.lookup(kMarkerName.data()).is_valid()) << "the old scene is gone";
  EXPECT_EQ(world.count<z13::station::Block>(), blocks);
  // Only across the floor: the player settles under gravity after the restart.
  const Eigen::Matrix4f after = LocalPlayerEntity(test_world).get<Eigen::Matrix4f>();
  const Eigen::Vector2f where = after.block<2, 1>(0, 3);
  const Eigen::Vector2f expected = moved.block<2, 1>(0, 3);
  EXPECT_TRUE(where.isApprox(expected, kPoseTolerance));
}

TEST(SceneReloadTest, AppliesAndUndoesProfilePanelsWithoutReplacingTheDiscoveryGrids) {
  const std::string scene(z13::testing::kDiscoveryScene);
  const std::string room_id = "spine-helix";
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), scene});
  test_world.Tick();
  auto world = test_world.World();
  const auto grid = station::MainGridEntity(world);
  ASSERT_TRUE(grid.is_valid());
  const auto grids = world.count<station::Grid>();
  ASSERT_GT(grids, 1);
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(scene)}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_window"));
  const auto original = RunCommand(test_world, "editor_show");
  ASSERT_TRUE(original);
  ASSERT_TRUE(RunCommand(test_world, "editor_profile", {{"id", rfl::Generic(room_id)}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_profile_links", {{"count", rfl::Generic(std::int64_t {2})}}));
  constexpr auto kScale = z13::gui::kProfileCanvasCoordinateScale;
  for (const std::int64_t index : {4, 5}) {
    const auto x = index == 4 ? kScale / 10 : -kScale / 10;
    ASSERT_TRUE(RunCommand(test_world, "editor_profile_vertex",
                           {{"index", rfl::Generic(index)}, {"x", rfl::Generic(x)}, {"y", rfl::Generic(kScale / 2)}}));
  }
  const auto applied = RunCommand(test_world, "editor_profile_apply");
  ASSERT_TRUE(applied) << applied.error();
  const auto changed = RunCommand(test_world, "editor_show");
  ASSERT_TRUE(changed);
  EXPECT_NE(changed, original);
  EXPECT_EQ(station::MainGridEntity(world).id(), grid.id());
  EXPECT_EQ(world.count<station::Grid>(), grids);

  const auto source = z13::testing::ShippedGraph(scene);
  ASSERT_TRUE(source) << source.error();
  const auto index = z13::editor::graph::FindNode(*source, room_id);
  ASSERT_TRUE(index);
  const auto& room = source->nodes[*index];
  const auto& node = room.features->gravity_route->nodes[1];
  const Eigen::Vector3f local = room.box.origin.cast<float>() * station::kCellSize +
                                Eigen::Map<const Eigen::Vector3d>(node.position.data()).cast<float>();
  const auto player = LocalPlayerEntity(test_world);
  const Eigen::Matrix4f away = player.get<Eigen::Matrix4f>();
  const auto pose = station::GridToWorld(grid.get<station::Grid>());
  Eigen::Matrix4f near = away;
  near.topRightCorner<3, 1>() = pose * local;
  Eigen::Vector3f outside_room = local;
  outside_room.y() = (room.box.origin.y() - 0.5f) * station::kCellSize;
  Eigen::Matrix4f outside = near;
  outside.topRightCorner<3, 1>() = pose * outside_room;
  player.set(outside);
  const auto undone = RunCommand(test_world, "editor_undo");
  ASSERT_TRUE(undone) << undone.error();
  EXPECT_EQ(RunCommand(test_world, "editor_show"), original);
  player.set(away);
  ASSERT_TRUE(RunCommand(test_world, "editor_redo"));
  EXPECT_EQ(RunCommand(test_world, "editor_show"), changed);
  EXPECT_EQ(station::MainGridEntity(world).id(), grid.id());
  EXPECT_EQ(world.count<station::Grid>(), grids);
}

TEST(SceneReloadTest, AppliesAndUndoesTheBridgeShellInTheOpenScene) {
  const std::string scene(z13::testing::kDiscoveryScene);
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), scene});
  test_world.Tick();
  auto world = test_world.World();
  const auto grid = station::MainGridEntity(world);
  ASSERT_TRUE(grid.is_valid());
  const auto grids = world.count<station::Grid>();
  const auto collect_shell = [&] {
    std::vector<station::Block> shell;
    world.query<const station::Block>().each([&](const station::Block& block) {
      if (block.spec.HasCorners()) {
        shell.push_back(block);
      }
    });
    return shell;
  };
  const auto original = collect_shell();
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(scene)}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  constexpr std::int64_t kBridgeCornerY = -413043;
  constexpr std::int64_t kBridgeCornerZ = 214286;
  ASSERT_TRUE(RunCommand(test_world, "editor_profile_vertex",
                         {{"index", rfl::Generic(3)}, {"x", rfl::Generic(kBridgeCornerY)}, {"y", rfl::Generic(kBridgeCornerZ)}}));
  const auto applied = RunCommand(test_world, "editor_profile_apply");
  ASSERT_TRUE(applied) << applied.error();
  EXPECT_EQ(*applied, "profile applied to the open scene");
  EXPECT_NE(collect_shell(), original);
  EXPECT_EQ(station::MainGridEntity(world).id(), grid.id());
  EXPECT_EQ(world.count<station::Grid>(), grids);
  ASSERT_TRUE(RunCommand(test_world, "editor_undo"));
  EXPECT_TRUE(std::ranges::is_permutation(collect_shell(), original));
}

TEST(SceneReloadTest, BridgeProfileEditStaysSealedThroughUndoAndRedo) {
  const Eigen::Vector3i kBridgeInterior {-79, -1, 10};
  constexpr std::int64_t kLowerRightY = 375494;
  constexpr std::int64_t kLowerRightZ = -318182;
  const std::string scene(z13::testing::kDiscoveryScene);
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), scene});
  test_world.Tick();
  auto world = test_world.World();
  auto grid = station::MainGridEntity(world);
  ASSERT_TRUE(grid.is_valid());
  ASSERT_TRUE(grid.has<station::rooms::RoomCache>());
  const auto initial_graph = grid.get<station::rooms::RoomCache>().Current();
  ASSERT_TRUE(initial_graph);
  const auto initial_room = initial_graph->get().RoomAt(kBridgeInterior);
  ASSERT_TRUE(initial_room);
  ASSERT_NE(*initial_room, station::rooms::kVacuumRoom);

  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(scene)}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_profile_vertex",
                         {{"index", rfl::Generic(std::int64_t {1})}, {"x", rfl::Generic(kLowerRightY)},
                          {"y", rfl::Generic(kLowerRightZ)}}));
  const auto applied = RunCommand(test_world, "editor_profile_apply");
  ASSERT_TRUE(applied) << applied.error();

  test_world.Tick();
  grid = station::MainGridEntity(world);
  ASSERT_TRUE(grid.has<station::rooms::RoomCache>());
  const auto updated_graph = grid.get<station::rooms::RoomCache>().Current();
  ASSERT_TRUE(updated_graph);
  const auto updated_room = updated_graph->get().RoomAt(kBridgeInterior);
  ASSERT_TRUE(updated_room);
  EXPECT_NE(*updated_room, station::rooms::kVacuumRoom);

  ASSERT_TRUE(RunCommand(test_world, "editor_undo"));
  test_world.Tick();
  const auto undone_graph = grid.get<station::rooms::RoomCache>().Current();
  ASSERT_TRUE(undone_graph);
  const auto undone_room = undone_graph->get().RoomAt(kBridgeInterior);
  ASSERT_TRUE(undone_room);
  EXPECT_NE(*undone_room, station::rooms::kVacuumRoom);

  ASSERT_TRUE(RunCommand(test_world, "editor_redo"));
  test_world.Tick();
  const auto redone_graph = grid.get<station::rooms::RoomCache>().Current();
  ASSERT_TRUE(redone_graph);
  const auto redone_room = redone_graph->get().RoomAt(kBridgeInterior);
  ASSERT_TRUE(redone_room);
  EXPECT_NE(*redone_room, station::rooms::kVacuumRoom);
}

TEST(SceneReloadTest, TrimmingTheBridgeWindowWallKeepsItsOpeningThroughUndoAndRedo) {
  namespace graph = z13::editor::graph;
  const auto source = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene);
  const auto schema = z13::testing::ShippedPropertySchema();
  ASSERT_TRUE(source) << source.error();
  ASSERT_TRUE(schema) << schema.error();
  const auto index = graph::FindNode(*source, "bridge");
  ASSERT_TRUE(index);
  const auto& room = source->nodes[*index];
  const int height = graph::HeightOf(room, *schema);
  ASSERT_GT(height, 0);

  const std::string scene(z13::testing::kDiscoveryScene);
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), scene});
  test_world.Tick();
  const auto world = test_world.World();
  const int side_y = room.box.origin.y() + 1;
  const int run_end = room.box.origin.x() + room.box.size.x();
  std::unordered_map<station::WallId, Eigen::Vector3i> nodes;
  world.query<const station::WallNode>().each([&](const station::WallNode& node) {
    if (node.grid == station::kMainGrid) {
      nodes.emplace(node.id, node.cell);
    }
  });
  flecs::entity side;
  world.query<const station::WallSegment>().each([&](flecs::entity entity, const station::WallSegment& segment) {
    const auto a = nodes.find(segment.node_a);
    const auto b = nodes.find(segment.node_b);
    if (a == nodes.end() || b == nodes.end()) {
      return;
    }
    const bool along_side = a->second.y() == side_y && b->second.y() == side_y;
    const bool in_room = a->second.x() >= room.box.origin.x() && b->second.x() <= run_end;
    if (along_side && in_room && a->second.x() < b->second.x()) {
      side = entity;
    }
  });
  ASSERT_TRUE(side.is_valid());
  const auto original_side = side.get<station::WallSegment>();
  flecs::entity window;
  world.query<const station::WallOpening>().each([&](flecs::entity entity, const station::WallOpening& opening) {
    if (opening.segment_id == original_side.id && opening.kind == station::OpeningKind::kWindow) {
      window = entity;
    }
  });
  ASSERT_TRUE(window.is_valid());
  const auto original_window = window.get<station::WallOpening>();
  const auto pane = [&] {
    std::optional<station::Block> glass;
    world.query<const station::WallPanelOf, const station::Block>().each(
        [&](const station::WallPanelOf& owner, const station::Block& block) {
          if (owner.segment_id == original_side.id && block.spec.type_id == station::kGlassPanelPrimitiveId) {
            glass = block;
          }
        });
    return glass;
  };
  const auto original_pane = pane();
  ASSERT_TRUE(original_pane);
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(scene)}}));
  ASSERT_TRUE(RunCommand(test_world, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world, "editor_profile", {{"id", rfl::Generic(room.id)}}));

  constexpr double kHalf = 0.5;
  const double top_of_side = kHalf - 1.0 / height;
  const std::vector<graph::ProfileCoordinates> outline {
      {-kHalf, -kHalf}, {kHalf, -kHalf}, {kHalf, top_of_side}, {-kHalf, top_of_side}};
  rfl::Generic::Array vertices;
  for (const auto& point : outline) {
    vertices.emplace_back(rfl::Generic::Array {rfl::Generic(point[0]), rfl::Generic(point[1])});
  }
  ASSERT_TRUE(RunCommand(test_world, "editor_profile_set", {{"vertices", rfl::Generic(std::move(vertices))}}));
  const auto applied = RunCommand(test_world, "editor_profile_apply");
  ASSERT_TRUE(applied) << applied.error();
  test_world.Tick();
  ASSERT_TRUE(side.is_valid());
  ASSERT_TRUE(window.is_valid());
  EXPECT_EQ(window.get<station::WallOpening>().id, original_window.id);
  EXPECT_EQ(window.get<station::WallOpening>().segment_id, original_side.id);
  EXPECT_LT(side.get<station::WallSegment>().stick_a.length, original_side.stick_a.length);
  EXPECT_EQ(pane(), original_pane);

  ASSERT_TRUE(RunCommand(test_world, "editor_undo"));
  test_world.Tick();
  ASSERT_TRUE(window.is_valid());
  EXPECT_EQ(window.get<station::WallOpening>(), original_window);
  EXPECT_EQ(pane(), original_pane);

  ASSERT_TRUE(RunCommand(test_world, "editor_redo"));
  test_world.Tick();
  ASSERT_TRUE(window.is_valid());
  EXPECT_EQ(window.get<station::WallOpening>().segment_id, original_side.id);
  EXPECT_EQ(pane(), original_pane);
}

TEST(SceneReloadTest, NothingIsReloadedWithoutAStationGame) {
  Z13TestWorld test_world;
  test_world.Tick();

  const CommandResult reply = Reload(test_world, kScene);

  EXPECT_FALSE(reply);
}

TEST(SceneReloadTest, LiveEditsRelocatePlayersAndRejectAnEditWithNoFloor) {
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), std::string(kScene)});
  test_world.Tick();
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(std::string(kScene))}}));
  const auto applied = RunCommand(test_world, "editor_apply_graph");
  ASSERT_TRUE(applied) << applied.error();
  const auto player = LocalPlayerEntity(test_world);
  const float hall_x = player.get<Eigen::Matrix4f>()(0, 3);

  const auto remove = [&](std::string id) {
    return RunCommand(test_world, "editor_remove_room", {{"id", rfl::Generic(std::move(id))}});
  };
  const auto removed_hall = remove("hall");
  ASSERT_TRUE(removed_hall) << removed_hall.error();
  ASSERT_TRUE(player.is_valid());
  EXPECT_GT(player.get<Eigen::Matrix4f>()(0, 3), hall_x);
  const auto removed_lab = remove("lab");
  ASSERT_TRUE(removed_lab) << removed_lab.error();
  const int blocks = test_world.World().count<z13::station::Block>();
  const auto before = RunCommand(test_world, "editor_show");
  ASSERT_TRUE(before);

  const auto removed_corridor = remove("corridor");
  ASSERT_FALSE(removed_corridor);
  EXPECT_NE(removed_corridor.error().find("no safe floor position"), std::string::npos);
  EXPECT_EQ(test_world.World().count<z13::station::Block>(), blocks);
  const auto after = RunCommand(test_world, "editor_show");
  ASSERT_TRUE(after);
  EXPECT_EQ(after->to_string().value_or(""), before->to_string().value_or(""));

  const auto undone = RunCommand(test_world, "editor_undo");
  ASSERT_TRUE(undone) << undone.error();
  EXPECT_GT(test_world.World().count<z13::station::Block>(), blocks);
}

TEST(SceneReloadTest, LiveGraphPropertiesResizeTheDoorAndPlaceRoomLights) {
  namespace primitives = z13::building::primitives;
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), std::string(kScene)});
  test_world.Tick();
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(std::string(kScene))}}));
  const auto applied = RunCommand(test_world, "editor_apply_graph");
  ASSERT_TRUE(applied) << applied.error();

  const auto set_property = [&](std::string target, std::string id, std::string name, std::string value) {
    return RunCommand(test_world, "editor_set_property",
                      {{"target", rfl::Generic(std::move(target))}, {"id", rfl::Generic(std::move(id))},
                       {"name", rfl::Generic(std::move(name))}, {"value", rfl::Generic(std::move(value))}});
  };
  const auto wider = set_property("edge", "hall-corridor", "width", "8");
  ASSERT_TRUE(wider) << wider.error();
  EXPECT_FALSE(set_property("edge", "hall-corridor", "width", "9"));
  std::vector<int> door_widths;
  auto world = test_world.World();
  world.query<const station::Block, const station::DoorState>().each(
      [&](const station::Block& block, const station::DoorState&) {
        door_widths.push_back(primitives::OccupiedCells(block).extent.head<2>().maxCoeff());
      });
  constexpr int kWiderDoorCells = 8;
  EXPECT_EQ(door_widths, std::vector {kWiderDoorCells});

  const auto lights = [&] {
    std::vector<station::Block> blocks;
    world.query<const station::Block>().each([&](const station::Block& block) { blocks.push_back(block); });
    const auto& palette = world.get<primitives::BlockPalette>().palette;
    return primitives::LightsOf(blocks, std::cref(palette));
  };
  const auto original = lights().size();
  const auto added = set_property("node", "hall", "lamp_count", "3");
  ASSERT_TRUE(added) << added.error();
  constexpr std::size_t kExtraHallLamps = 2;
  EXPECT_EQ(lights().size(), original + kExtraHallLamps);
  EXPECT_FALSE(set_property("node", "hall", "lamp_count", "32"));
  EXPECT_EQ(lights().size(), original + kExtraHallLamps);
  const auto disabled = set_property("node", "hall", "lamp", "false");
  ASSERT_TRUE(disabled) << disabled.error();
  EXPECT_EQ(lights().size(), original - 1);
}

TEST(SceneReloadTest, LowCorridorCeilingMeetsTheTallerHallWall) {
  namespace graph = z13::editor::graph;
  namespace primitives = z13::building::primitives;
  Z13TestWorld test_world({std::string(z13::testing::kStationSceneArg), std::string(kScene)});
  test_world.Tick();
  ASSERT_TRUE(RunCommand(test_world, "editor_load", {{"name", rfl::Generic(std::string(kScene))}}));
  const auto room = RunCommand(test_world, "editor_set_room",
      {{"id", rfl::Generic(std::string("low-corridor"))}, {"x", rfl::Generic(-19)}, {"y", rfl::Generic(6)},
       {"z", rfl::Generic(0)}, {"w", rfl::Generic(20)}, {"d", rfl::Generic(12)}});
  ASSERT_TRUE(room) << room.error();
  const auto height = RunCommand(test_world, "editor_set_property",
      {{"target", rfl::Generic(std::string("node"))}, {"id", rfl::Generic(std::string("low-corridor"))},
       {"name", rfl::Generic(std::string("height"))}, {"value", rfl::Generic(std::string("12"))}});
  ASSERT_TRUE(height) << height.error();
  const auto edge = RunCommand(test_world, "editor_add_edge",
      {{"id", rfl::Generic(std::string("hall-low-corridor"))}, {"from", rfl::Generic(std::string("hall"))},
       {"to", rfl::Generic(std::string("low-corridor"))}});
  ASSERT_TRUE(edge) << edge.error();

  const auto shown = RunCommand(test_world, "editor_show");
  ASSERT_TRUE(shown) << shown.error();
  const auto source = graph::ParseGraph(shown->to_string().value_or(""));
  ASSERT_TRUE(source) << source.error();
  const auto schema = graph::StationPropertySchema();
  ASSERT_TRUE(schema) << schema.error();
  auto world = test_world.World();
  const auto& palette = world.get<primitives::BlockPalette>().palette;
  const auto floor = palette.Find("Floor");
  ASSERT_TRUE(floor);
  const auto raw = graph::BuildGraphBlueprint(*source, *schema, palette, world.get<BuildingTuning>().max_block_cells);
  ASSERT_TRUE(raw) << raw.error();
  const Eigen::Vector3i crossing{0, 8, 13};
  const Eigen::Vector3i adjacent{-1, 8, 13};
  ASSERT_TRUE(std::ranges::any_of(raw->blocks, [&](const station::Block& block) {
    return block.spec.type_id == floor->get().id && primitives::OccupiedCells(block).Contains(crossing);
  })) << "the untrimmed low ceiling must cross the hall wall";
  ASSERT_TRUE(std::ranges::any_of(raw->walls, [&](const auto& wall) {
    return wall.node_a.x() == 1 && wall.node_b.x() == 1 && wall.thickness == -1 &&
           wall.node_a.y() <= crossing.y() && crossing.y() < wall.node_b.y() &&
           wall.node_a.z() <= crossing.z() && crossing.z() < wall.node_a.z() + wall.stick_a.length;
  })) << "the hall wall must occupy the crossing";

  const auto applied = RunCommand(test_world, "editor_apply_graph");
  ASSERT_TRUE(applied) << applied.error();
  bool crossing_floor = false, adjacent_floor = false;
  world.query<const station::Block>().each([&](const station::Block& block) {
    if (block.grid == station::kMainGrid && block.spec.type_id == floor->get().id) {
      const auto cells = primitives::OccupiedCells(block);
      crossing_floor = crossing_floor || cells.Contains(crossing);
      adjacent_floor = adjacent_floor || cells.Contains(adjacent);
    }
  });
  EXPECT_FALSE(crossing_floor);
  EXPECT_TRUE(adjacent_floor);
}

}  // namespace
}  // namespace z13::station_editor
