// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <array>
#include <span>
#include <vector>

#include <Eigen/Core>
#include <z13/components/station/rooms.h>

namespace z13::overlay {

struct View {
  const Eigen::Matrix4f& view;
  const Eigen::Matrix4f& projection;
  int height;
  float near_depth;
};

struct Ribbon {
  std::array<Eigen::Vector3f, 6> vertices;
  std::array<unsigned char, 4> color;
};

void PrepareWideSegments(std::span<const station::OverlaySegment> segments, const View& view,
                         std::vector<Ribbon>& ribbons);

}  // namespace z13::overlay
