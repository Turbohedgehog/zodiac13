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
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Eigen/Dense>

#include <lib_core/state/state_markers.h>
#include <grid/block_index.h>
#include <networks/station_networks.h>
#include <z13_tests/shipped_station.h>
#include <power/port_names.h>
#include <primitives/cell_box.h>
#include <primitives/palette.h>
#include <z13/components/station/block_changes.h>
#include <z13/components/station/conduit.h>
#include <z13/components/station/grid.h>
#include <z13/components/utility/lamps.h>
#include <z13/components/station/overlay_layers.h>
#include <z13/components/utility/power.h>
#include <z13/components/station/switch.h>
#include <z13/components/utility/utilities.h>
#include <z13_settings/power_tuning.h>

#include "../../building_module/tests/support/station_builders.h"
#include "../../z13_module/tests/support/z13_test_world.h"

// Power networks of the shipped reactor, battery, breaker and terminal.
namespace z13::power_module {
namespace {

using z13::testing::StationWorld;
using z13::testing::Z13TestWorld;
using z13::utility::BatteryCharge;
using z13::utility::UtilitySupply;
using z13::utility::power::kNetworkKey;

constexpr uint32_t kCableKind = 1;
constexpr int kRow = 100;
// Rows of other blocks, each touching the reactor's side or a cable from it.
constexpr int kBreakerRow = kRow + 2;
constexpr int kFarRow = kRow + 3;
// Enough ticks for a step to land whatever tick the edit was made on.
constexpr int kStepTicks = 7;
constexpr int64_t kTerminalWatts = 200;

flecs::entity AddBlock(Z13TestWorld& world, std::string_view name, int x, int y = kRow) {
  const auto& primitive = world.World().get<z13::building::primitives::BlockPalette>().palette.Find(name)->get();
  const z13::station::Block block {.spec = {.type_id = primitive.id, .size = primitive.min_size}, .cell = {x, y, kRow}};
  return z13::station::SpawnBlock(world.World().entity().add<z13::flecs_tools::StateEntity>(), block);
}

flecs::entity AddCable(Z13TestWorld& world, int x, int length, int y = kRow) {
  return world.World().entity().add<z13::flecs_tools::StateEntity>().set(z13::conduit::Conduit {
      .kind = kCableKind, .cell = {x, y, kRow}, .axis = z13::conduit::ConduitAxis::kX, .length = length});
}

void SetOutput(Z13TestWorld& world, int64_t watts) {
  auto& palette = world.World().get_mut<z13::building::primitives::BlockPalette>().palette;
  const auto reactor = std::ranges::find(palette.primitives, "Reactor", &z13::building::primitives::Primitive::name);
  reactor->ports.front().values.front().value = watts;
  world.World().modified<z13::building::primitives::BlockPalette>();
}

bool Supplied(flecs::entity consumer) {
  return consumer.has<UtilitySupply>() && consumer.get<UtilitySupply>().satisfied;
}

// A reactor (cells 100-103), a cable to a terminal at 107.
class PowerSystemTest : public ::testing::Test {
 protected:
  void SetUp() override {
    world_.Tick();
    reactor_ = AddBlock(world_, "Reactor", 100);
    terminal_ = AddBlock(world_, "Terminal", 107);
  }

  void Run() { z13::testing::Ticks(world_, kStepTicks); }

  Z13TestWorld world_ = StationWorld();
  flecs::entity reactor_;
  flecs::entity terminal_;
};

TEST_F(PowerSystemTest, TheOverlayFillsItsLayerOnlyWhileItIsShown) {
  AddCable(world_, 104, 3);
  auto& layers = world_.World().get_mut<z13::station::OverlayLayers>();
  ASSERT_NE(layers.Find("power"), nullptr);
  Run();
  EXPECT_TRUE(layers.Find("power")->boxes.empty());

  layers.shown = "power";
  Run();
  const z13::station::OverlayLayer& layer = *layers.Find("power");
  // The cable, the reactor and the terminal.
  EXPECT_EQ(layer.boxes.size(), 3u);
  EXPECT_NE(layer.label.find("16000 W produced"), std::string::npos) << layer.label;

  layers.shown.reset();
  Run();
  EXPECT_TRUE(layers.Find("power")->boxes.empty());
}

TEST_F(PowerSystemTest, TheWorldCarriesThePowerModuleAndItsBlocks) {
  const auto modules = world_.World().get<z13::utility::UtilityModules>().Sorted();

  EXPECT_TRUE(std::ranges::contains(modules, "power", &z13::utility::UtilityModule::name));
  EXPECT_TRUE(world_.World().get<z13::building::primitives::BlockPalette>().palette.Find("Breaker").has_value());
}

TEST_F(PowerSystemTest, AConsumerOnACableFromAProducerIsSupplied) {
  AddCable(world_, 104, 3);
  Run();

  EXPECT_TRUE(Supplied(terminal_));
  EXPECT_EQ(terminal_.get<z13::utility::UtilityDemand>().amount, kTerminalWatts);
  EXPECT_EQ(terminal_.get<z13::utility::UtilityDemand>().network, kNetworkKey);
}

TEST_F(PowerSystemTest, AChangeToThePaletteRebalancesANetworkWithoutBatteries) {
  AddCable(world_, 104, 3);
  Run();
  ASSERT_TRUE(Supplied(terminal_));

  SetOutput(world_, 0);
  world_.Tick();

  EXPECT_FALSE(Supplied(terminal_));
}

TEST_F(PowerSystemTest, AConsumerWithoutACableIsAskingAndNotSupplied) {
  Run();

  ASSERT_TRUE(terminal_.has<UtilitySupply>());
  EXPECT_FALSE(Supplied(terminal_));
}

TEST_F(PowerSystemTest, ABlockWithoutAPowerPortGetsNoSupply) {
  const flecs::entity wall = AddBlock(world_, "Wall", 120);
  Run();

  EXPECT_FALSE(wall.has<UtilitySupply>());
}

// A second terminal on a row of its own, cabled to the reactor like the first.
flecs::entity AddFarTerminal(Z13TestWorld& world) {
  AddCable(world, 104, 3, kFarRow);
  return AddBlock(world, "Terminal", 107, kFarRow);
}

TEST_F(PowerSystemTest, AShortageCutsTheConsumerLaterInCellOrder) {
  AddCable(world_, 104, 3);
  const flecs::entity far_terminal = AddFarTerminal(world_);
  SetOutput(world_, kTerminalWatts);
  Run();

  EXPECT_TRUE(Supplied(terminal_));
  EXPECT_FALSE(Supplied(far_terminal));
}

TEST_F(PowerSystemTest, TheOrderBlocksAreBuiltInDoesNotChangeWhoIsServed) {
  Z13TestWorld other = StationWorld();
  other.Tick();
  const flecs::entity other_far = AddFarTerminal(other);
  AddCable(other, 104, 3);
  const flecs::entity other_near = AddBlock(other, "Terminal", 107);
  AddBlock(other, "Reactor", 100);
  SetOutput(other, kTerminalWatts);
  z13::testing::Ticks(other, kStepTicks);

  EXPECT_TRUE(Supplied(other_near));
  EXPECT_FALSE(Supplied(other_far));
}

TEST_F(PowerSystemTest, ABreakerCarriesPowerOnlyWhileItIsOn) {
  AddCable(world_, 104, 3, kBreakerRow);
  const flecs::entity breaker = AddBlock(world_, "Breaker", 107, kBreakerRow);
  AddCable(world_, 108, 3, kBreakerRow);
  const flecs::entity beyond = AddBlock(world_, "Terminal", 111, kBreakerRow);
  Run();
  EXPECT_FALSE(Supplied(beyond)) << "a breaker nobody used is off";

  breaker.set(z13::station::SwitchState {.on = true});
  Run();
  EXPECT_TRUE(Supplied(beyond));

  breaker.set(z13::station::SwitchState {.on = false});
  Run();
  EXPECT_FALSE(Supplied(beyond));
}

TEST_F(PowerSystemTest, ABatteryChargesFromTheSurplusAndCoversTheConsumerWithoutTheReactor) {
  AddCable(world_, 104, 3);
  const flecs::entity battery = AddBlock(world_, "Battery", 107, kFarRow);
  AddCable(world_, 104, 3, kFarRow);
  Run();
  ASSERT_TRUE(battery.has<BatteryCharge>());
  const int64_t charged = battery.get<BatteryCharge>().watt_ticks;
  EXPECT_GT(charged, 0);

  SetOutput(world_, 0);
  Run();
  EXPECT_TRUE(Supplied(terminal_)) << "the battery covers it";
  EXPECT_LT(battery.get<BatteryCharge>().watt_ticks, charged);
}

// Lamps along the row: a wired one at 107 behind the reactor's cable, an unwired one far off.
class LampSystemTest : public ::testing::Test {
 protected:
  static constexpr int kWiredLampX = 107;
  static constexpr int kUnwiredLampX = 200;

  void SetUp() override {
    world_.Tick();
    wired_ = AddBlock(world_, "Lamp", kWiredLampX);
    unwired_ = AddBlock(world_, "Lamp", kUnwiredLampX);
  }

  void PowerTheWiredLamp() {
    reactor_ = AddBlock(world_, "Reactor", 100);
    AddCable(world_, 104, 3);
  }

  void Run() { z13::testing::Ticks(world_, kStepTicks); }

  bool Dimmed(flecs::entity lamp) {
    return z13::utility::IsDimmed(world_.World().get<z13::utility::DimmedLamps>().list,
                                  {.cell = lamp.get<z13::station::Block>().cell});
  }

  Z13TestWorld world_ = StationWorld();
  flecs::entity reactor_;
  flecs::entity wired_;
  flecs::entity unwired_;
};

TEST_F(LampSystemTest, AStationThatNeverHadPowerKeepsItsLampsLit) {
  Run();

  EXPECT_FALSE(Dimmed(wired_));
  EXPECT_FALSE(Dimmed(unwired_));
  EXPECT_FALSE(world_.World().get<z13::utility::LampsFollowPower>().on);
}

TEST_F(LampSystemTest, OnceThereIsPowerAnUnsuppliedLampGlowsRedAndASuppliedOneShines) {
  PowerTheWiredLamp();

  Run();

  EXPECT_TRUE(world_.World().get<z13::utility::LampsFollowPower>().on);
  EXPECT_FALSE(Dimmed(wired_));
  EXPECT_TRUE(Dimmed(unwired_));
}

TEST_F(LampSystemTest, LosingTheReactorDimsEveryLampAndTheStationStaysDark) {
  PowerTheWiredLamp();
  Run();
  ASSERT_FALSE(Dimmed(wired_));

  z13::station::DestroyBlock(reactor_, reactor_.get<z13::station::Block>());
  Run();

  EXPECT_TRUE(Dimmed(wired_));
  EXPECT_TRUE(Dimmed(unwired_));
  EXPECT_TRUE(world_.World().get<z13::utility::LampsFollowPower>().on) << "the light does not come back";
}

// The shipped hub: one reactor in the old wing's tunnel feeds every lamp and door through the cables of the blueprint
// and the links of its docks.
using z13::testing::kHubScene;
constexpr int kHubTicks = 30;  // a few power steps (PowerTuning::step_ticks)
constexpr size_t kHubConsumersAtLeast = 300;  // its lamps and doors, to catch a blueprint that lost its consumers

TEST(HubWiringTest, TheReactorSuppliesEveryLampAndDoorOfTheHub) {
  Z13TestWorld world({std::string(z13::testing::kStationSceneArg), std::string(kHubScene)});
  for (int tick = 0; tick < kHubTicks; ++tick) {
    world.Tick();
  }

  size_t consumers = 0;
  std::vector<std::string> unsupplied;
  world.World().query_builder<const z13::utility::UtilityDemand>().build().each(
      [&](flecs::entity entity, const z13::utility::UtilityDemand&) {
        ++consumers;
        if (!z13::utility::IsSupplied(entity)) {
          unsupplied.push_back(std::string(entity.name().c_str()));
        }
      });

  EXPECT_GE(consumers, kHubConsumersAtLeast);
  EXPECT_TRUE(unsupplied.empty()) << unsupplied.size() << " unsupplied, the first " << unsupplied.front();
  EXPECT_TRUE(world.World().get<z13::utility::DimmedLamps>().list.empty());
}

// A cable or pipe is laid along a wall, a floor or a ceiling: every cell of a run has a block in it or next to it.
constexpr int kHangingReportedRuns = 20;

// Disabled until the hub's hanging runs are fixed (docs/hub-wiring-notes.md).
TEST(HubWiringTest, DISABLED_NoConduitHangsInTheAir) {
  Z13TestWorld world({std::string(z13::testing::kStationSceneArg), std::string(kHubScene)});
  world.Tick();
  world.Tick();

  const auto supported = [](const z13::building::grid::BlockIndex& index, const Eigen::Vector3i& cell) {
    const std::array kReach {Eigen::Vector3i {0, 0, 0}, Eigen::Vector3i {1, 0, 0},
                                                      Eigen::Vector3i {-1, 0, 0}, Eigen::Vector3i {0, 1, 0},
                                                      Eigen::Vector3i {0, -1, 0}, Eigen::Vector3i {0, 0, 1},
                                                      Eigen::Vector3i {0, 0, -1}};
    return std::ranges::any_of(kReach, [&](const Eigen::Vector3i& step) {
      return !index.Overlapping({.min = cell + step, .extent = Eigen::Vector3i::Ones()}).empty();
    });
  };

  std::vector<std::string> hanging;
  size_t runs = 0;
  world.World().query<const z13::station::Grid, const z13::building::grid::BlockIndex>().each(
      [&](const z13::station::Grid& grid, const z13::building::grid::BlockIndex& index) {
        world.World().query<const z13::conduit::Conduit>().each([&](const z13::conduit::Conduit& run) {
          if (run.grid != grid.id) {
            return;
          }
          ++runs;
          const int axis = static_cast<int>(run.axis);
          int loose = 0;
          std::optional<Eigen::Vector3i> first;
          for (int step = 0; step < run.length; ++step) {
            Eigen::Vector3i cell = run.cell;
            cell[axis] += step;
            if (!supported(index, cell)) {
              ++loose;
              first = first.value_or(cell);
            }
          }
          if (loose > 0) {
            hanging.push_back(std::format("grid {} run from ({}, {}, {}) along {} of {}: {} cells hang, the first at ({}, {}, {})",
                                          run.grid, run.cell.x(), run.cell.y(), run.cell.z(), "XYZ"[axis], run.length, loose,
                                          first->x(), first->y(), first->z()));
          }
        });
      });

  EXPECT_GT(runs, 0U);
  std::ranges::sort(hanging);
  for (size_t i = 0; i < hanging.size() && i < kHangingReportedRuns; ++i) {
    ADD_FAILURE() << "conduit hangs in the air: " << hanging[i];
  }
  EXPECT_TRUE(hanging.empty()) << hanging.size() << " of " << runs << " runs have cells without a block beside them";
}

// The tech trunk's halls: batteries charge from the reactor's surplus, and the atmosphere unit's pipe reaches its vent.
TEST(HubWiringTest, TheTechHallsBatteriesChargeAndTheAtmosphereUnitHasAVentOnItsPipe) {
  Z13TestWorld world({std::string(z13::testing::kStationSceneArg), std::string(kHubScene)});
  for (int tick = 0; tick < kHubTicks; ++tick) {
    world.Tick();
  }

  size_t batteries = 0;
  size_t charged = 0;
  world.World().each([&](const z13::utility::BatteryCharge& battery) {
    ++batteries;
    charged += battery.watt_ticks > 0 ? 1 : 0;
  });
  EXPECT_GT(batteries, 0u);
  EXPECT_EQ(charged, batteries);

  const auto& networks = world.World().get<z13::utility::networks::StationNetworks>().networks.All();
  const auto gas = std::ranges::find(networks, std::string_view("gas"), &z13::utility::networks::Network::key);
  ASSERT_NE(gas, networks.end());
  EXPECT_FALSE(gas->runs.empty());
  EXPECT_GE(gas->ports.size(), 2u) << "the unit and its vent";
}

}  // namespace
}  // namespace z13::power_module
