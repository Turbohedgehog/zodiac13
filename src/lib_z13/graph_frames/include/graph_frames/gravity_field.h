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

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include <Eigen/Geometry>

namespace z13::graph_frames {

// A simple polygon in local XY extruded from Z = 0 to height.
struct Frame {
  Eigen::Isometry3d pose = Eigen::Isometry3d::Identity();
  std::vector<Eigen::Vector2d> footprint;
  double height {};
  double transition_width {};
  Eigen::Vector3d gravity = Eigen::Vector3d::Zero();  // world space
};

struct FieldSample {
  std::vector<double> weights;
  Eigen::Vector3d gravity = Eigen::Vector3d::Zero();

  std::optional<Eigen::Vector3d> Up() const;
};

FieldSample Sample(std::span<const Frame> frames, const Eigen::Vector3d& point);

// Returns a frame only when its weight can be proven to reach 1 - epsilon throughout the world-space box. Requires 0 <= epsilon < 0.5.
std::optional<std::size_t> OwnerOf(std::span<const Frame> frames, const Eigen::AlignedBox3d& volume, double epsilon);

}  // namespace z13::graph_frames
