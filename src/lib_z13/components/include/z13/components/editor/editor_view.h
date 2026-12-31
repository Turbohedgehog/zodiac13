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

#include <Eigen/Dense>

namespace z13::editor {

inline constexpr std::string_view kEditorTagName = "editor";
inline constexpr std::string_view kEditorPanelId = "station_editor";
inline constexpr std::string_view kProfilePanelId = "station_profile";

enum class EditorPropertyKind : std::uint8_t { kInt, kBool, kEnum };

// One property of a room or an edge, as the schema describes it with the value now (a value as a command takes it).
struct EditorPropertyView {
  std::string name;
  std::string title;
  std::string unit;
  EditorPropertyKind kind {};
  int min {};
  int max {};
  std::vector<std::string> values;
  std::string value;
};

enum class EditorTarget : std::uint8_t { kRoom, kEdge };

// The room or edge the player picked, by the aim or in the window's list.
struct EditorSelection {
  EditorTarget target {};
  std::string id;

  bool operator==(const EditorSelection&) const = default;
};

// A room's box in cells, the wall ring included.
struct EditorBox {
  Eigen::Vector3i origin = Eigen::Vector3i::Zero();
  Eigen::Vector2i size = Eigen::Vector2i::Zero();
};

struct EditorItemView {
  std::string id;
  std::string label;
  std::string detail;
  // Rooms only.
  std::optional<EditorBox> box;
  std::vector<EditorPropertyView> properties;
  // Gravity is shared by all rooms on the same frame, in m/s².
  std::optional<std::array<double, 3>> gravity;
  std::string frame;
  std::string section;
  bool can_edit_profile {};
};

// What the editor's window shows of the graph being edited, filled by the plugin while `open`. Client only, never state.
struct EditorView {
  using Singleton = void;

  bool open {};
  bool loaded {};
  bool camera_on {};
  // Kept while the window is closed too: the overlay highlights it.
  std::optional<EditorSelection> selected;
  std::vector<EditorItemView> rooms;
  std::vector<EditorItemView> edges;
  std::vector<std::string> problems;
};

}  // namespace z13::editor
