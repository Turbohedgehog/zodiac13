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

#include "editor_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <z13/components/editor/editor_view.h>
#include <z13/components/station/block_spec.h>
#include <station_graph/graph.h>

#include "editor_graph.h"
#include "editor_tag.h"

namespace z13::station_editor {

namespace {

using z13::editor::EditorItemView;
using z13::editor::EditorPropertyKind;
using z13::editor::EditorPropertyView;
using z13::editor::EditorTarget;
using z13::gui::PanelAction;
using z13::gui::PanelWidget;
using z13::gui::PanelWidgetKind;

constexpr std::string_view kNodeTarget = "node";
constexpr std::string_view kEdgeTarget = "edge";
constexpr std::string_view kNoGraphText = "No graph loaded: run editor_load <name> in the console.";
constexpr std::string_view kTrue = "true";
constexpr std::string_view kSliceCommand = "editor_slice";
constexpr std::string_view kValueArgument = "value";

PanelAction ActionOf(std::string command, std::map<std::string, z13::gui::PanelArgument> arguments = {}) {
  return {.command = std::move(command),
          .tag = std::string(z13::editor::kEditorTagName),
          .arguments = std::move(arguments)};
}

PanelWidget Button(std::string label, std::string command, bool same_line) {
  return {.kind = PanelWidgetKind::kButton,
          .id = command,
          .label = std::move(label),
          .same_line = same_line,
          .action = ActionOf(std::move(command))};
}

PanelWidget SliceButton(std::string label, std::int64_t step, bool same_line) {
  PanelWidget button = Button(std::move(label), std::string(kSliceCommand), same_line);
  button.id += step < 0 ? "_down" : "_up";
  button.action.arguments["step"] = step;
  return button;
}

void AddSteppedNumber(z13::gui::Panel& panel, std::string id, std::string label, int value, PanelAction action) {
  const std::string value_argument = action.value_argument;
  panel.widgets.push_back({.kind = PanelWidgetKind::kNumber,
                           .id = id,
                           .label = label,
                           .value = value,
                           .min = 1,
                           .max = std::numeric_limits<int>::max(),
                           .action = action});
  for (const int step : {-1, 1}) {
    const int next = step < 0 ? (value <= 1 ? 1 : value - 1)
                              : value == std::numeric_limits<int>::max() ? value : value + 1;
    PanelAction step_action = action;
    step_action.arguments[value_argument] = std::int64_t {next};
    step_action.value_argument.clear();
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton,
                             .id = std::format("{}_{}", id, step),
                             .label = std::format("{} {}", label, step < 0 ? "−" : "+"),
                             .same_line = step > 0,
                             .action = std::move(step_action)});
  }
}

std::string_view TargetName(EditorTarget target) {
  return target == EditorTarget::kEdge ? kEdgeTarget : kNodeTarget;
}

void AddList(z13::gui::Panel& panel, const z13::editor::EditorView& view, const std::vector<EditorItemView>& items,
             EditorTarget target) {
  for (const EditorItemView& item : items) {
    const std::string target_name(TargetName(target));
    panel.widgets.push_back({.kind = PanelWidgetKind::kChoice,
                             .id = std::format("{}_{}", target_name, item.id),
                             .label = item.label,
                             .chosen = view.selected == z13::editor::EditorSelection {.target = target, .id = item.id},
                             .action = ActionOf("editor_select", {{"target", target_name}, {"id", item.id}})});
  }
}

void AddBox(z13::gui::Panel& panel, const EditorItemView& item) {
  struct Field {
    std::string_view argument;
    std::string_view label;
    int value;
  };
  const z13::editor::EditorBox& box = *item.box;
  const std::array fields {Field {"x", "X", box.origin.x()}, Field {"y", "Y", box.origin.y()},
                           Field {"z", "Z", box.origin.z()}, Field {"w", "Width", box.size.x()},
                           Field {"d", "Depth", box.size.y()}};
  for (const Field& field : fields) {
    PanelAction action = ActionOf("editor_set_room", {{"id", item.id}});
    for (const Field& other : fields) {
      action.arguments[std::string(other.argument)] = std::int64_t {other.value};
    }
    action.value_argument = std::string(field.argument);
    panel.widgets.push_back({.kind = PanelWidgetKind::kNumber,
                             .id = std::format("{}_box_{}", item.id, field.argument),
                             .label = std::string(field.label),
                             .value = field.value,
                             .action = std::move(action)});
  }
}

void AddProperty(z13::gui::Panel& panel, const EditorItemView& item, EditorTarget target,
                 const EditorPropertyView& property) {
  const std::string caption = property.unit.empty() ? property.title : std::format("{}, {}", property.title, property.unit);
  PanelAction action = ActionOf("editor_set_property", {{"target", std::string(TargetName(target))},
                                                        {"id", item.id},
                                                        {"name", property.name}});
  action.value_argument = std::string(kValueArgument);
  action.value_as_text = true;
  PanelWidget widget {.id = std::format("{}_{}_{}", TargetName(target), item.id, property.name),
                      .label = caption,
                      .action = std::move(action)};
  switch (property.kind) {
    case EditorPropertyKind::kInt:
      widget.kind = PanelWidgetKind::kNumber;
      widget.value = std::stoi(property.value);
      widget.min = property.min;
      widget.max = property.max;
      break;
    case EditorPropertyKind::kBool:
      widget.kind = PanelWidgetKind::kToggle;
      widget.chosen = property.value == kTrue;
      break;
    case EditorPropertyKind::kEnum:
      widget.kind = PanelWidgetKind::kPicker;
      widget.options = property.values;
      widget.current = property.value;
      break;
  }
  panel.widgets.push_back(std::move(widget));
}

void AddSelected(z13::gui::Panel& panel, const z13::editor::EditorView& view) {
  if (!view.selected) {
    return;
  }
  const EditorTarget target = view.selected->target;
  const auto& items = target == EditorTarget::kEdge ? view.edges : view.rooms;
  const auto item = std::ranges::find(items, view.selected->id, &EditorItemView::id);
  if (item == items.end()) {
    return;
  }
  panel.widgets.push_back({.kind = PanelWidgetKind::kHeading, .id = "selected", .label = item->label});
  if (!item->detail.empty()) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "detail", .label = item->detail});
  }
  if (item->box) {
    AddBox(panel, *item);
  }
  if (item->can_edit_profile) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "profile",
                             .label = "Cross-section", .action = ActionOf("editor_profile", {{"id", item->id}})});
  } else if (!item->section.empty()) {
    PanelAction action = ActionOf("editor_set_section", {{"id", item->id}});
    action.value_argument = "section";
    PanelWidget widget {.kind = PanelWidgetKind::kPicker, .id = "section",
                        .label = "Draft cross-section (geometry planned)", .current = item->section,
                        .action = std::move(action)};
    for (const auto preset : z13::editor::graph::kSectionPresets) {
      widget.options.emplace_back(preset);
    }
    panel.widgets.push_back(std::move(widget));
  }
  if (item->gravity) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kHeading, .id = "frame_gravity",
                             .label = std::format("Frame gravity ({})", item->frame)});
    for (int axis = 0; axis < 3; ++axis) {
      PanelAction action = ActionOf("editor_set_gravity", {{"id", item->id}, {"axis", std::int64_t{axis}}});
      action.value_argument = "value";
      panel.widgets.push_back({.kind = PanelWidgetKind::kDecimal,
                               .id = std::format("gravity_{}", axis),
                               .label = std::format("{} (m/s²)", "XYZ"[axis]),
                               .decimal_value = (*item->gravity)[axis],
                               .action = std::move(action)});
    }
  }
  for (const EditorPropertyView& property : item->properties) {
    AddProperty(panel, *item, target, property);
  }
}

}  // namespace

z13::gui::Panel BuildEditorPanel(const z13::editor::EditorView& view, bool graph_shown) {
  z13::gui::Panel panel {.id = std::string(kEditorPanelId),
                         .title = "Station editor",
                         .open = view.open,
                         .on_close = ActionOf("editor_window")};
  panel.widgets.push_back(Button("Return to game", "editor_return", false));
  if (!view.loaded) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "no_graph", .label = std::string(kNoGraphText)});
    return panel;
  }
  panel.widgets.push_back(Button(graph_shown ? "Hide station graph" : "Show station graph",
                                 std::string(kEditorGraphOverlayCommand), false));
  panel.widgets.push_back(Button("Undo", "editor_undo", false));
  panel.widgets.push_back(Button("Redo", "editor_redo", true));
  panel.widgets.push_back(Button("Pick aimed", "editor_pick", true));
  panel.widgets.push_back(Button(view.camera_on ? "Camera: on" : "Camera: off", "editor_camera", true));
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "camera_hint",
                           .label = "Orbit with middle drag, pan with right drag, zoom with the wheel."});
  panel.widgets.push_back(SliceButton("Deck down", -1, false));
  panel.widgets.push_back(SliceButton("Deck up", 1, true));
  panel.widgets.push_back(Button("Apply graph to current scene", std::string(kEditorApplyCommand), true));
  for (const std::string& problem : view.problems) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kProblem, .id = problem, .label = problem});
  }
  if (view.selected && view.selected->target == EditorTarget::kRoom) {
    const auto selected = std::ranges::find(view.rooms, view.selected->id, &EditorItemView::id);
    if (selected != view.rooms.end() && !selected->can_edit_profile) {
      panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "selected_room_no_profile",
                               .label = std::format("Selected: {}. This room uses custom geometry.", selected->label)});
    }
  }
  if (std::ranges::any_of(view.rooms, &EditorItemView::can_edit_profile)) {
    PanelWidget corridor {.kind = PanelWidgetKind::kPicker, .id = "open_profile",
                          .label = "Room profile", .current = "Choose room",
                          .action = ActionOf("editor_profile")};
    corridor.action.value_argument = "id";
    for (const auto& room : view.rooms) {
      if (room.can_edit_profile) {
        corridor.options.push_back(room.label);
        corridor.option_values.push_back(room.id);
      }
    }
    panel.widgets.push_back(std::move(corridor));
  } else {
    panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "no_route_profiles",
                             .label = "This scene has no editable room profiles."});
  }
  panel.tabs.push_back({.label = "Overview", .widgets = std::exchange(panel.widgets, {})});
  if (view.selected && view.selected->target == EditorTarget::kRoom) {
    AddSelected(panel, view);
  }
  AddList(panel, view, view.rooms, EditorTarget::kRoom);
  panel.tabs.push_back({.label = "Rooms", .widgets = std::exchange(panel.widgets, {})});
  if (view.selected && view.selected->target == EditorTarget::kEdge) {
    AddSelected(panel, view);
  }
  AddList(panel, view, view.edges, EditorTarget::kEdge);
  panel.tabs.push_back({.label = "Edges", .widgets = std::exchange(panel.widgets, {})});
  return panel;
}

z13::gui::Panel BuildProfilePanel(const ProfileDraft& draft, bool camera_on) {
  const auto& route = draft.preview.route;
  auto close = ActionOf("editor_profile", {{"id", std::string {}}});
  z13::gui::Panel panel {.id = std::string(kProfilePanelId), .title = "Corridor cross-section", .open = true,
                         .on_close = close, .center_on_open = true};
  const auto& room = draft.original_room;
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "room",
                           .label = room.name.empty() ? room.id : room.name});
  panel.widgets.push_back(Button(camera_on ? "Player view" : "External view", "editor_camera", false));
  auto header = std::exchange(panel.widgets, {});
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "nearest_node",
                           .label = std::format("Nearest node: {}", draft.nearest_node)});

  PanelWidget preset {.kind = PanelWidgetKind::kPicker,
                      .id = "profile_preset",
                      .label = "Shape",
                      .current = draft.preset.empty() ? "Choose shape" : draft.preset};
  preset.action = ActionOf("editor_profile_preset");
  preset.action.value_argument = "preset";
  for (const std::string_view name : kProfilePresets) {
    preset.options.emplace_back(name);
  }
  panel.widgets.push_back(std::move(preset));

  z13::gui::PanelWidget canvas {.kind = PanelWidgetKind::kPolygon, .id = "cross_section"};
  canvas.polygon_editable = true;
  canvas.polygon_scale = Eigen::Vector2f(static_cast<float>(route.profile_width),
                                         static_cast<float>(route.profile_height));
  canvas.action = ActionOf("editor_profile_vertex");
  const auto& displayed_profile = draft.preset == kCustomProfile && draft.manual_profile.size() < 3
                                      ? draft.manual_profile
                                      : *route.profile;
  if (draft.preset == kCustomProfile && draft.manual_profile.size() >= 3) {
    Eigen::Vector2f minimum(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity());
    Eigen::Vector2f maximum = -minimum;
    for (const auto& point : draft.manual_profile) {
      const Eigen::Vector2f value(static_cast<float>(point[0]), static_cast<float>(point[1]));
      minimum = minimum.cwiseMin(value);
      maximum = maximum.cwiseMax(value);
    }
    const Eigen::Vector2f extent = maximum - minimum;
    if (extent.x() > 0.f && extent.y() > 0.f) {
      canvas.polygon_input_offset = minimum;
      canvas.polygon_input_extent = extent;
    }
  }
  for (const auto& point : displayed_profile) {
    canvas.polygon.emplace_back(static_cast<float>(point[0] * route.profile_width),
                                static_cast<float>(point[1] * route.profile_height));
  }
  panel.widgets.push_back(std::move(canvas));
  if (!draft.preview.faces) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kProblem, .id = "problem",
                             .label = draft.preview.faces.error(), .copyable_problem = true});
  } else if (!draft.preview.fit_error.empty()) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kProblem, .id = "fit_problem",
                             .label = draft.preview.fit_error, .copyable_problem = true});
  } else if (!draft.apply_error.empty()) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kProblem, .id = "apply_problem", .label = draft.apply_error, .copyable_problem = true});
  }
  if (draft.preview.faces && draft.preview.fit_error.empty()) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "apply_profile", .label = "Apply to graph",
                             .action = ActionOf("editor_profile_apply")});
    if (!draft.original_room.features || !draft.original_room.features->gravity_route) {
      panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "straight_profile_scope",
                               .label = "Build the saved graph to update the room in the world."});
    }
  }
  const std::array sizes {route.profile_width, route.profile_height};
  for (std::size_t axis = 0; axis < sizes.size(); ++axis) {
    const double meters = sizes[axis];
    const auto cells = static_cast<int>(std::lround(meters / z13::station::kCellSize));
    const auto axis_value = static_cast<std::int64_t>(axis);
    const std::string name = axis == 0 ? "Width" : "Height";
    auto input = ActionOf("editor_profile_size", {{"axis", axis_value}});
    input.value_argument = "cells";
    AddSteppedNumber(panel, name, std::format("{} (cells)", name), cells, std::move(input));
  }
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "profile_edit_hint",
                           .label = "Click to add a vertex; drag a numbered vertex to move it."});
  panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "profile_clear",
                           .label = "Clear contour", .action = ActionOf("editor_profile_clear")});
  for (std::size_t i = 0; i < displayed_profile.size(); ++i) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton,
                             .id = std::format("profile_delete_{}", i),
                             .label = std::format("Delete vertex {}", i),
                             .action = ActionOf("editor_profile_delete_vertex",
                                                {{"index", static_cast<std::int64_t>(i)}})});
  }

  panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "close", .label = "Close preview",
                           .action = std::move(close)});
  panel.tabs.push_back({.label = "Profile", .widgets = std::exchange(panel.widgets, {})});
  PanelWidget start {.kind = PanelWidgetKind::kPicker,
                     .id = "profile_start",
                     .label = "Start node",
                     .current = draft.start.empty() ? "Choose start node" : draft.start};
  start.action = ActionOf("editor_profile_start");
  start.action.value_argument = "id";
  for (const auto& node : route.nodes) {
    start.options.push_back(node.id);
  }
  panel.widgets.push_back(std::move(start));

  for (const auto& branch : draft.branches) {
    const auto selected = std::ranges::find(draft.choices, branch.from, &z13::editor::graph::RouteLink::from);
    const std::string current = selected == draft.choices.end() ? "Choose continuation" : selected->to;
    PanelWidget continuation {.kind = PanelWidgetKind::kPicker,
                              .id = std::format("profile_branch_{}", branch.from),
                              .label = std::format("Continue from {}", branch.from),
                              .current = current};
    continuation.action = ActionOf("editor_profile_branch", {{"from", branch.from}});
    continuation.action.value_argument = "to";
    continuation.options = branch.destinations;
    panel.widgets.push_back(std::move(continuation));
  }

  PanelAction link_count = ActionOf("editor_profile_links");
  link_count.value_argument = "count";
  AddSteppedNumber(panel, "profile_link_count", "Links", draft.link_count, std::move(link_count));

  panel.tabs.push_back({.label = "Route", .widgets = std::exchange(panel.widgets, {})});
  panel.widgets = std::move(header);
  return panel;
}

}  // namespace z13::station_editor
