// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include <array>
#include <expected>
#include <string>
#include <vector>

#include <Eigen/Core>

#include "station_graph/graph.h"

namespace z13::editor::graph {

struct GraphPreview {
  struct Segment {
    Eigen::Vector3f a;
    Eigen::Vector3f b;
  };

  Graph graph;
  std::vector<Segment> segments;
  std::vector<Segment> gravity_arrows;
};

using ProfileFace = std::array<Eigen::Vector3i, 3>;

struct ProfilePreview {
  Route route;
  std::expected<std::vector<ProfileFace>, std::string> faces = std::unexpected("Profile preview unavailable");
};

}  // namespace z13::editor::graph
