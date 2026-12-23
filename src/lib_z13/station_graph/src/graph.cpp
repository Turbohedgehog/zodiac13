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

#include "station_graph/graph.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

#include <Eigen/Geometry>

namespace z13::editor::graph {

std::string CircleSampleId(const CircularTrajectory& circle, int sample) {
  return std::format("{}-{:02}", circle.id, sample);
}

DisplayTopology BuildDisplayTopology(const Graph& graph) {
  DisplayTopology topology {graph.display_nodes, graph.display_edges};
  for (const auto& circle : graph.circles) {
    if (circle.samples < kMinCircleSamples || circle.samples > kMaxCircleSamples) {
      continue;
    }
    const Eigen::Vector3d center = Eigen::Map<const Eigen::Vector3d>(circle.center.data());
    const Eigen::Vector3d axis = Eigen::Map<const Eigen::Vector3d>(circle.axis.data());
    const Eigen::Vector3d radial = Eigen::Map<const Eigen::Vector3d>(circle.radial_start.data());
    const Eigen::Vector3d tangent = axis.cross(radial);
    const auto id = [&](int i) { return CircleSampleId(circle, i); };
    for (int i = 0; i < circle.samples; ++i) {
      const double angle = 2 * std::numbers::pi * i / circle.samples;
      const Eigen::Vector3d position = center + circle.radius * (std::cos(angle) * radial + std::sin(angle) * tangent);
      topology.nodes.push_back({.id = id(i), .name = std::format("{} {:02}", circle.name, i + 1),
                                .position = {position.x(), position.y(), position.z()}});
      topology.edges.push_back({.from = id(i), .to = id((i + 1) % circle.samples)});
    }
    for (const auto& connection : circle.connections) {
      if (connection.sample < 0 || connection.sample >= circle.samples) {
        continue;
      }
      topology.edges.push_back({.from = connection.room, .to = id(connection.sample)});
    }
  }
  return topology;
}

bool IsSectionPreset(std::string_view section) {
  return std::ranges::find(kSectionPresets, section) != kSectionPresets.end();
}


namespace {

template <typename Items>
std::optional<std::size_t> IndexOfId(const Items& items, std::string_view id) {
  const auto found = std::ranges::find(items, id, &Items::value_type::id);
  if (found == items.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(found - items.begin());
}

}  // namespace

std::optional<std::size_t> FindNode(const Graph& graph, std::string_view id) {
  return IndexOfId(graph.nodes, id);
}

std::optional<std::size_t> FindEdge(const Graph& graph, std::string_view id) {
  return IndexOfId(graph.edges, id);
}

}  // namespace z13::editor::graph
