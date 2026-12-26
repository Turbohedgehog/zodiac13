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

#pragma once

#include <cstdint>

#include <Eigen/Core>

namespace z13::station {

struct GravityZone {
  using State = void;

  uint32_t id {};
  uint32_t gravity_route {};  // Zero denotes an ordinary frame.
  Eigen::Vector3d origin = Eigen::Vector3d::Zero();
  Eigen::Vector3d angles = Eigen::Vector3d::Zero();  // Yaw, pitch, roll in degrees.
  Eigen::Vector3d gravity = Eigen::Vector3d::Zero();  // World space.
  double height {};
  double transition_width {};
  Eigen::Vector3d gravity_sample_position = Eigen::Vector3d::Zero();  // World space.
};

struct GravityZoneVertex {
  using State = void;

  uint32_t zone {};
  uint32_t index {};
  Eigen::Vector2d point = Eigen::Vector2d::Zero();  // Local XY.
};

}  // namespace z13::station
