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
#include <optional>
#include <string>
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
#include <z13/components/gameplay/player.h>
#include <z13/components/station/block.h>
#include <z13/components/station/door.h>
#include <z13_tests/shipped_station.h>
#include "../../building_module/src/graph_blueprint.h"
#include <station_graph/graph_json.h>
#include <station_graph/property_schema.h>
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
