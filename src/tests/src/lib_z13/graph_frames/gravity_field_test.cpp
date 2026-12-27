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
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

#include <graph_frames/gravity_field.h>

namespace z13::graph_frames {
namespace {

constexpr double kTolerance = 1e-10;
constexpr double kOwnershipTolerance = 0.01;
constexpr double kRoomHalfSide = 2.0;

Frame SquareFrame(const Eigen::Vector3d& gravity) {
  return {.footprint = {{-4.0, -4.0}, {4.0, -4.0}, {4.0, 4.0}, {-4.0, 4.0}},
          .height = 8.0,
          .transition_width = 2.0,
          .gravity = gravity};
}

TEST(FrameFieldTest, ThreeOverlappingFramesNormalizeTheirSmoothedDepths) {
  std::array frames {SquareFrame(Eigen::Vector3d::UnitX()), SquareFrame(Eigen::Vector3d::UnitY()),
                     SquareFrame(Eigen::Vector3d::UnitZ())};
  frames[1].pose.translation().x() = 3.0;
  frames[2].pose.translation().z() = 3.5;
  const auto sample = Sample(frames, {0.0, 0.0, 4.0});

  ASSERT_EQ(sample.weights.size(), frames.size());
  EXPECT_NEAR(std::accumulate(sample.weights.begin(), sample.weights.end(), 0.0), 1.0, kTolerance);
  EXPECT_NEAR(sample.weights[0], 64.0 / 106.0, kTolerance);
  EXPECT_NEAR(sample.weights[1], 32.0 / 106.0, kTolerance);
  EXPECT_NEAR(sample.weights[2], 10.0 / 106.0, kTolerance);
  EXPECT_TRUE(sample.gravity.isApprox(Eigen::Vector3d(64.0, 32.0, 10.0) / 106.0, kTolerance));
}

TEST(FrameFieldTest, EqualOpposingGravityCancelsWithoutAnUpDirection) {
  const std::array frames {SquareFrame(Eigen::Vector3d::UnitZ()), SquareFrame(-Eigen::Vector3d::UnitZ())};
  const auto sample = Sample(frames, {0.0, 0.0, 4.0});

  EXPECT_TRUE(sample.gravity.isZero(kTolerance));
  EXPECT_FALSE(Up(sample));
}

TEST(FrameFieldTest, ARouteInterpolatesDirectionAndMagnitudeBeforeBlendingWithOtherFrames) {
  std::array frames {SquareFrame(2.0 * Eigen::Vector3d::UnitX()), SquareFrame(6.0 * Eigen::Vector3d::UnitY()),
                     SquareFrame(Eigen::Vector3d::UnitZ())};
  frames[0].gravity_route = 1;
  frames[1].gravity_route = 1;
  frames[0].gravity_sample_position = {-2.0, 0.0, 4.0};
  frames[1].gravity_sample_position = {2.0, 0.0, 4.0};

  const auto sample = Sample(frames, {0.0, 0.0, 4.0});
  const Eigen::Vector3d expected = (2.0 / 3.0) * (4.0 / std::sqrt(2.0)) * Eigen::Vector3d(1.0, 1.0, 0.0)
                                   + Eigen::Vector3d::UnitZ() / 3.0;
  EXPECT_TRUE(sample.gravity.isApprox(expected, kTolerance));
  for (double weight : sample.weights) {
    EXPECT_NEAR(weight, 1.0 / 3.0, kTolerance);
  }

  const auto start = Sample(std::span(frames).first(2), {-2.0, 0.0, 4.0});
  const auto end = Sample(std::span(frames).first(2), {2.0, 0.0, 4.0});
  EXPECT_TRUE(start.gravity.isApprox(frames[0].gravity, kTolerance));
  EXPECT_TRUE(end.gravity.isApprox(frames[1].gravity, kTolerance));
}

TEST(FrameFieldTest, AZeroGravityEndpointUsesTheOtherDirection) {
  std::array frames {SquareFrame(Eigen::Vector3d::Zero()), SquareFrame(4.0 * Eigen::Vector3d::UnitY())};
  frames[0].gravity_route = 1;
  frames[1].gravity_route = 1;
  frames[0].gravity_sample_position = {-2.0, 0.0, 4.0};
  frames[1].gravity_sample_position = {2.0, 0.0, 4.0};
  EXPECT_TRUE(Sample(frames, {0.0, 0.0, 4.0}).gravity.isApprox(2.0 * Eigen::Vector3d::UnitY(), kTolerance));
}

TEST(FrameFieldTest, GravityPairsRejectAntipodesAndNonfiniteValues) {
  EXPECT_TRUE(ValidGravityPair(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitX()));
  EXPECT_TRUE(ValidGravityPair(Eigen::Vector3d::UnitX(), Eigen::Vector3d(1.0, 1e-10, 0.0)));
  EXPECT_FALSE(ValidGravityPair(Eigen::Vector3d::UnitX(), -Eigen::Vector3d::UnitX()));
  EXPECT_FALSE(ValidGravityPair(Eigen::Vector3d::UnitX(),
                                 Eigen::Vector3d(std::numeric_limits<double>::infinity(), 0.0, 0.0)));
}

TEST(FrameFieldTest, AFrameUsesItsFullRigidPoseAndWorldSpaceGravity) {
  Frame frame = SquareFrame(-Eigen::Vector3d::UnitY());
  frame.pose.translate(Eigen::Vector3d(10.0, 20.0, 30.0));
  frame.pose.rotate(Eigen::AngleAxisd(std::numbers::pi / 2.0, Eigen::Vector3d::UnitX()));

  const auto inside = Sample(std::span(&frame, 1), {10.0, 16.0, 30.0});
  const auto outside = Sample(std::span(&frame, 1), {10.0, 24.0, 30.0});

  EXPECT_DOUBLE_EQ(inside.weights[0], 1.0);
  ASSERT_TRUE(Up(inside));
  EXPECT_TRUE(Up(inside)->isApprox(Eigen::Vector3d::UnitY(), kTolerance));
  EXPECT_DOUBLE_EQ(outside.weights[0], 0.0);
  EXPECT_FALSE(Up(outside));
}

TEST(FrameFieldTest, AConcaveFootprintLeavesItsNotchOutside) {
  Frame frame = SquareFrame(-Eigen::Vector3d::UnitZ());
  frame.footprint = {{0.0, 0.0}, {4.0, 0.0}, {4.0, 1.0}, {1.0, 1.0}, {1.0, 4.0}, {0.0, 4.0}};
  frame.transition_width = 0.0;

  EXPECT_DOUBLE_EQ(Sample(std::span(&frame, 1), {0.5, 3.0, 4.0}).weights[0], 1.0);
  EXPECT_DOUBLE_EQ(Sample(std::span(&frame, 1), {3.0, 3.0, 4.0}).weights[0], 0.0);
}

TEST(FrameFieldTest, AFrameWithoutAPolygonDoesNotContribute) {
  Frame frame = SquareFrame(-Eigen::Vector3d::UnitZ());
  frame.footprint.resize(2);
  const Eigen::Vector3d point(0.0, 0.0, 4.0);
  const Eigen::AlignedBox3d volume(point, point);
  const std::span frames(&frame, 1);

  EXPECT_DOUBLE_EQ(Sample(frames, point).weights[0], 0.0);
  EXPECT_FALSE(OwnerOf(frames, volume, kOwnershipTolerance));
}

TEST(FrameFieldTest, NegligibleTotalStrengthDoesNotProduceGravityOrOwnership) {
  const Frame frame = SquareFrame(-Eigen::Vector3d::UnitZ());
  const std::span frames(&frame, 1);
  const Eigen::Vector3d near_boundary(0.0, 0.0, 0.001);
  const Eigen::Vector3d farther_inside(0.0, 0.0, 0.01);

  const auto weak = Sample(frames, near_boundary);
  EXPECT_DOUBLE_EQ(weak.weights[0], 0.0);
  EXPECT_FALSE(Up(weak));
  EXPECT_FALSE(OwnerOf(frames, Eigen::AlignedBox3d(near_boundary, near_boundary), kOwnershipTolerance));

  EXPECT_DOUBLE_EQ(Sample(frames, farther_inside).weights[0], 1.0);
  EXPECT_EQ(OwnerOf(frames, Eigen::AlignedBox3d(farther_inside, farther_inside), kOwnershipTolerance), 0U);
}

TEST(FrameFieldTest, OwnershipRequiresTheWholeVolumeToMeetTheThreshold) {
  std::array frames {SquareFrame(-Eigen::Vector3d::UnitZ()), SquareFrame(Eigen::Vector3d::UnitX())};
  frames[1].pose.translation().x() = 5.0;
  const Eigen::Vector3d half_size(kRoomHalfSide, kRoomHalfSide, kRoomHalfSide);
  const Eigen::Vector3d pure_center(-1.0, 0.0, 4.0);
  const Eigen::Vector3d mixed_center(0.0, 0.0, 4.0);
  const Eigen::AlignedBox3d pure(pure_center - half_size, pure_center + half_size);
  const Eigen::AlignedBox3d mixed(mixed_center - half_size, mixed_center + half_size);

  EXPECT_EQ(OwnerOf(frames, pure, kOwnershipTolerance), 0U);
  EXPECT_DOUBLE_EQ(Sample(frames, mixed_center).weights[0], 1.0);
  EXPECT_FALSE(OwnerOf(frames, mixed, kOwnershipTolerance));
}

}  // namespace
}  // namespace z13::graph_frames
