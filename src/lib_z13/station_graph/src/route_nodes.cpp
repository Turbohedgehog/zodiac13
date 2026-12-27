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

#include "station_graph/route_nodes.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <utility>

namespace z13::editor::graph {

RoutePose PoseOf(const RouteNode& node) {
  const auto& q = node.rotation;
  return {.position = Eigen::Map<const Eigen::Vector3d>(node.position.data()),
          .orientation = Eigen::Quaterniond(q[0], q[1], q[2], q[3]).normalized().toRotationMatrix()};
}

RouteSelection SelectRoute(const Route& source, std::string_view start, std::size_t link_count,
                           std::span<const RouteLink> choices) {
  RouteSelection result {.route = source};
  result.route.nodes.clear();
  result.route.links.clear();

  std::map<std::string_view, std::reference_wrapper<const RouteNode>> nodes;
  for (const auto& node : source.nodes) {
    if (!nodes.emplace(node.id, std::cref(node)).second) {
      result.error = "Route node IDs must be unique.";
      return result;
    }
  }
  const auto start_node = nodes.find(start);
  if (start_node == nodes.end()) {
    result.error = "The start node is not in the route.";
    return result;
  }

  result.route.nodes.push_back(start_node->second.get());
  std::set<std::string_view> visited {start};
  std::string_view current = start;
  if (link_count == 0) {
    result.error = "The requested link count must be greater than zero.";
    return result;
  }

  for (std::size_t step = 0; step < link_count; ++step) {
    std::vector<const RouteLink*> outgoing;
    for (const RouteLink& link : source.links) {
      if (link.from == current) {
        outgoing.push_back(&link);
      }
    }
    if (outgoing.empty()) {
      result.error = "The route ends before the requested link count.";
      return result;
    }

    const RouteLink* selected = nullptr;
    if (outgoing.size() == 1) {
      selected = outgoing.front();
    } else {
      RouteBranch branch {.from = std::string(current)};
      for (const RouteLink* link : outgoing) {
        branch.destinations.push_back(link->to);
      }
      result.branches.push_back(std::move(branch));

      const RouteLink* choice = nullptr;
      std::size_t matching_choices = 0;
      for (const RouteLink& candidate : choices) {
        if (candidate.from == current) {
          choice = &candidate;
          ++matching_choices;
        }
      }
      if (matching_choices == 0) {
        result.error = "A route choice is required at a fork.";
        return result;
      }
      if (matching_choices != 1) {
        result.error = "More than one choice was supplied for a fork.";
        return result;
      }
      const auto matches = std::count_if(outgoing.begin(), outgoing.end(), [choice](const RouteLink* link) {
        return link->to == choice->to;
      });
      if (matches == 0) {
        result.error = "The selected destination is not available at this fork.";
        return result;
      }
      if (matches != 1) {
        result.error = "The fork has duplicate links to the selected destination.";
        return result;
      }
      selected = *std::find_if(outgoing.begin(), outgoing.end(), [choice](const RouteLink* link) {
        return link->to == choice->to;
      });
    }

    const auto destination = nodes.find(selected->to);
    if (destination == nodes.end()) {
      result.error = "A route link points to an unknown node.";
      return result;
    }
    if (!visited.insert(destination->first).second) {
      result.error = "The selected route repeats a node.";
      return result;
    }

    result.route.links.push_back(*selected);
    result.route.nodes.push_back(destination->second.get());
    current = destination->first;
  }
  return result;
}

}  // namespace z13::editor::graph
