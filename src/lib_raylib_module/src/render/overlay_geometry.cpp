// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "overlay_geometry.h"

#include <algorithm>
#include <cmath>

#include <Eigen/Geometry>
#include <Eigen/LU>
#include <lib_core/utils/math.h>
#include <z13/components/station/block_spec.h>

namespace z13::overlay {

// Keep ribbon width constant in screen pixels as the endpoints move in depth.
void PrepareWideSegments(std::span<const station::OverlaySegment> segments, const View& camera,
                         std::vector<Ribbon>& ribbons) {
  ribbons.clear();
  const auto& view = camera.view;
  const auto& projection = camera.projection;
  const int height = camera.height;
  constexpr float kHalfWidthPixels = 1.5f;
  constexpr float kNearPlanePadding = 0.01f;
  constexpr float kShortSegmentWidthFraction = 0.7f;
  constexpr float kMinLength = 1e-6f;
  constexpr float cell = z13::station::kCellSize;
  const float scale = height * projection(1, 1);
  const float near_depth = camera.near_depth * (1.f + kNearPlanePadding);
  if (height <= 0 || !std::isfinite(scale) || scale <= z13::math::kEpsilon ||
      !std::isfinite(near_depth) || near_depth <= z13::math::kEpsilon) {
    return;
  }

  const float determinant = view.determinant();
  if (!view.allFinite() || !projection.allFinite() || !std::isfinite(determinant) ||
      std::abs(determinant) <= z13::math::kEpsilon) {
    return;
  }
  const Eigen::Matrix4f inverse = view.inverse();
  if (!inverse.allFinite()) {
    return;
  }
  const float pixel_scale = 2.f * kHalfWidthPixels / scale;
  const bool symmetric_perspective = projection(3, 2) == -1.f && projection(3, 3) == 0.f &&
                                     projection(0, 2) == 0.f && projection(1, 2) == 0.f &&
                                     std::isfinite(projection(0, 0)) && projection(0, 0) > z13::math::kEpsilon &&
                                     projection(1, 1) > z13::math::kEpsilon;
  const float x_limit = symmetric_perspective ? 1.f / projection(0, 0) + pixel_scale : 0.f;
  const float y_limit = symmetric_perspective ? 1.f / projection(1, 1) + pixel_scale : 0.f;
  const Eigen::AffineCompact3f to_world(inverse.topRows<3>());
  const Eigen::AffineCompact3f to_view(view.topRows<3>());
  const auto view_point = [&](const Eigen::Vector3f& p) {
    return Eigen::Vector3f(to_view * (p * cell));
  };
  ribbons.reserve(segments.size());
  for (const auto& segment : segments) {
    Eigen::Vector3f a = view_point(segment.a), b = view_point(segment.b);
    if (!a.allFinite() || !b.allFinite() || (-a.z() < near_depth && -b.z() < near_depth)) {
      continue;
    }
    if (-a.z() < near_depth) {
      const float dz = b.z() - a.z();
      if (!std::isfinite(dz) || std::abs(dz) <= z13::math::kEpsilon) {
        continue;
      }
      a = a + ((-near_depth - a.z()) / dz) * (b - a);
    }
    if (-b.z() < near_depth) {
      const float dz = a.z() - b.z();
      if (!std::isfinite(dz) || std::abs(dz) <= z13::math::kEpsilon) {
        continue;
      }
      b = b + ((-near_depth - b.z()) / dz) * (a - b);
    }
    if (!a.allFinite() || !b.allFinite() || -a.z() <= z13::math::kEpsilon || -b.z() <= z13::math::kEpsilon) {
      continue;
    }
    if (symmetric_perspective) {
      const float x_limit_a = -a.z() * x_limit;
      const float x_limit_b = -b.z() * x_limit;
      const float y_limit_a = -a.z() * y_limit;
      const float y_limit_b = -b.z() * y_limit;
      if ((a.x() < -x_limit_a && b.x() < -x_limit_b) || (a.x() > x_limit_a && b.x() > x_limit_b) ||
          (a.y() < -y_limit_a && b.y() < -y_limit_b) || (a.y() > y_limit_a && b.y() > y_limit_b)) {
        continue;
      }
    }
    const Eigen::Vector2f delta = b.head<2>() / -b.z() - a.head<2>() / -a.z();
    const float length = delta.norm();
    if (!std::isfinite(length)) {
      continue;
    }
    Ribbon ribbon {.color = {segment.color[0], segment.color[1], segment.color[2], segment.color[3]}};
    auto& v = ribbon.vertices;
    if (length < std::max(kMinLength, pixel_scale * kShortSegmentWidthFraction)) {
      const Eigen::Vector3f center = 0.5f * (a + b);
      const float r = pixel_scale * -center.z();
      const Eigen::Vector3f right = to_world * Eigen::Vector3f{center.x() + r, center.y(), center.z()};
      const Eigen::Vector3f top = to_world * Eigen::Vector3f{center.x(), center.y() + r, center.z()};
      const Eigen::Vector3f left = to_world * Eigen::Vector3f{center.x() - r, center.y(), center.z()};
      const Eigen::Vector3f bottom = to_world * Eigen::Vector3f{center.x(), center.y() - r, center.z()};
      v = {right, top, left, right, left, bottom};
    } else {
      const float nx = -delta.y() / length * pixel_scale, ny = delta.x() / length * pixel_scale;
      const float ar = -a.z(), br = -b.z();
      const Eigen::Vector3f am = to_world * Eigen::Vector3f{a.x() - nx * ar, a.y() - ny * ar, a.z()};
      const Eigen::Vector3f ap = to_world * Eigen::Vector3f{a.x() + nx * ar, a.y() + ny * ar, a.z()};
      const Eigen::Vector3f bm = to_world * Eigen::Vector3f{b.x() - nx * br, b.y() - ny * br, b.z()};
      const Eigen::Vector3f bp = to_world * Eigen::Vector3f{b.x() + nx * br, b.y() + ny * br, b.z()};
      v = {am, bm, bp, am, bp, ap};
    }
    ribbons.push_back(ribbon);
  }
}

}  // namespace z13::overlay
