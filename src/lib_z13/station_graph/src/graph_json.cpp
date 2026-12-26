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

#include "station_graph/graph_json.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <vector>

#include <rfl.hpp>
#include <rfl/json.hpp>

#include "station_graph/property_schema.h"
#include "station_graph/graph_geometry.h"
#include "station_graph/graph_room_features.h"

namespace z13::editor::graph {

namespace {

// The file's shape; the graph's types hold Eigen vectors, which the file spells out as numbers.
struct BoxJson {
  int x {};
  int y {};
  int z {};
  int w {};
  int d {};
};

struct NodeJson {
  std::string id;
  std::optional<std::string> name;
  BoxJson box;
  std::optional<PropertyMap> properties;
  std::optional<std::string> frame;
  std::optional<std::string> section;
  std::optional<RoomFeatures> features;
};

struct EdgeJson {
  std::string id;
  std::string from;
  std::string to;
  std::optional<PropertyMap> properties;
};

struct GraphJson {
  int version {};
  std::vector<NodeJson> nodes;
  std::vector<EdgeJson> edges;
  std::optional<std::vector<GraphFrame>> frames;
  std::optional<std::vector<Route>> routes;
  std::optional<std::vector<DisplayNode>> display_nodes;
  std::optional<std::vector<DisplayEdge>> display_edges;
};

Node NodeOf(const NodeJson& json) {
  return {.id = json.id,
          .name = json.name.value_or(json.id),
          .box = {.origin = {json.box.x, json.box.y, json.box.z}, .size = {json.box.w, json.box.d}},
          .properties = json.properties.value_or(PropertyMap {}),
          .frame = json.frame.value_or(std::string(kDefaultFrameId)),
          .section = json.section.value_or(std::string(kSectionPresets.front())),
          .features = json.features};
}

NodeJson JsonOf(const Node& node) {
  return {.id = node.id,
          .name = node.name,
          .box = {.x = node.box.origin.x(),
                  .y = node.box.origin.y(),
                  .z = node.box.origin.z(),
                  .w = node.box.size.x(),
                  .d = node.box.size.y()},
          .properties = node.properties,
          .frame = node.frame,
          .section = node.section,
          .features = node.features};
}

bool IsFinite(double value) {
  return std::isfinite(value);
}

bool CheckRoute(const Route& route, std::set<std::string>& ids) {
  return !route.id.empty() && ids.insert(route.id).second && !route.name.empty() && route.nodes.size() >= 2 &&
         IsFinite(route.profile_width) && route.profile_width > 0 && IsFinite(route.profile_height) &&
         route.profile_height > 0 && route.lamp_count >= 0 && static_cast<std::size_t>(route.lamp_count) <= route.nodes.size();
}

bool CheckRouteNode(const RouteNode& node, std::set<std::string>& ids) {
  constexpr double kQuaternionTolerance = 1e-6;
  const auto& q = node.rotation;
  const double norm_squared = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
  return !node.id.empty() && ids.insert(node.id).second && std::ranges::all_of(node.position, IsFinite) &&
         std::ranges::all_of(q, IsFinite) && std::abs(norm_squared - 1) <= kQuaternionTolerance &&
         (!node.gravity || std::ranges::all_of(*node.gravity, IsFinite));
}

bool CheckRouteLink(const RouteLink& link, const Route& route, const std::set<std::string_view>& rooms,
                    std::set<std::pair<std::string, std::string>>& links) {
  const auto local = [&route](std::string_view id) {
    return std::ranges::any_of(route.nodes, [id](const RouteNode& node) { return node.id == id; });
  };
  return link.from != link.to && (local(link.from) || rooms.contains(link.from)) &&
         (local(link.to) || rooms.contains(link.to)) && (local(link.from) || local(link.to)) &&
         links.emplace(link.from, link.to).second;
}

z13::Status Validate(const Graph& graph) {
  auto schema = StationPropertySchema();
  if (!schema) {
    return std::unexpected(schema.error());
  }
  constexpr double kQuaternionNormTolerance = 1e-6;
  std::set<std::string_view> frames;
  for (const GraphFrame& frame : graph.frames) {
    if (frame.id.empty() || !frames.insert(frame.id).second) {
      return std::unexpected(std::format("invalid or duplicate frame ID '{}'", frame.id));
    }
    const auto& q = frame.rotation;
    const double norm_squared = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::ranges::all_of(frame.gravity, [](double x) { return std::isfinite(x) && std::abs(x) <= 100.; }) ||
        frame.footprint.size() < 3 || !(frame.height > 0) || !(frame.transition_width >= 0) ||
        !std::isfinite(norm_squared) || std::abs(norm_squared - 1) > kQuaternionNormTolerance) {
      return std::unexpected(std::format("invalid geometry for frame '{}'", frame.id));
    }
  }
  if (frames.empty()) {
    frames.insert(kDefaultFrameId);
  }
  std::set<std::string_view> nodes;
  for (const Node& node : graph.nodes) {
    if (node.id.empty() || !nodes.insert(node.id).second || !frames.contains(node.frame)) {
      return std::unexpected(std::format("invalid or duplicate room ID or unknown frame for '{}'", node.id));
    }
    if (!IsSectionPreset(node.section)) {
      return std::unexpected(std::format("unknown section preset for room '{}'", node.id));
    }
    if (auto checked = CheckProperties(schema->node, node.properties); !checked) {
      return std::unexpected(std::format("room '{}': {}", node.id, checked.error()));
    }
    if (auto valid = ValidateRoomFeatures(node, HeightOf(node, *schema)); !valid) {
      return std::unexpected(valid.error());
    }
  }
  std::set<std::string_view> edges;
  for (const Edge& edge : graph.edges) {
    if (edge.id.empty() || !edges.insert(edge.id).second || edge.from == edge.to || !nodes.contains(edge.from) ||
        !nodes.contains(edge.to)) {
      return std::unexpected(std::format("invalid or duplicate passage ID or invalid endpoints for '{}'", edge.id));
    }
    if (auto checked = CheckProperties(schema->edge, edge.properties); !checked) {
      return std::unexpected(std::format("passage '{}': {}", edge.id, checked.error()));
    }
  }
  std::set<std::string> display_ids;
  for (const auto& node : graph.nodes) {
    display_ids.insert(node.id);
  }
  for (const auto& node : graph.display_nodes) {
    display_ids.insert(node.id);
  }
  std::set<std::string> route_ids;
  for (const auto& route : graph.routes) {
    if (!CheckRoute(route, route_ids)) {
      return std::unexpected(std::format("invalid route '{}'", route.id));
    }
    for (const auto& node : route.nodes) {
      if (!CheckRouteNode(node, display_ids)) {
        return std::unexpected(std::format("invalid route node '{}'", node.id));
      }
    }
  }
  for (const auto& route : graph.routes) {
    std::set<std::pair<std::string, std::string>> links;
    for (const auto& link : route.links) {
      if (!CheckRouteLink(link, route, nodes, links)) {
        return std::unexpected(std::format("invalid link in route '{}'", route.id));
      }
    }
  }
  return {};
}

}  // namespace

std::expected<Graph, std::string> ParseGraph(std::string_view json) {
  const auto parsed = rfl::json::read<GraphJson>(std::string(json));
  if (!parsed) {
    return std::unexpected(std::format("graph: {}", parsed.error().what()));
  }
  if (parsed->version != kGraphVersion) {
    return std::unexpected(std::format("graph version {}, expected {}", parsed->version, kGraphVersion));
  }
  Graph graph;
  graph.routes = parsed->routes.value_or(std::vector<Route> {});
  graph.display_nodes = parsed->display_nodes.value_or(std::vector<DisplayNode> {});
  graph.display_edges = parsed->display_edges.value_or(std::vector<DisplayEdge> {});
  graph.frames = parsed->frames.value_or(std::vector<GraphFrame> {});
  std::ranges::transform(parsed->nodes, std::back_inserter(graph.nodes), NodeOf);
  std::ranges::transform(parsed->edges, std::back_inserter(graph.edges), [](const EdgeJson& edge) {
    return Edge {.id = edge.id,
                 .from = edge.from,
                 .to = edge.to,
                 .properties = edge.properties.value_or(PropertyMap {})};
  });
  if (auto checked = Validate(graph); !checked) {
    return std::unexpected(checked.error());
  }
  return graph;
}

std::string WriteGraph(const Graph& graph) {
  GraphJson json {.version = kGraphVersion};
  if (!graph.routes.empty()) {
    json.routes = graph.routes;
  }
  if (!graph.display_nodes.empty()) {
    json.display_nodes = graph.display_nodes;
  }
  if (!graph.display_edges.empty()) {
    json.display_edges = graph.display_edges;
  }
  if (!graph.frames.empty()) {
    json.frames = graph.frames;
  }
  std::ranges::transform(graph.nodes, std::back_inserter(json.nodes), JsonOf);
  std::ranges::transform(graph.edges, std::back_inserter(json.edges), [](const Edge& edge) {
    return EdgeJson {.id = edge.id, .from = edge.from, .to = edge.to, .properties = edge.properties};
  });
  return rfl::json::write(json, rfl::json::pretty);
}

}  // namespace z13::editor::graph
