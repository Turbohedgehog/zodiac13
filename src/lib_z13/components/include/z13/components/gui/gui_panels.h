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

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <Eigen/Core>

namespace flecs {
struct world;
}

namespace z13::gui {

using PanelArgument = std::variant<std::string, std::int64_t, double>;
inline constexpr std::int64_t kProfileCanvasCoordinateScale = 1000000;

struct PolygonVertexMove {
  std::int64_t vertex {};
  Eigen::Vector2<std::int64_t> position = Eigen::Vector2<std::int64_t>::Zero();
};

struct PolygonVertexInsert {
  std::optional<std::int64_t> after_edge;
  Eigen::Vector2<std::int64_t> position = Eigen::Vector2<std::int64_t>::Zero();
};

using PolygonCanvasEdit = std::variant<PolygonVertexMove, PolygonVertexInsert>;
using PolygonCanvasHandler = std::function<void(flecs::world, const PolygonCanvasEdit&)>;
using PanelActionHandler = std::function<void(flecs::world, const std::optional<PanelArgument>&)>;

struct PanelAction {
  PanelActionHandler handler;
  std::optional<PanelArgument> value;

  bool IsBound() const { return static_cast<bool>(handler); }
};

enum class PanelWidgetKind : std::uint8_t {
  kHeading,
  kText,
  kProblem,
  kButton,
  kChoice,
  kNumber,
  kDecimal,
  kToggle,
  kPicker,
  kPolygon,
};

struct PanelWidget {
  PanelWidgetKind kind {};
  // Unique in its panel.
  std::string id;
  // The text of a heading, text or problem; the caption of the rest.
  std::string label;
  // Next to the widget before it, not below.
  bool same_line {};
  bool copyable_problem {};
  // A choice (a list row) is lit while chosen; a toggle is on.
  bool chosen {};
  int value {};
  int min {};
  int max {};
  double decimal_value {};
  std::vector<std::string> options;
  std::vector<std::string> option_values;
  // What a picker shows now.
  std::string current;
  PanelAction action;
  // Outline in meters, scaled to fit the panel canvas.
  std::vector<Eigen::Vector2f> polygon;
  Eigen::Vector2f polygon_scale {Eigen::Vector2f::Ones()};
  Eigen::Vector2f polygon_input_offset {Eigen::Vector2f::Constant(-0.5f)};
  Eigen::Vector2f polygon_input_extent {Eigen::Vector2f::Ones()};
  PolygonCanvasHandler polygon_handler;
};

struct PanelTab {
  std::string id;
  std::string label;
  std::vector<PanelWidget> widgets;
};

// A window the modules describe and the renderer draws, knowing nothing of what it is for: the panel's owner rebuilds
// it while `open` and answers `on_close` and its widgets' actions.
struct Panel {
  std::string id;
  std::string title;
  bool open {};
  std::vector<PanelWidget> widgets;
  PanelAction on_close;
  std::vector<PanelTab> tabs;
  bool center_on_open {};
  PanelAction on_escape;
};

// Every panel, by id. Client only, never state.
struct GuiPanels {
  using Singleton = void;
  std::vector<Panel> panels;
};

}  // namespace z13::gui
