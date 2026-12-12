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

#include <Eigen/Dense>

#include <lib_core/utils/math.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/input/input_events.h>
#include <z13/components/station/block_changes.h>
#include <z13/components/station/block_spec.h>
#include <z13/components/station/building.h>
#include <z13/components/utility/gravity.h>
#include <z13_settings/physics_tuning.h>

#include "../../z13_module/tests/support/z13_test_world.h"

namespace z13::bullet_module {
namespace {

constexpr float kFrameTime = 1.f / 60.f;
constexpr uint32_t kFloorPrimitiveId = 2;  // the wall's box (assets/station/palette.json)
constexpr uint32_t kLadderPrimitiveId = 32;
const Eigen::Vector3i kFloorSize {128, 128, 2};
const Eigen::Vector3i kFloorCell {-64, -64, 0};
constexpr float kFloorTop = 2 * z13::station::kCellSize;
// A metre wide and eight tall, standing on the floor at y = 2 m.
const Eigen::Vector3i kLadderSize {4, 1, 32};
const Eigen::Vector3i kLadderCell {0, 8, 2};
const Eigen::Vector3f kGravity {0.f, 0.f, -9.8f};
// In front of the ladder, a hand's reach from it.
const Eigen::Vector2f kBeforeTheLadder {0.5f, 1.6f};
const Eigen::Vector2f kAwayFromTheLadder {5.f, 1.6f};
constexpr int kSecondOfFrames = 60;
// The plate stands at y = 2 m and is a quarter of a metre thick.
constexpr float kPastThePlateY = 2.3f;
// What the settle after a step may differ by (the sweep leaves a skin above the floor).
constexpr float kStandTolerance = 5e-2f;
constexpr float kMinClimb = 1.f;
constexpr float kDeckEdgeX = 4 * z13::station::kCellSize;

const float kEyeHeight = z13::PhysicsTuning {}.eye_height;
const float kStandingZ = kFloorTop + kEyeHeight;

flecs::entity Stand(z13::testing::Z13TestWorld& test_world, const Eigen::Vector2f& at,
                    const Eigen::Vector3i& ladder_size = kLadderSize) {
  z13::station::SpawnBlock(test_world.World().entity(), {.spec = {.type_id = kFloorPrimitiveId, .size = kFloorSize},
                                                          .cell = kFloorCell});
  z13::station::SpawnBlock(test_world.World().entity(), {.spec = {.type_id = kLadderPrimitiveId, .size = ladder_size},
                                                          .cell = kLadderCell});
  flecs::entity player = test_world.Player();
  player.set(z13::gravity::Gravity {.acceleration = kGravity});
  player.set(z13::gameplay::PlayerMotion {.grounded = true});
  Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
  z13::math::SetTranslation(Eigen::Vector3f(at.x(), at.y(), kStandingZ), transform);
  player.set(transform);
  test_world.Tick(kFrameTime);
  return player;
}

Eigen::Vector3f PositionOf(flecs::entity entity) {
  return z13::math::ExtractTranslation<float>(entity.get<Eigen::Matrix4f>());
}

void Hold(z13::testing::Z13TestWorld& test_world, z13::fbs::input::Keycode key, int frames) {
  z13::input::KeyboardDownEvent down;
  down.keycode.code = key;
  test_world.EmitInput(down);
  for (int i = 0; i < frames; ++i) {
    test_world.Tick(kFrameTime);
  }
  z13::input::KeyboardUpEvent up;
  up.keycode.code = key;
  test_world.EmitInput(up);
}

void Wait(z13::testing::Z13TestWorld& test_world, int frames) {
  for (int i = 0; i < frames; ++i) {
    test_world.Tick(kFrameTime);
  }
}

TEST(LadderTest, ForwardAtTheLadderClimbsIt) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kBeforeTheLadder);

  Hold(test_world, z13::fbs::input::Keycode::KEY_W, kSecondOfFrames);

  EXPECT_GT(PositionOf(player).z(), kStandingZ + kMinClimb);
  EXPECT_NEAR(PositionOf(player).x(), kBeforeTheLadder.x(), kStandTolerance);
  EXPECT_TRUE(player.get<z13::gameplay::PlayerMotion>().climbing);
}

TEST(LadderTest, AClimberHoldsOnWhenNoKeyIsPressed) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kBeforeTheLadder);
  Hold(test_world, z13::fbs::input::Keycode::KEY_W, kSecondOfFrames);
  const float height = PositionOf(player).z();

  Wait(test_world, kSecondOfFrames);

  EXPECT_NEAR(PositionOf(player).z(), height, kStandTolerance);
}

TEST(LadderTest, BackwardClimbsDownToTheFloorAndLetsGo) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kBeforeTheLadder);
  Hold(test_world, z13::fbs::input::Keycode::KEY_W, kSecondOfFrames);

  Hold(test_world, z13::fbs::input::Keycode::KEY_S, 2 * kSecondOfFrames);

  EXPECT_NEAR(PositionOf(player).z(), kStandingZ, kStandTolerance);
  EXPECT_TRUE(player.get<z13::gameplay::PlayerMotion>().grounded);
  EXPECT_FALSE(player.get<z13::gameplay::PlayerMotion>().climbing);
}

// A deck beside the ladder, 3 m above the floor; the ladder stands a handrail's height (0.9 m, see
// docs/station-systems-plan.md) over it, so the climber's feet clear the deck as his head leaves the ladder.
const Eigen::Vector3i kDeckCell {4, -64, 12};
const Eigen::Vector3i kDeckSize {120, 128, 2};
const Eigen::Vector3i kShortLadderSize {4, 1, 16};
constexpr float kDeckTop = 14 * z13::station::kCellSize;
constexpr int kClimbAndWalkOnFrames = 4 * kSecondOfFrames;

TEST(LadderTest, AtTheTopTheClimberWalksOntoTheDeck) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kBeforeTheLadder, kShortLadderSize);
  z13::station::SpawnBlock(test_world.World().entity(), {.spec = {.type_id = kFloorPrimitiveId, .size = kDeckSize},
                                                          .cell = kDeckCell});

  Hold(test_world, z13::fbs::input::Keycode::KEY_W, kClimbAndWalkOnFrames);

  EXPECT_NEAR(PositionOf(player).z(), kDeckTop + kEyeHeight, kStandTolerance);
  EXPECT_GT(PositionOf(player).x(), kDeckEdgeX);
  EXPECT_TRUE(player.get<z13::gameplay::PlayerMotion>().grounded);
}

TEST(LadderTest, AwayFromTheLadderForwardWalksOn) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kAwayFromTheLadder);

  Hold(test_world, z13::fbs::input::Keycode::KEY_W, kSecondOfFrames);

  EXPECT_NEAR(PositionOf(player).z(), kStandingZ, kStandTolerance);
  EXPECT_GT(PositionOf(player).x(), kAwayFromTheLadder.x());
  EXPECT_FALSE(player.get<z13::gameplay::PlayerMotion>().climbing);
}

TEST(LadderTest, ALadderDoesNotStopAWalkingPlayer) {
  z13::testing::Z13TestWorld test_world;
  const flecs::entity player = Stand(test_world, kBeforeTheLadder);

  Hold(test_world, z13::fbs::input::Keycode::KEY_A, kSecondOfFrames / 4);

  EXPECT_GT(PositionOf(player).y(), kPastThePlateY);
}

}  // namespace
}  // namespace z13::bullet_module
