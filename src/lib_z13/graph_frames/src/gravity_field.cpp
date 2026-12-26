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

#include <z13/components/station/gravity_zone.h>
#include <z13/components/station/grid_pose.h>

namespace z13::graph_frames {
namespace {

constexpr double kGeometryEpsilon = std::numeric_limits<double>::epsilon();
constexpr double kNearZeroEpsilon = 1e-5;
constexpr double kUniqueOwnerEpsilonLimit = 0.5;
constexpr double kDirectionTolerance = 1e-8;
// Bound subdivision for volumes touching the boundary between pure and mixed ownership.
constexpr unsigned int kOwnershipSubdivisionDepth = 12;

inline bool IsTooSmallOrNaN(double value) {
  return value <= kNearZeroEpsilon || std::isnan(value);
}

double DistanceToEdge(const Eigen::Vector2d& point, const Eigen::Vector2d& first, const Eigen::Vector2d& second) {
  const Eigen::Vector2d edge = second - first;
  const double length = edge.stableNorm();
  if (length <= kGeometryEpsilon || std::isnan(length)) {
    return (point - first).norm();
  }
  const Eigen::Vector2d along = edge / length;
  const double projection = std::clamp((point - first).dot(along), 0.0, length);
  return (point - first - projection * along).norm();
}

std::optional<double> FootprintDepth(std::span<const Eigen::Vector2d> footprint, const Eigen::Vector2d& point) {
  if (footprint.size() < 3) {
    return std::nullopt;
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

std::optional<double> Depth(const Frame& frame, const Eigen::Vector3d& point) {
  const Eigen::Vector3d local = frame.pose.inverse() * point;
  const auto footprint_depth = FootprintDepth(frame.footprint, local.head<2>());
  if (!footprint_depth) {
    return std::nullopt;
  }
  return std::min({*footprint_depth, local.z(), frame.height - local.z()});
}

double Strength(double depth, double width) {
  if (depth <= 0.0 || std::isnan(depth)) {
    return 0.0;
  }
  if (width <= kGeometryEpsilon || std::isnan(width) || depth >= width) {
    return 1.0;
  }
  const double t = depth / width;
  // Here t runs from 0 at the frame boundary to 1 at the inner edge of the transition.
  // Before normalization, the strength joins constant 0 and 1 regions, so we want
  // f(0) = 0, f(1) = 1 and f'(0) = f'(1) = 0 to avoid jumps in slope.
  // Smoothstep is the lowest-degree polynomial that meets these conditions.
  // The conditions at 0 leave f(t) = a*t^3 + b*t^2. At 1, a + b = 1 and 3*a + 2*b = 0,
  // which give a = -2 and b = 3.
  return t * t * (3.0 - 2.0 * t);
}

bool Owns(std::span<const Frame> frames, std::size_t owner, const Eigen::AlignedBox3d& box, double threshold,
          unsigned int subdivisions_left) {
  const Eigen::Vector3d center = box.center();
  const double radius = (box.max() - center).norm();
  double owner_strength {};
  double owner_lower {};
  double other_strength {};
  double other_lower {};
  double other_upper {};
  // Signed depth is 1-Lipschitz, so each weight can be bounded over the box from its center.
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const auto& frame = frames[i];
    const auto depth = Depth(frame, center);
    if (!depth) {
      continue;
    }
    if (i == owner) {
      owner_strength = Strength(*depth, frame.transition_width);
      owner_lower = Strength(*depth - radius, frame.transition_width);
    } else {
      other_strength += Strength(*depth, frame.transition_width);
      other_lower += Strength(*depth - radius, frame.transition_width);
      other_upper += Strength(*depth + radius, frame.transition_width);
    }
  }
  if (!IsTooSmallOrNaN(owner_lower + other_lower) && owner_lower >= threshold * (owner_lower + other_upper)) {
    return true;
  }
  const double total = owner_strength + other_strength;
  if (subdivisions_left == 0 || IsTooSmallOrNaN(total) || owner_strength < threshold * total) {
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

Eigen::Vector3d InterpolateGravity(const Eigen::Vector3d& first, const Eigen::Vector3d& second, double t) {
  if (t <= 0.0) {
    return first;
  }
  if (t >= 1.0) {
    return second;
  }
  const double a = first.stableNorm();
  const double b = second.stableNorm();
  if (!std::isfinite(a) || !std::isfinite(b)) {
    return Eigen::Vector3d::Zero();
  }
  const double magnitude = (1.0 - t) * a + t * b;
  if (a <= kGeometryEpsilon) {
    return b <= kGeometryEpsilon ? Eigen::Vector3d::Zero().eval() : (magnitude / b * second).eval();
  }
  if (b <= kGeometryEpsilon) {
    return (magnitude / a * first).eval();
  }
  const Eigen::Vector3d from = first / a;
  const Eigen::Vector3d to = second / b;
  const double dot = std::clamp(from.dot(to), -1.0, 1.0);
  if (!std::isfinite(dot) || dot <= -1.0 + kDirectionTolerance) {
    // Invalid imported data has no unique spherical path.
    return (1.0 - t) * first + t * second;
  }
  if (dot >= 1.0 - kDirectionTolerance) {
    return magnitude * ((1.0 - t) * from + t * to).normalized();
  }
  const Eigen::Vector3d tangent = to - dot * from;
  const double tangent_length = tangent.norm();
  if (tangent_length <= kGeometryEpsilon) {
    return magnitude * from;
  }
  const double angle = std::atan2(tangent_length, dot);
  return magnitude * (std::cos(t * angle) * from + std::sin(t * angle) * (tangent / tangent_length));
}

Eigen::Vector3d RouteGravity(std::span<const Frame> frames, std::span<const double> weights,
                            const Eigen::Vector3d& point, std::size_t begin, std::size_t end) {
  std::size_t first = end;
  std::size_t last = end;
  for (std::size_t i = begin; i < end; ++i) {
    if (weights[i] > 0.0) {
      if (first == end) {
        first = i;
      }
      last = i;
    }
  }
  if (first == end) {
    return Eigen::Vector3d::Zero();
  }
  if (first == last) {
    return frames[first].gravity;
  }
  const Eigen::Vector3d segment = frames[last].gravity_sample_position - frames[first].gravity_sample_position;
  const double length_squared = segment.squaredNorm();
  if (length_squared <= kGeometryEpsilon * kGeometryEpsilon) {
    const double sum = weights[first] + weights[last];
    return InterpolateGravity(frames[first].gravity, frames[last].gravity, weights[last] / sum);
  }
  const double t = std::clamp((point - frames[first].gravity_sample_position).dot(segment) / length_squared, 0.0, 1.0);
  return InterpolateGravity(frames[first].gravity, frames[last].gravity, t);
}

}  // namespace

Frame FrameOfZone(const station::GravityZone& zone) {
  Frame frame;
  frame.pose.translation() = zone.origin;
  frame.pose.linear() = station::GridRotation(zone.angles.x(), zone.angles.y(), zone.angles.z());
  frame.height = zone.height;
  frame.transition_width = zone.transition_width;
  frame.gravity = zone.gravity;
  frame.gravity_route = zone.gravity_route;
  frame.gravity_sample_position = zone.gravity_sample_position;
  return frame;
}

bool ValidGravityPair(const Eigen::Vector3d& first, const Eigen::Vector3d& second) {
  if (!first.allFinite() || !second.allFinite()) {
    return false;
  }
  const double a = first.stableNorm();
  const double b = second.stableNorm();
  if (!std::isfinite(a) || !std::isfinite(b)) {
    return false;
  }
  if (a <= kGeometryEpsilon || b <= kGeometryEpsilon) {
    return true;
  }
  return (first / a).dot(second / b) > -1.0 + kDirectionTolerance;
}

std::optional<Eigen::Vector3d> Up(const FieldSample& sample) {
  const double magnitude = sample.gravity.stableNorm();
  if (magnitude <= kGeometryEpsilon || std::isnan(magnitude)) {
    return std::nullopt;
  }
  return -sample.gravity / magnitude;
}

FieldSample Sample(std::span<const Frame> frames, const Eigen::Vector3d& point) {
  FieldSample sample;
  sample.weights.reserve(frames.size());
  for (const auto& frame : frames) {
    const auto depth = Depth(frame, point);
    sample.weights.push_back(depth ? Strength(*depth, frame.transition_width) : 0.0);
  }
  const double total = std::accumulate(sample.weights.begin(), sample.weights.end(), 0.0);
  if (IsTooSmallOrNaN(total)) {
    std::ranges::fill(sample.weights, 0.0);
    return sample;
  }
  for (double& weight : sample.weights) {
    weight /= total;
  }
  for (std::size_t i = 0; i < frames.size();) {
    const uint32_t route = frames[i].gravity_route;
    if (route == 0) {
      sample.gravity += sample.weights[i] * frames[i].gravity;
      ++i;
      continue;
    }
    const std::size_t begin = i;
    double weight = 0.0;
    while (i < frames.size() && frames[i].gravity_route == route) {
      weight += sample.weights[i++];
    }
    if (weight > 0.0) {
      sample.gravity += weight * RouteGravity(frames, sample.weights, point, begin, i);
    }
  }
  return sample;
}

std::optional<std::size_t> OwnerOf(std::span<const Frame> frames, const Eigen::AlignedBox3d& volume, double epsilon) {
  if (volume.isEmpty() || epsilon < 0.0 || epsilon >= kUniqueOwnerEpsilonLimit || std::isnan(epsilon)) {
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
