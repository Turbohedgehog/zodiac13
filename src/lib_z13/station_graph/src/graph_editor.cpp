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

#include "station_graph/graph_editor.h"

#include "station_graph/graph_json.h"
#include "station_graph/graph_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include <z13/components/station/block_spec.h>
#include <format>
#include <utility>

namespace z13::editor::graph {

namespace {

z13::Status CheckBox(const RoomBox& box) {
  if (box.size.x() < kMinRoomCells || box.size.y() < kMinRoomCells) {
    return std::unexpected(std::format("a room is at least {} cells across, not {}x{}", kMinRoomCells, box.size.x(),
                                       box.size.y()));
  }
  return {};
}

template <typename Item>
z13::Status SetProperty(Item& item, const PropertySpecs& specs, std::string_view name, PropertyValue value) {
  PropertyMap changed = item.properties;
  changed.insert_or_assign(std::string(name), std::move(value));
  if (const z13::Status valid = CheckProperties(specs, changed); !valid) {
    return valid;
  }
  item.properties = std::move(changed);
  return {};
}

}  // namespace

GraphEditor::GraphEditor(Graph graph, PropertySchema schema) : graph_(std::move(graph)), schema_(std::move(schema)) {}

z13::Status GraphEditor::Edit(const std::function<z13::Status(Graph&)>& change) {
  Graph changed = graph_;
  if (const z13::Status done = change(changed); !done) {
    return done;
  }
  if (undo_.size() == kMaxHistory) {
    undo_.erase(undo_.begin());
  }
  undo_.push_back(std::exchange(graph_, std::move(changed)));
  redo_.clear();
  return {};
}

z13::Status GraphEditor::AddRoom(Node room) {
  return Edit([this, &room](Graph& graph) -> z13::Status {
    if (room.id.empty()) {
      return std::unexpected("a room needs an id");
    }
    if (FindNode(graph, room.id)) {
      return std::unexpected(std::format("a room '{}' exists already", room.id));
    }
    if (std::ranges::any_of(graph.display_nodes, [&room](const DisplayNode& node) { return node.id == room.id; })) {
      return std::unexpected(std::format("a display node '{}' exists already", room.id));
    }
    for (const auto& route : graph.routes) {
      if (std::ranges::any_of(route.nodes, [&room](const RouteNode& node) { return node.id == room.id; })) {
        return std::unexpected(std::format("a route node '{}' exists already", room.id));
      }
    }
    if (graph.frames.size() == 1 && room.frame == kDefaultFrameId) {
      room.frame = graph.frames.front().id;
    }
    if (!graph.frames.empty() && std::ranges::none_of(graph.frames, [&room](const GraphFrame& frame) {
          return frame.id == room.frame;
        })) {
      return std::unexpected(std::format("unknown frame '{}'", room.frame));
    }
    if (const z13::Status box = CheckBox(room.box); !box) {
      return box;
    }
    if (const z13::Status valid = CheckProperties(schema_.node, room.properties); !valid) {
      return std::unexpected(std::format("room '{}': {}", room.id, valid.error()));
    }
    if (room.name.empty()) {
      room.name = room.id;
    }
    graph.nodes.push_back(std::move(room));
    return {};
  });
}

z13::Status GraphEditor::RemoveNode(std::string_view id) {
  return Edit([id](Graph& graph) -> z13::Status {
    const auto index = FindNode(graph, id);
    if (!index) {
      return std::unexpected(std::format("no room '{}'", id));
    }
    graph.nodes.erase(graph.nodes.begin() + static_cast<std::ptrdiff_t>(*index));
    std::erase_if(graph.edges, [id](const Edge& edge) { return edge.from == id || edge.to == id; });
    std::erase_if(graph.display_edges, [id](const DisplayEdge& edge) { return edge.from == id || edge.to == id; });
    for (auto& route : graph.routes) {
      std::erase_if(route.links, [id](const RouteLink& link) { return link.from == id || link.to == id; });
    }
    return {};
  });
}

z13::Status GraphEditor::SetNodeSection(std::string_view id, std::string_view section) {
  return Edit([id, section](Graph& graph) -> z13::Status {
    if (!IsSectionPreset(section)) {
      return std::unexpected("unknown section preset");
    }
    const auto node = FindNode(graph, id);
    if (!node) {
      return std::unexpected(std::format("no room '{}'", id));
    }
    graph.nodes[*node].section = section;
    return {};
  });
}

z13::Status GraphEditor::SetFrameGravity(std::string_view node_id, int axis, double value) {
  return Edit([node_id, axis, value](Graph& graph) -> z13::Status {
    constexpr double kMaxGravity = 100.;
    if (axis < 0 || axis >= 3 || !std::isfinite(value) || std::abs(value) > kMaxGravity) {
      return std::unexpected("gravity needs an axis from 0 to 2 and a value between -100 and 100 m/s²");
    }
    const auto node = FindNode(graph, node_id);
    if (!node) {
      return std::unexpected(std::format("no room '{}'", node_id));
    }
    const std::string frame_id = graph.nodes[*node].frame;
    if (graph.frames.empty()) {
      if (frame_id != kDefaultFrameId) {
        return std::unexpected("unknown implicit frame");
      }
      // Give the implicit grid a gravity volume enclosing every room. Shift its origin and local Z together
      // so the rooms retain their world positions and the volume extends below the lowest floor.
      constexpr double cell = station::kCellSize;
      double xmin = std::numeric_limits<double>::infinity(), ymin = xmin;
      double xmax = -xmin, ymax = -xmin, zmin = xmin, zmax = -xmin;
      for (const Node& room : graph.nodes) {
        xmin = std::min(xmin, double(room.box.origin.x()));
        ymin = std::min(ymin, double(room.box.origin.y()));
        xmax = std::max(xmax, double(room.box.origin.x()) + room.box.size.x());
        ymax = std::max(ymax, double(room.box.origin.y()) + room.box.size.y());
        zmin = std::min(zmin, double(room.box.origin.z()));
        zmax = std::max(zmax, double(room.box.origin.z()) + 256.);
      }
      const double shift = zmin - 1.;
      if (shift < std::numeric_limits<int>::min() || shift > std::numeric_limits<int>::max()) {
        return std::unexpected("room elevation is outside the supported range");
      }
      for (Node& room : graph.nodes) {
        const double z = double(room.box.origin.z()) - shift;
        if (z > std::numeric_limits<int>::max()) {
          return std::unexpected("room elevation is outside the supported range");
        }
        room.box.origin.z() = static_cast<int>(z);
      }
      GraphFrame frame;
      frame.id = frame_id;
      frame.origin[2] = shift * cell;
      frame.height = (zmax - shift) * cell;
      frame.footprint = {{{(xmin - 1) * cell, (ymin - 1) * cell},
                          {(xmax + 1) * cell, (ymin - 1) * cell},
                          {(xmax + 1) * cell, (ymax + 1) * cell},
                          {(xmin - 1) * cell, (ymax + 1) * cell}}};
      graph.frames.push_back(std::move(frame));
    }
    const auto frame = std::ranges::find(graph.frames, frame_id, &GraphFrame::id);
    if (frame == graph.frames.end()) {
      return std::unexpected(std::format("unknown frame '{}'", frame_id));
    }
    frame->gravity[axis] = value;
    return {};
  });
}

z13::Status GraphEditor::SetRoomBox(std::string_view id, const RoomBox& box) {
  return Edit([id, &box](Graph& graph) -> z13::Status {
    const auto index = FindNode(graph, id);
    if (!index) {
      return std::unexpected(std::format("no room '{}'", id));
    }
    if (const z13::Status valid = CheckBox(box); !valid) {
      return valid;
    }
    graph.nodes[*index].box = box;
    return {};
  });
}

z13::Status GraphEditor::SetRoomRouteProfile(std::string_view id, double width, double height,
                                             std::span<const std::array<double, 2>> outline) {
  if (!std::isfinite(width) || width <= 0 || !std::isfinite(height) || height <= 0 ||
      !IsNormalizedRouteProfile(outline)) {
    return std::unexpected("route profile needs positive finite dimensions and a normalized simple outline");
  }
  const auto index = FindNode(graph_, id);
  if (!index) {
    return std::unexpected(std::format("no room '{}'", id));
  }
  const Node& room = graph_.nodes[*index];
  if (!room.features || !room.features->gravity_route || !room.features->gravity_route->profile) {
    return std::unexpected(std::format("room '{}' has no profiled gravity route", id));
  }
  const Route& route = *room.features->gravity_route;
  const std::vector<std::array<double, 2>> profile(outline.begin(), outline.end());
  if (route.profile_width == width && route.profile_height == height && *route.profile == profile) {
    return {};
  }
  return Edit([index = *index, width, height, profile](Graph& graph) -> z13::Status {
    Route& changed_route = *graph.nodes[index].features->gravity_route;
    changed_route.profile_width = width;
    changed_route.profile_height = height;
    changed_route.profile = profile;
    return {};
  });
}

z13::Status GraphEditor::ApplyRoomRouteProfile(std::string_view id, const RouteProfileSection& profile) {
  const auto index = FindNode(graph_, id);
  if (!index) {
    return std::unexpected(std::format("no room '{}'", id));
  }
  const auto& original = graph_.nodes[*index];
  const bool routed = HasProfileRoute(original);
  if (!CanEditRoomProfile(original)) {
    return std::unexpected("the room already has custom geometry");
  }
  if (!routed && !profile.links.empty()) {
    return std::unexpected("a straight room profile applies to the entire room");
  }
  auto room = original;
  auto route = routed ? *room.features->gravity_route : StraightRoomRoute(room, schema_);
  const bool uses_base = route.profile_width == profile.width && route.profile_height == profile.height &&
                         *route.profile == profile.profile;
  if (profile.links.empty()) {
    if (uses_base) {
      return {};
    }
    constexpr double kCellTolerance = 1e-6;
    constexpr int kRoomWallCells = 2;
    const Eigen::Vector2d cells {profile.width / station::kCellSize, profile.height / station::kCellSize};
    const Eigen::Vector2d rounded = cells.array().round();
    const bool size_in_range = (rounded.array() > 0).all() &&
                               rounded.maxCoeff() <= std::numeric_limits<int>::max() - kRoomWallCells;
    const bool whole_cells = cells.allFinite() && (cells - rounded).cwiseAbs().maxCoeff() <= kCellTolerance;
    if (!size_in_range || !whole_cells) {
      return std::unexpected("room profile dimensions must be positive whole cells");
    }
    const auto size = rounded.cast<int>().eval();
    const int width = size.x() + kRoomWallCells;
    const auto width_delta = static_cast<std::int64_t>(width) - room.box.size.y();
    const auto origin_y = static_cast<std::int64_t>(room.box.origin.y()) - width_delta / 2;
    if (!std::in_range<int>(origin_y) || !std::in_range<int>(origin_y + width)) {
      return std::unexpected("the resized room lies outside the grid");
    }
    room.box.origin.y() = static_cast<int>(origin_y);
    room.box.size.y() = width;
    if (auto valid = CheckBox(room.box); !valid) {
      return valid;
    }
    const int old_height = HeightOf(original, schema_);
    if (size.y() != old_height) {
      if (auto changed = SetProperty(room, schema_.node, "height", size.y()); !changed) {
        return changed;
      }
    }
    constexpr double kHalf = 0.5;
    for (auto& node : route.nodes) {
      node.position[1] += static_cast<double>(width_delta) * kHalf * station::kCellSize;
      node.position[2] += (size.y() - old_height) * kHalf * station::kCellSize;
    }
    route.profile_width = profile.width;
    route.profile_height = profile.height;
    route.profile = profile.profile;
    route.profile_sections.reset();
  } else {
    if (profile.links.size() < 2) {
      return std::unexpected("select at least two route links for profile transitions");
    }
    const auto path = SelectRoute(route, profile.links.front().from, profile.links.size(), profile.links);
    if (!path.error.empty() || path.route.links != profile.links) {
      return std::unexpected("a profile section must follow consecutive route links");
    }
    if (!route.profile_sections) {
      route.profile_sections.emplace();
    }
    auto& sections = *route.profile_sections;
    const auto existing = std::ranges::find(sections, profile.links, &RouteProfileSection::links);
    if (existing != sections.end() && uses_base) {
      sections.erase(existing);
    } else if (existing != sections.end()) {
      *existing = profile;
    } else if (!uses_base) {
      sections.push_back(profile);
    }
    if (sections.empty()) {
      route.profile_sections.reset();
    }
  }
  if (routed) {
    room.features->gravity_route = std::move(route);
  } else {
    auto rectangle = room;
    if (rectangle.features) {
      rectangle.features->straight_profile.reset();
    }
    if (route.profile == StraightRoomRoute(rectangle, schema_).profile) {
      if (room.features) {
        room.features->straight_profile.reset();
      }
    } else {
      if (!room.features) {
        room.features.emplace();
      }
      room.features->straight_profile = std::move(route.profile);
    }
  }
  if (room == original) {
    return {};
  }
  return Edit([&](Graph& graph) -> z13::Status {
    graph.nodes[*index] = std::move(room);
    return ValidateGraph(graph, schema_);
  });
}

z13::Status GraphEditor::SetNodeProperty(std::string_view id, std::string_view name, PropertyValue value) {
  return Edit([this, id, name, &value](Graph& graph) -> z13::Status {
    const auto index = FindNode(graph, id);
    if (!index) {
      return std::unexpected(std::format("no room '{}'", id));
    }
    return SetProperty(graph.nodes[*index], schema_.node, name, std::move(value));
  });
}

z13::Status GraphEditor::AddEdge(Edge edge) {
  return Edit([this, &edge](Graph& graph) -> z13::Status {
    if (edge.id.empty()) {
      return std::unexpected("an edge needs an id");
    }
    if (FindEdge(graph, edge.id)) {
      return std::unexpected(std::format("an edge '{}' exists already", edge.id));
    }
    if (edge.from == edge.to) {
      return std::unexpected(std::format("edge '{}' joins a room to itself", edge.id));
    }
    for (const std::string& end : {edge.from, edge.to}) {
      if (!FindNode(graph, end)) {
        return std::unexpected(std::format("edge '{}': no room '{}'", edge.id, end));
      }
    }
    if (const z13::Status valid = CheckProperties(schema_.edge, edge.properties); !valid) {
      return std::unexpected(std::format("edge '{}': {}", edge.id, valid.error()));
    }
    graph.edges.push_back(std::move(edge));
    return {};
  });
}

z13::Status GraphEditor::RemoveEdge(std::string_view id) {
  return Edit([id](Graph& graph) -> z13::Status {
    const auto index = FindEdge(graph, id);
    if (!index) {
      return std::unexpected(std::format("no edge '{}'", id));
    }
    graph.edges.erase(graph.edges.begin() + static_cast<std::ptrdiff_t>(*index));
    return {};
  });
}

z13::Status GraphEditor::SetEdgeProperty(std::string_view id, std::string_view name, PropertyValue value) {
  return Edit([this, id, name, &value](Graph& graph) -> z13::Status {
    const auto index = FindEdge(graph, id);
    if (!index) {
      return std::unexpected(std::format("no edge '{}'", id));
    }
    return SetProperty(graph.edges[*index], schema_.edge, name, std::move(value));
  });
}

z13::Status GraphEditor::Undo() {
  if (undo_.empty()) {
    return std::unexpected("nothing to undo");
  }
  redo_.push_back(std::exchange(graph_, std::move(undo_.back())));
  undo_.pop_back();
  return {};
}

z13::Status GraphEditor::Redo() {
  if (redo_.empty()) {
    return std::unexpected("nothing to redo");
  }
  undo_.push_back(std::exchange(graph_, std::move(redo_.back())));
  redo_.pop_back();
  return {};
}

void GraphEditor::Replace(Graph graph) {
  graph_ = std::move(graph);
  undo_.clear();
  redo_.clear();
}

}  // namespace z13::editor::graph
