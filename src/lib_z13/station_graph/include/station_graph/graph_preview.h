// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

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

}  // namespace z13::editor::graph
