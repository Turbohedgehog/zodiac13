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

#include <array>
#include <format>

#include <Eigen/Dense>

#include <lib_core/state/state_markers.h>
#include <lib_core/state/world_serializer.h>
#include <lib_core/utils/math.h>

#include <z13/components/gameplay/player.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/utility/gravity.h>
#include <z13/components/station/block.h>
#include <z13/components/station/door.h>
#include <z13/components/station/gravity_zone.h>
#include <z13/components/station/grid_pose.h>
#include <player/camera_look.h>
#include <rooms/room_cache.h>
#include <z13_settings/physics_tuning.h>
#include <z13_tests/shipped_station.h>

#include "../../building_module/tests/support/station_builders.h"
#include "../../z13_module/tests/support/building_test_helpers.h"
#include "../../z13_module/tests/support/z13_test_world.h"
#include "../src/room_gravity.h"
#include "../../station_module/tests/support/room_blocks.h"

namespace z13::station {
namespace {

using z13::gravity::Gravity;
using z13::gravity_module::RoomGravity;
using z13::testing::StationWorld;
using z13::testing::Z13TestWorld;

constexpr float kTick = 1.f / 60.f;
// Long enough to fall the box's height.
constexpr int kFallTicks = 120;
// Long enough to walk 1.5 m.
constexpr int kWalkTicks = 30;
constexpr float kStandTolerance = 1e-2f;
// What is left of the 4 degrees after 120 ticks at the default follow rate: (1 - 6 / 60) ^ 120 of it, far below this.
constexpr float kUpTolerance = 1e-3f;
// Float rounding in a vector turned by a pose, in m/s2.
constexpr float kAccelerationTolerance = 1e-3f;
const z13::PhysicsTuning kTuning {};

float FloorTop() {
  return static_cast<float>(testing::kRoomCorner.z() + 1) * kCellSize;
}

// The middle of the sealed box, `height` meters above its floor.
Eigen::Vector3f InBox(float height) {
  const Eigen::Vector3f middle =
      (testing::kRoomCorner.cast<float>() + Eigen::Vector3f::Constant(1.f + (testing::kSide / 2.f))) * kCellSize;
  return {middle.x(), middle.y(), FloorTop() + height};
}

Eigen::Matrix4f At(const Eigen::Vector3f& position) {
  Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
  z13::math::SetTranslation(position, transform);
  return transform;
}

Eigen::Vector3f PositionOf(flecs::entity entity) {
  return z13::math::ExtractTranslation<float>(entity.get<Eigen::Matrix4f>());
}

// A station with the sealed box built.
class GravitySystemTest : public ::testing::Test {
 protected:
  void SetUp() override {
    world_.Tick(kTick);
    testing::AddBlocks(world_, testing::SealedBox());
    world_.Tick(kTick);
  }

  void Advance(int ticks) {
    for (int i = 0; i < ticks; ++i) {
      world_.Tick(kTick);
    }
  }

  void Walk(z13::fbs::input::Keycode key, int ticks) {
    world_.EmitInput(z13::testing::KeyDown(key));
    Advance(ticks);
    world_.EmitInput(z13::testing::KeyUp(key));
    world_.Tick(kTick);
  }

  // Stands the player on the box's floor at `cell`'s x and y, facing +X: forward walks
  // along +X, left along +Y.
  flecs::entity StandAt(const Eigen::Vector2f& cell) {
    const flecs::entity player = world_.Player();
    const Eigen::Vector2f xy = (testing::kRoomCorner.head<2>().cast<float>() + cell) * kCellSize;
    player.set(At({xy.x(), xy.y(), FloorTop() + kTuning.eye_height})).set(z13::gameplay::LookAngles {});
    Advance(kFallTicks);
    return player;
  }

  Z13TestWorld world_ = StationWorld();
};

Eigen::Vector3f RingStart() {
  const auto graph = z13::testing::ShippedGraph(z13::testing::kDiscoveryScene).value();
  const auto& ring = graph.routes.front();
  const auto pose = z13::editor::graph::PoseOf(ring.nodes.front());
  const double distance = ring.profile_height / 2 - kTuning.eye_height;
  return (pose.position + pose.orientation.col(0) * distance).cast<float>();
}

TEST(DiscoveryRingTest, TheGalleryIsSealedAndTheBridgeHasDefaultGravity) {
  Z13TestWorld world({std::string(z13::testing::kStationSceneArg), std::string(z13::testing::kDiscoveryScene)});
  world.Tick(kTick);
  const Eigen::Vector3f ring_start = RingStart();
  bool sealed = false;
  world.World().each([&](const Grid& grid, const rooms::RoomCache& cache) {
    if (grid.id == kMainGrid) {
      return;
    }
    const auto graph = cache.Current();
    ASSERT_TRUE(graph.has_value());
    const Eigen::Vector3f local = (GridToWorld(grid).inverse() * ring_start) / kCellSize;
    const auto room = graph->get().RoomAt(local.array().floor().cast<int>());
    sealed |= room.has_value() && *room != rooms::kVacuumRoom;
  });
  EXPECT_TRUE(sealed);
  EXPECT_TRUE(world.Player().get<Gravity>().acceleration.isApprox(-kTuning.gravity * Eigen::Vector3f::UnitZ()));
}

TEST(DiscoveryRingTest, WalkingForwardFollowsTheOuterRimBackToSpawn) {
  Z13TestWorld world({std::string(z13::testing::kStationSceneArg), std::string(z13::testing::kDiscoveryScene)});
  world.Tick(kTick);
  const auto player = world.Player();
  player.set(At(RingStart())).set(z13::LookAngles {.yaw_deg = 90.f});
  for (int i = 0; i < kFallTicks; ++i) {
    world.Tick(kTick);
  }
  const Eigen::Vector3f start = PositionOf(player);
  ASSERT_TRUE(player.get<z13::gameplay::PlayerMotion>().grounded);
  world.EmitInput(z13::testing::KeyDown(z13::fbs::input::Keycode::KEY_W));

  constexpr int kLapTimeoutTicks = 30 * 60;
  constexpr float kAligned = 0.99f;
  constexpr float kFinishRadius = 0.25f;
  const std::array<Eigen::Vector3f, 4> directions {
      Eigen::Vector3f::UnitY(), Eigen::Vector3f::UnitZ(), -Eigen::Vector3f::UnitY(), -Eigen::Vector3f::UnitZ()};
  auto next = directions.begin();
  for (int i = 0; i < kLapTimeoutTicks; ++i) {
    world.Tick(kTick);
    const auto& gravity = player.get<Gravity>();
    ASSERT_TRUE(gravity.Pulls()) << PositionOf(player).transpose();
    if (next != directions.end() && gravity.acceleration.normalized().dot(*next) > kAligned &&
        player.get<z13::gravity::PlayerUp>().up.dot(*next) < -kAligned) {
      ++next;
    }
    if (next == directions.end() && (PositionOf(player) - start).norm() < kFinishRadius) {
      return;
    }
  }
  FAIL() << "Reached " << (next - directions.begin()) << " quarters, ended at " << PositionOf(player).transpose();
}

TEST_F(GravitySystemTest, APlayerInARoomFallsToItsFloorAndStands) {
  const flecs::entity player = world_.Player();
  player.set(At(InBox(1.f)));

  Advance(kFallTicks);

  EXPECT_TRUE(player.get<Gravity>().Pulls());
  EXPECT_TRUE(player.get<z13::gameplay::PlayerMotion>().grounded);
  EXPECT_NEAR(PositionOf(player).z(), FloorTop() + kTuning.eye_height, kStandTolerance);
}

TEST_F(GravitySystemTest, APlayerInVacuumFloats) {
  const flecs::entity player = world_.Player();
  const Eigen::Vector3f outside = InBox(10.f);
  player.set(At(outside));

  Advance(kFallTicks);

  EXPECT_FALSE(player.get<Gravity>().Pulls());
  EXPECT_TRUE(PositionOf(player).isApprox(outside));
}

TEST_F(GravitySystemTest, LeavingTheStationClearsTheLastRoomGravity) {
  const flecs::entity player = world_.Player();
  player.set(At(InBox(1.f)));
  world_.Tick(kTick);
  ASSERT_TRUE(player.get<Gravity>().Pulls());

  const Eigen::Vector3f outside_station(1000.f, 1000.f, 1000.f);
  player.set(At(outside_station));
  world_.Tick(kTick);

  EXPECT_FALSE(player.get<Gravity>().Pulls());
}

TEST_F(GravitySystemTest, RestoredZoneProducesGravityFromWorldPosition) {
  const Eigen::Vector3f position = InBox(1.f);
  const GravityZone zone {.origin = position.cast<double>() + Eigen::Vector3d::UnitY(),
                          .angles = {0.0, 0.0, 90.0},
                          .gravity = {0.0, -kTuning.gravity, 0.0},
                          .height = 2.0,
                          .transition_width = 0.5};
  auto& world = world_.World();
  world.entity("TestGravityZone").add<z13::flecs_tools::StateEntity>().set(zone);
  const std::array footprint {Eigen::Vector2d(-2.0, -2.0), Eigen::Vector2d(2.0, -2.0),
                              Eigen::Vector2d(2.0, 2.0), Eigen::Vector2d(-2.0, 2.0)};
  for (const uint32_t i : {2u, 0u, 3u, 1u}) {
    world.entity(std::format("TestGravityVertex_{}", i).c_str())
        .add<z13::flecs_tools::StateEntity>()
        .set(GravityZoneVertex {.zone = zone.id, .index = i, .point = footprint[i]});
  }

  const auto snapshot = z13::flecs_tools::CaptureState(world);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  auto peer = StationWorld();
  peer.Tick(kTick);
  const auto restored = z13::flecs_tools::RestoreWorld(peer.World(), *snapshot);
  ASSERT_TRUE(restored.has_value()) << restored.error();
  const auto inside = peer.World().entity().set(At(position)).set(Gravity {});
  const auto outside = peer.World().entity().set(At(position + Eigen::Vector3f::UnitY() * 10.f)).set(Gravity {});
  peer.Tick(kTick);

  EXPECT_TRUE(inside.get<Gravity>().acceleration.isApprox(zone.gravity.cast<float>()));
  EXPECT_FALSE(outside.get<Gravity>().Pulls());
}

// Gravity belongs to the room: any body with Gravity gets it, not only players.
TEST_F(GravitySystemTest, AnyBodyGetsTheGravityOfItsRoom) {
  const flecs::entity inside = world_.World().entity().set(At(InBox(1.f))).set(Gravity {});
  const flecs::entity outside = world_.World().entity().set(At(InBox(10.f))).set(Gravity {});

  world_.Tick(kTick);

  EXPECT_TRUE(inside.get<Gravity>().acceleration.isApprox(Eigen::Vector3f(0.f, 0.f, -kTuning.gravity)));
  EXPECT_FALSE(outside.get<Gravity>().Pulls());
}

flecs::entity DoorOf(flecs::world world) {
  flecs::entity door;
  world.query<const Block>().each([&](flecs::entity block, const Block& placed) {
    if (placed.spec.type_id == testing::IdOf(testing::kDoor)) {
      door = block;
    }
  });
  return door;
}

TEST_F(GravitySystemTest, AClosedDoorStopsThePlayer) {
  testing::AddBlocks(world_, testing::DoorPartition());
  world_.Tick(kTick);
  const flecs::entity player = StandAt({3.f, 4.f});
  const float door_x = (static_cast<float>(testing::kRoomCorner.x()) + 5.f) * kCellSize;

  Walk(z13::fbs::input::Keycode::KEY_W, kWalkTicks);

  EXPECT_LT(PositionOf(player).x(), door_x);
}

TEST_F(GravitySystemTest, APlayerWalksThroughAnOpenDoorKeepingGravity) {
  testing::AddBlocks(world_, testing::DoorPartition());
  world_.Tick(kTick);
  // Open, and unpowered doors stay as they are left.
  DoorOf(world_.World()).set(DoorState {.position = kDoorOpen, .open_wanted = true, .leaf_blocks = false});
  world_.Tick(kTick);
  // In front of the middle of the door's opening, y cells 2..5 of the partition at x = 5.
  const flecs::entity player = StandAt({3.f, 4.f});
  const float beyond_x = (static_cast<float>(testing::kRoomCorner.x()) + 8.f) * kCellSize;

  Walk(z13::fbs::input::Keycode::KEY_W, kWalkTicks);

  EXPECT_GE(PositionOf(player).x(), beyond_x);
  EXPECT_TRUE(player.get<Gravity>().Pulls());
  EXPECT_NEAR(PositionOf(player).z(), FloorTop() + kTuning.eye_height, kStandTolerance);
}

// One cell high, below step_height.
TEST_F(GravitySystemTest, APlayerStepsUpOntoALowSlab) {
  testing::AddBlock(world_, testing::At(testing::kFloor, {testing::kSide, 4, 1}, {}, {1, 7, 1}));
  world_.Tick(kTick);
  const flecs::entity player = StandAt({5.f, 4.f});

  Walk(z13::fbs::input::Keycode::KEY_A, kWalkTicks);

  EXPECT_NEAR(PositionOf(player).z(), FloorTop() + kCellSize + kTuning.eye_height, kStandTolerance);
}

// One meter high: the head passes over it, the walk stops.
TEST_F(GravitySystemTest, AWaistHighBlockStopsTheWalk) {
  constexpr int kWallY = 7;
  testing::AddBlock(world_, testing::At(testing::kWall, {testing::kSide, 1, 4}, {}, {1, kWallY, 1}));
  world_.Tick(kTick);
  const flecs::entity player = StandAt({5.f, 4.f});

  Walk(z13::fbs::input::Keycode::KEY_A, kWalkTicks);

  EXPECT_LT(PositionOf(player).y(), static_cast<float>(testing::kRoomCorner.y() + kWallY) * kCellSize);
  EXPECT_NEAR(PositionOf(player).z(), FloorTop() + kTuning.eye_height, kStandTolerance);
}

// The box's middle falls in the room the partition splits off, under a new id.
TEST_F(GravitySystemTest, ARoomAWallSplitsOffPullsToo) {
  testing::AddBlocks(world_, testing::DoorPartition());
  const flecs::entity body = world_.World().entity().set(At(InBox(1.f))).set(Gravity {});

  world_.Tick(kTick);

  EXPECT_TRUE(body.get<Gravity>().Pulls());
}

// A session's physics.gravity replaces the player's own without the rooms changing.
TEST_F(GravitySystemTest, RoomGravityFollowsTheGravitySetting) {
  constexpr float kLowGravity = 1.6f;
  const flecs::entity body = world_.World().entity().set(At(InBox(1.f))).set(Gravity {});
  world_.Tick(kTick);

  z13::PhysicsTuning tuning = world_.World().get<z13::PhysicsTuning>();
  tuning.gravity = kLowGravity;
  world_.World().set(tuning);
  world_.Tick(kTick);

  EXPECT_TRUE(body.get<Gravity>().acceleration.isApprox(Eigen::Vector3f(0.f, 0.f, -kLowGravity)));
}

// A room whose floor leans by 4 degrees about X, as a tilted district's will: its gravity leans with it.
Eigen::Vector3f TiltedUp() {
  constexpr float kTiltDeg = 4.f;
  return Eigen::AngleAxisf(z13::math::ToRadians(kTiltDeg), Eigen::Vector3f::UnitX()) * Eigen::Vector3f::UnitZ();
}

void TiltTheRooms(flecs::world world) {
  for (auto& [room, pull] : world.get_mut<RoomGravity>().by_room) {
    if (!pull.isZero()) {
      pull = -TiltedUp() * pull.norm();
    }
  }
}

TEST_F(GravitySystemTest, ThePlayersUpTurnsToTheGravityOfATiltedRoomAndNotAtOnce) {
  const flecs::entity player = StandAt({3.f, 4.f});
  ASSERT_TRUE(player.get<z13::gravity::PlayerUp>().up.isApprox(Eigen::Vector3f::UnitZ()));

  TiltTheRooms(world_.World());
  // The first tick gives the player the tilted gravity, the second turns his up a step.
  Advance(2);
  const Eigen::Vector3f after_a_step = player.get<z13::gravity::PlayerUp>().up;
  Advance(kFallTicks);

  EXPECT_LT(after_a_step.dot(TiltedUp()), 1.f) << "a step turns it part of the way";
  EXPECT_GT(after_a_step.dot(TiltedUp()), Eigen::Vector3f::UnitZ().dot(TiltedUp()));
  EXPECT_TRUE(player.get<z13::gravity::PlayerUp>().up.isApprox(TiltedUp(), kUpTolerance));
  const Eigen::Matrix4f transform = player.get<Eigen::Matrix4f>();
  const Eigen::Vector3f camera_up = transform.block<3, 1>(0, 2);
  EXPECT_TRUE(camera_up.isApprox(TiltedUp(), kUpTolerance)) << "the camera stands on the lean";
}

TEST_F(GravitySystemTest, ThePlayersUpStaysWhereNothingPullsHim) {
  const flecs::entity player = StandAt({3.f, 4.f});
  TiltTheRooms(world_.World());
  Advance(kFallTicks);
  const Eigen::Vector3f tilted = player.get<z13::gravity::PlayerUp>().up;

  player.set(At(InBox(10.f)));
  Advance(kWalkTicks);

  EXPECT_FALSE(player.get<Gravity>().Pulls());
  EXPECT_TRUE(player.get<z13::gravity::PlayerUp>().up.isApprox(tilted));
}

// A second grid, tilted by 4 degrees and set apart, with the sealed box built in it.
class DistrictGravityTest : public GravitySystemTest {
 protected:
  static constexpr GridId kDistrict = 1;
  static constexpr int kSettleTicks = 4;

  void SetUp() override {
    GravitySystemTest::SetUp();
    world_.World().entity("District").add<z13::flecs_tools::StateEntity>().set(pose_);
    for (Block block : testing::SealedBox()) {
      block.grid = kDistrict;
      testing::AddBlock(world_, block);
    }
    Advance(kSettleTicks);
  }

  // The middle of the district's box, `height` above its floor, in the world's meters.
  Eigen::Vector3f InDistrict(float height) const {
    const Eigen::Vector3f local = (testing::kRoomCorner.cast<float>() +
                                   Eigen::Vector3f(1.f + (testing::kSide / 2.f), 1.f + (testing::kSide / 2.f), 1.f)) *
                                  kCellSize;
    return GridToWorld(pose_) * (local + Eigen::Vector3f(0.f, 0.f, height));
  }

  const Grid pose_ {.id = kDistrict, .origin = {-400, 0, 0}, .yaw_degrees = 30.f, .pitch_degrees = 4.f};
};

TEST_F(DistrictGravityTest, ABodyInADistrictsRoomIsPulledAlongTheDistrictsDown) {
  const flecs::entity body = world_.World().entity().set(At(InDistrict(1.f))).set(Gravity {});

  Advance(2);

  const Eigen::Vector3f expected = GridToWorld(pose_).linear() * Eigen::Vector3f(0.f, 0.f, -kTuning.gravity);
  EXPECT_TRUE(body.get<Gravity>().acceleration.isApprox(expected, kAccelerationTolerance));
  EXPECT_LT(body.get<Gravity>().acceleration.dot(Eigen::Vector3f::UnitZ()), -0.99f * kTuning.gravity);
  EXPECT_GT(body.get<Gravity>().acceleration.head<2>().norm(), 0.f) << "it leans";
}

TEST_F(DistrictGravityTest, ABodyOutsideEveryRoomFloatsAndTheMainGridsRoomsKeepTheirPull) {
  const flecs::entity outside = world_.World().entity().set(At(InDistrict(20.f))).set(Gravity {});
  const flecs::entity main_room = world_.World().entity().set(At(InBox(1.f))).set(Gravity {});

  Advance(2);

  EXPECT_FALSE(outside.get<Gravity>().Pulls());
  EXPECT_TRUE(main_room.get<Gravity>().acceleration.isApprox(Eigen::Vector3f(0.f, 0.f, -kTuning.gravity)));
}

TEST_F(DistrictGravityTest, ThePlayersUpTurnsFromTheDistrictsDownToTheMainGridsStepByStepNotAtOnce) {
  const flecs::entity player = world_.Player();
  player.set(At(InDistrict(1.f)));
  Advance(kFallTicks);
  const Eigen::Vector3f district_up = GridToWorld(pose_).linear() * Eigen::Vector3f::UnitZ();
  ASSERT_TRUE(player.get<z13::gravity::PlayerUp>().up.isApprox(district_up, kUpTolerance));

  player.set(At(InBox(1.f)));
  Advance(2);
  const Eigen::Vector3f after_a_step = player.get<z13::gravity::PlayerUp>().up;
  Advance(kFallTicks);

  EXPECT_GT(after_a_step.dot(district_up), Eigen::Vector3f::UnitZ().dot(district_up)) << "a step turns it part of the way";
  EXPECT_LT(after_a_step.dot(district_up), 1.f);
  EXPECT_TRUE(player.get<z13::gravity::PlayerUp>().up.isApprox(Eigen::Vector3f::UnitZ(), kUpTolerance));
}

}  // namespace
}  // namespace z13::station
