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

#include "graph_frames/gravity_field.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace z13::graph_frames {
namespace {

constexpr double kUniqueOwnerEpsilonLimit = 0.5;
// Bound subdivision for volumes touching the boundary between pure and mixed ownership.
constexpr int kOwnershipSubdivisionDepth = 12;

double DistanceToEdge(const Eigen::Vector2d& point, const Eigen::Vector2d& first, const Eigen::Vector2d& second) {
  const Eigen::Vector2d edge = second - first;
  const double length = edge.stableNorm();
  if (!(length > std::numeric_limits<double>::min())) {
    return (point - first).norm();
  }
  const Eigen::Vector2d along = edge / length;
  const double projection = std::clamp((point - first).dot(along), 0.0, length);
  return (point - first - projection * along).norm();
}

double FootprintDepth(std::span<const Eigen::Vector2d> footprint, const Eigen::Vector2d& point) {
  if (footprint.size() < 3) {
    return -std::numeric_limits<double>::infinity();
  }
  bool inside = false;
  double distance = std::numeric_limits<double>::infinity();
  Eigen::Vector2d first = footprint.back();
  for (const auto& second : footprint) {
    distance = std::min(distance, DistanceToEdge(point, first, second));
    const double rise = second.y() - first.y();
    if ((first.y() > point.y()) != (second.y() > point.y())) {
      const Eigen::Vector2d offset = point - first;
      const double side = (second.x() - first.x()) * offset.y() - rise * offset.x();
      if ((rise > 0.0 && side > 0.0) || (rise < 0.0 && side < 0.0)) {
        inside = !inside;
      }
    }
    first = second;
  }
  return inside ? distance : -distance;
}

double Depth(const Frame& frame, const Eigen::Vector3d& point) {
  const Eigen::Vector3d local = frame.pose.inverse() * point;
  return std::min({FootprintDepth(frame.footprint, local.head<2>()), local.z(), frame.height - local.z()});
}

double Strength(double depth, double width) {
  if (!(depth > 0.0)) {
    return 0.0;
  }
  if (!(width > std::numeric_limits<double>::min()) || depth >= width) {
    return 1.0;
  }
  const double t = depth / width;
  return t * t * (3.0 - 2.0 * t);
}

bool Owns(std::span<const Frame> frames, std::size_t owner, const Eigen::AlignedBox3d& box, double threshold,
          int subdivisions_left) {
  const Eigen::Vector3d center = box.center();
  const double radius = (box.max() - center).norm();
  double owner_strength {};
  double owner_lower {};
  double other_strength {};
  double other_upper {};
  // Signed depth is 1-Lipschitz, so each weight can be bounded over the box from its center.
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const auto& frame = frames[i];
    const double depth = Depth(frame, center);
    if (i == owner) {
      owner_strength = Strength(depth, frame.transition_width);
      owner_lower = Strength(depth - radius, frame.transition_width);
    } else {
      other_strength += Strength(depth, frame.transition_width);
      other_upper += Strength(depth + radius, frame.transition_width);
    }
  }
  if (owner_lower > std::numeric_limits<double>::min() && owner_lower >= threshold * (owner_lower + other_upper)) {
    return true;
  }
  if (subdivisions_left == 0 || owner_strength <= 0.0 ||
      owner_strength < threshold * (owner_strength + other_strength)) {
    return false;
  }

  Eigen::Index axis {};
  box.sizes().maxCoeff(&axis);
  Eigen::AlignedBox3d lower = box;
  Eigen::AlignedBox3d upper = box;
  lower.max()[axis] = center[axis];
  upper.min()[axis] = center[axis];
  return Owns(frames, owner, lower, threshold, subdivisions_left - 1) &&
         Owns(frames, owner, upper, threshold, subdivisions_left - 1);
}

}  // namespace

std::optional<Eigen::Vector3d> FieldSample::Up() const {
  const double magnitude = gravity.stableNorm();
  if (!(magnitude > std::numeric_limits<double>::min())) {
    return std::nullopt;
  }
  return -gravity / magnitude;
}

FieldSample Sample(std::span<const Frame> frames, const Eigen::Vector3d& point) {
  FieldSample sample;
  sample.weights.reserve(frames.size());
  for (const auto& frame : frames) {
    sample.weights.push_back(Strength(Depth(frame, point), frame.transition_width));
  }
  const double total = std::accumulate(sample.weights.begin(), sample.weights.end(), 0.0);
  if (!(total > std::numeric_limits<double>::min())) {
    std::ranges::fill(sample.weights, 0.0);
    return sample;
  }
  for (std::size_t i = 0; i < frames.size(); ++i) {
    sample.weights[i] /= total;
    sample.gravity += sample.weights[i] * frames[i].gravity;
  }
  return sample;
}

std::optional<std::size_t> OwnerOf(std::span<const Frame> frames, const Eigen::AlignedBox3d& volume, double epsilon) {
  if (volume.isEmpty() || !(epsilon >= 0.0 && epsilon < kUniqueOwnerEpsilonLimit)) {
    return std::nullopt;
  }
  const auto sample = Sample(frames, volume.center());
  const auto best = std::ranges::max_element(sample.weights);
  const double threshold = 1.0 - epsilon;
  if (best == sample.weights.end() || *best < threshold) {
    return std::nullopt;
  }
  const auto owner = static_cast<std::size_t>(best - sample.weights.begin());
  if (Owns(frames, owner, volume, threshold, kOwnershipSubdivisionDepth)) {
    return owner;
  }
  return std::nullopt;
}

}  // namespace z13::graph_frames
