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

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Eigen/Core>
#include <flecs.h>
#include <station_graph/graph_editor.h>
#include <station_graph/graph_preview.h>

namespace z13::station_editor {

inline constexpr std::string_view kOriginalProfile = "Original";
inline constexpr std::string_view kRectangleProfile = "Rectangle";
inline constexpr std::string_view kTriangleProfile = "Triangle";
inline constexpr std::string_view kOctagonProfile = "Octagon";
inline constexpr std::string_view kCustomProfile = "Custom";
inline constexpr std::array kProfilePresets {kOriginalProfile, kRectangleProfile, kTriangleProfile, kOctagonProfile,
                                             kCustomProfile};

struct ProfileDraft {
  z13::editor::graph::Node original_room;
  z13::editor::graph::Route original_route;
  std::string start;
  std::string nearest_node;
  Eigen::Vector3f nearest_node_cells {Eigen::Vector3f::Zero()};
  std::optional<Eigen::Vector3d> node_gravity;
  bool gravity_changed {};
  bool shape_changed {};
  int link_count {};
  std::vector<z13::editor::graph::RouteLink> choices;
  std::vector<z13::editor::graph::RouteBranch> branches;
  std::vector<Eigen::Vector3f> selected_route_cells;
  std::vector<z13::editor::graph::RouteLink> selected_links;
  bool complete_route_selected {};
  bool restore_selected_profile {};
  std::vector<z13::editor::graph::ProfileCoordinates> manual_profile;
  std::string preset {kProfilePresets.front()};
  std::string apply_error;
  z13::editor::graph::ProfilePreview preview;
};

// The graph being edited and its history. Empty until `editor_load`; its source is a file, so it is not state.
struct EditorGraph {
  using Singleton = void;

  std::optional<z13::editor::graph::GraphEditor> editor;
  std::uint64_t revision {};
  flecs::entity_t applied_grid {};
  bool live_profile_edits {};
  std::string source_name;
  std::optional<ProfileDraft> profile_draft;
  bool tool_equipped {};
  bool tool_owns_overlay {};
  std::optional<std::string> previous_overlay;
};

}  // namespace z13::station_editor
