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
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <lib_core/commands/command_registry.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/utils/log.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/station/block_spec.h>
#include <station_graph/graph.h>

#include "editor_commands.h"
#include "editor_graph.h"
#include "editor_panel_commands.h"

namespace z13::station_editor {

namespace {

using z13::editor::EditorItemView;
using z13::editor::EditorPropertyKind;
using z13::editor::EditorPropertyView;
using z13::editor::EditorTarget;
using z13::gui::PanelAction;
using z13::gui::PanelArgument;
using z13::gui::PanelWidget;
using z13::gui::PanelWidgetKind;

constexpr std::string_view kNodeTarget = "node";
constexpr std::string_view kEdgeTarget = "edge";
constexpr std::string_view kNoGraphText = "No graph loaded: run editor_load <name> in the console.";
constexpr std::string_view kTrue = "true";

constexpr std::string_view kStationEditorTitle = "Station editor";
constexpr std::string_view kProfileEditorTitle = "Corridor cross-section";
constexpr std::string_view kWidthLabel = "Width";
constexpr std::string_view kHeightLabel = "Height";
constexpr std::string_view kOverviewLabel = "Overview";
constexpr std::string_view kRoomsLabel = "Rooms";
constexpr std::string_view kEdgesLabel = "Edges";
constexpr std::string_view kProfileLabel = "Profile";
constexpr std::string_view kRouteLabel = "Route";
constexpr std::string_view kCrossSectionLabel = "Cross-section";
constexpr std::string_view kDraftSectionLabel = "Draft cross-section (geometry planned)";
constexpr std::string_view kReturnToGameLabel = "Return to game";
constexpr std::string_view kHideGraphLabel = "Hide station graph";
constexpr std::string_view kShowGraphLabel = "Show station graph";
constexpr std::string_view kUndoLabel = "Undo";
constexpr std::string_view kRedoLabel = "Redo";
constexpr std::string_view kPickAimedLabel = "Pick aimed";
constexpr std::string_view kCameraOnLabel = "Camera: on";
constexpr std::string_view kCameraOffLabel = "Camera: off";
constexpr std::string_view kCameraHint = "Orbit with middle drag, pan with right drag, zoom with the wheel.";
constexpr std::string_view kDeckDownLabel = "Deck down";
constexpr std::string_view kDeckUpLabel = "Deck up";
constexpr std::string_view kApplyGraphLabel = "Apply graph to current scene";
constexpr std::string_view kRoomProfileLabel = "Room profile";
constexpr std::string_view kChooseRoomLabel = "Choose room";
constexpr std::string_view kNoEditableProfilesText = "This scene has no editable room profiles.";
constexpr std::string_view kPlayerViewLabel = "Player view";
constexpr std::string_view kExternalViewLabel = "External view";
constexpr std::string_view kNodeGravityLabel = "Node gravity (world axes)";
constexpr std::string_view kShapeLabel = "Shape";
constexpr std::string_view kChooseShapeLabel = "Choose shape";
constexpr std::string_view kApplyProfileLabel = "Apply profile";
constexpr std::string_view kProfileEditHint = "Click to add a vertex; drag a numbered vertex to move it.";
constexpr std::string_view kClearContourLabel = "Clear contour";
constexpr std::string_view kClosePreviewLabel = "Close preview";
constexpr std::string_view kStartNodeLabel = "Start node";
constexpr std::string_view kChooseStartNodeLabel = "Choose start node";
constexpr std::string_view kChooseContinuationLabel = "Choose continuation";
constexpr std::string_view kLinksLabel = "Links";
constexpr std::string_view kGravityAxisFormat = "{} (m/s²)";
constexpr std::string_view kFrameGravityFormat = "Frame gravity ({})";
constexpr std::string_view kCustomGeometryFormat = "Selected: {}. This room uses custom geometry.";
constexpr std::string_view kNearestNodeFormat = "Nearest node: {}";
constexpr std::string_view kSizeCellsFormat = "{} (cells)";
constexpr std::string_view kDeleteVertexFormat = "Delete vertex {}";
constexpr std::string_view kContinueFromFormat = "Continue from {}";
constexpr std::string_view kGravityAxes = "XYZ";

template <typename Value, typename Source>
std::optional<Value> ConvertPanelValue(const Source& source) {
  if constexpr (std::is_same_v<Value, Source>) {
    return source;
  } else if constexpr (std::is_same_v<Value, int> && std::is_same_v<Source, std::int64_t>) {
    if (std::in_range<int>(source)) {
      return static_cast<int>(source);
    }
  } else if constexpr (std::is_same_v<Value, std::string> && std::is_arithmetic_v<Source>) {
    return std::format("{}", source);
  }
  return std::nullopt;
}

template <typename Value>
std::optional<Value> PanelValueOf(const PanelArgument& argument) {
  return std::visit([](const auto& source) { return ConvertPanelValue<Value>(source); }, argument);
}

template <z13::CommandComponentType Command>
void SubmitPanelCommand(flecs::world world, Command command) {
  const z13::ImmediateScope immediate(world);
  const auto reply = [](z13::CommandResult result) {
    if (!result) {
      log_error("{}", result.error());
    }
  };
  const z13::Status submitted = z13::SubmitCommand(world, command, reply);
  if (!submitted) {
    log_error("{}", submitted.error());
  }
}

template <z13::CommandComponentType Command>
PanelAction ActionOf(Command command) {
  return {.handler = [command = std::move(command)](flecs::world world, const std::optional<PanelArgument>&) {
    SubmitPanelCommand(world, command);
  }};
}

template <z13::CommandComponentType Command, typename Value>
PanelAction ActionOf(Command command, Value Command::* member) {
  static_assert(std::is_same_v<Value, int> || std::is_same_v<Value, std::int64_t> ||
                std::is_same_v<Value, double> || std::is_same_v<Value, std::string>);
  return {.handler = [command = std::move(command), member](flecs::world world,
                                                            const std::optional<PanelArgument>& value) {
    if (!value) {
      log_error("typed panel action did not receive its value");
      return;
    }
    const auto converted = PanelValueOf<Value>(*value);
    if (!converted) {
      log_error("typed panel action received an incompatible value");
      return;
    }
    Command request = command;
    request.*member = *converted;
    SubmitPanelCommand(world, std::move(request));
  }};
}

PanelWidget Button(std::string_view label, std::string id, PanelAction action, bool same_line) {
  return {.kind = PanelWidgetKind::kButton,
          .id = std::move(id),
          .label = std::string(label),
          .same_line = same_line,
          .action = std::move(action)};
}

PanelWidget SliceButton(std::string_view label, std::int64_t step, bool same_line) {
  PanelWidget button = Button(label, "editor_slice", ActionOf(EditorSliceCommand {.step = static_cast<int>(step)}),
                              same_line);
  button.id += step < 0 ? "_down" : "_up";
  return button;
}

void AddSteppedNumber(z13::gui::Panel& panel, std::string id, std::string label, int value, PanelAction action) {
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
    step_action.value = PanelArgument {std::int64_t {next}};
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
                             .action = ActionOf(EditorSelectCommand {.target = target_name, .id = item.id})});
  }
}

void AddBox(z13::gui::Panel& panel, const EditorItemView& item) {
  struct Field {
    std::string_view id;
    std::string_view label;
    int value;
    int EditorSetRoomCommand::* member;
  };
  const z13::editor::EditorBox& box = *item.box;
  const std::array fields {Field {"x", "X", box.origin.x(), &EditorSetRoomCommand::x},
                           Field {"y", "Y", box.origin.y(), &EditorSetRoomCommand::y},
                           Field {"z", "Z", box.origin.z(), &EditorSetRoomCommand::z},
                           Field {"w", kWidthLabel, box.size.x(), &EditorSetRoomCommand::w},
                           Field {"d", "Depth", box.size.y(), &EditorSetRoomCommand::d}};
  for (const Field& field : fields) {
    const EditorSetRoomCommand request {.id = item.id,
                                        .x = box.origin.x(),
                                        .y = box.origin.y(),
                                        .z = box.origin.z(),
                                        .w = box.size.x(),
                                        .d = box.size.y()};
    PanelAction action = ActionOf(request, field.member);
    panel.widgets.push_back({.kind = PanelWidgetKind::kNumber,
                             .id = std::format("{}_box_{}", item.id, field.id),
                             .label = std::string(field.label),
                             .value = field.value,
                             .action = std::move(action)});
  }
}

void AddProperty(z13::gui::Panel& panel, const EditorItemView& item, EditorTarget target,
                 const EditorPropertyView& property) {
  const std::string caption = property.unit.empty() ? property.title : std::format("{}, {}", property.title, property.unit);
  const EditorSetPropertyCommand request {.target = std::string(TargetName(target)), .id = item.id,
                                          .name = property.name};
  PanelAction action = ActionOf(request, &EditorSetPropertyCommand::value);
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
                             .label = std::string(kCrossSectionLabel), .action = ActionOf(EditorProfileCommand {.id = item->id})});
  } else if (!item->section.empty()) {
    PanelAction action = ActionOf(EditorSetSectionCommand {.id = item->id}, &EditorSetSectionCommand::section);
    PanelWidget widget {.kind = PanelWidgetKind::kPicker, .id = "section",
                        .label = std::string(kDraftSectionLabel), .current = item->section,
                        .action = std::move(action)};
    for (const auto preset : z13::editor::graph::kSectionPresets) {
      widget.options.emplace_back(preset);
    }
    panel.widgets.push_back(std::move(widget));
  }
  if (item->gravity) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kHeading, .id = "frame_gravity",
                             .label = std::format(kFrameGravityFormat, item->frame)});
    for (int axis = 0; axis < 3; ++axis) {
      PanelAction action = ActionOf(EditorSetGravityCommand {.id = item->id, .axis = axis},
                                    &EditorSetGravityCommand::value);
      panel.widgets.push_back({.kind = PanelWidgetKind::kDecimal,
                               .id = std::format("gravity_{}", axis),
                               .label = std::format(kGravityAxisFormat, kGravityAxes[axis]),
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
                         .title = std::string(kStationEditorTitle),
                         .open = view.open,
                         .on_close = ActionOf(EditorReturnCommand {})};
  panel.widgets.push_back(Button(kReturnToGameLabel, "editor_return", ActionOf(EditorReturnCommand {}), false));
  if (!view.loaded) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "no_graph", .label = std::string(kNoGraphText)});
    return panel;
  }
  panel.widgets.push_back(Button(graph_shown ? kHideGraphLabel : kShowGraphLabel,
                                 "editor_graph_overlay", ActionOf(EditorGraphOverlayCommand {}), false));
  panel.widgets.push_back(Button(kUndoLabel, "editor_undo", ActionOf(EditorUndoCommand {}), false));
  panel.widgets.push_back(Button(kRedoLabel, "editor_redo", ActionOf(EditorRedoCommand {}), true));
  panel.widgets.push_back(Button(kPickAimedLabel, "editor_pick", ActionOf(EditorPickCommand {}), true));
  panel.widgets.push_back(Button(view.camera_on ? kCameraOnLabel : kCameraOffLabel, "editor_camera",
                                 ActionOf(EditorCameraCommand {}), true));
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "camera_hint",
                           .label = std::string(kCameraHint)});
  panel.widgets.push_back(SliceButton(kDeckDownLabel, -1, false));
  panel.widgets.push_back(SliceButton(kDeckUpLabel, 1, true));
  panel.widgets.push_back(Button(kApplyGraphLabel, "editor_apply_graph",
                                 ActionOf(EditorApplyGraphCommand {}), true));
  for (const std::string& problem : view.problems) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kProblem, .id = problem, .label = problem});
  }
  if (view.selected && view.selected->target == EditorTarget::kRoom) {
    const auto selected = std::ranges::find(view.rooms, view.selected->id, &EditorItemView::id);
    if (selected != view.rooms.end() && !selected->can_edit_profile) {
      panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "selected_room_no_profile",
                               .label = std::format(kCustomGeometryFormat, selected->label)});
    }
  }
  if (std::ranges::any_of(view.rooms, &EditorItemView::can_edit_profile)) {
    PanelWidget corridor {.kind = PanelWidgetKind::kPicker, .id = "open_profile",
                          .label = std::string(kRoomProfileLabel), .current = std::string(kChooseRoomLabel),
                          .action = ActionOf(EditorProfileCommand {}, &EditorProfileCommand::id)};
    for (const auto& room : view.rooms) {
      if (room.can_edit_profile) {
        corridor.options.push_back(room.label);
        corridor.option_values.push_back(room.id);
      }
    }
    panel.widgets.push_back(std::move(corridor));
  } else {
    panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "no_route_profiles",
                             .label = std::string(kNoEditableProfilesText)});
  }
  panel.tabs.push_back({.id = "overview", .label = std::string(kOverviewLabel), .widgets = std::exchange(panel.widgets, {})});
  if (view.selected && view.selected->target == EditorTarget::kRoom) {
    AddSelected(panel, view);
  }
  AddList(panel, view, view.rooms, EditorTarget::kRoom);
  panel.tabs.push_back({.id = "rooms", .label = std::string(kRoomsLabel), .widgets = std::exchange(panel.widgets, {})});
  if (view.selected && view.selected->target == EditorTarget::kEdge) {
    AddSelected(panel, view);
  }
  AddList(panel, view, view.edges, EditorTarget::kEdge);
  panel.tabs.push_back({.id = "edges", .label = std::string(kEdgesLabel), .widgets = std::exchange(panel.widgets, {})});
  return panel;
}

z13::gui::Panel BuildProfilePanel(const ProfileDraft& draft, bool camera_on) {
  const auto& route = draft.preview.route;
  auto close = ActionOf(EditorProfileCommand {.id = std::string {}});
  z13::gui::Panel panel {.id = std::string(kProfilePanelId), .title = std::string(kProfileEditorTitle), .open = true,
                         .on_close = close, .center_on_open = true, .on_escape = ActionOf(EditorReturnCommand {})};
  const auto& room = draft.original_room;
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "room",
                           .label = room.name.empty() ? room.id : room.name});
  panel.widgets.push_back(Button(camera_on ? kPlayerViewLabel : kExternalViewLabel, "editor_camera",
                                 ActionOf(EditorCameraCommand {}), false));
  auto header = std::exchange(panel.widgets, {});
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "nearest_node",
                           .label = std::format(kNearestNodeFormat, draft.nearest_node)});

  if (draft.node_gravity) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kHeading, .id = "node_gravity",
                             .label = std::string(kNodeGravityLabel)});
    for (int axis = 0; axis < 3; ++axis) {
      auto edit = ActionOf(EditorProfileGravityCommand {.axis = axis}, &EditorProfileGravityCommand::value);
      panel.widgets.push_back({.kind = PanelWidgetKind::kDecimal,
                               .id = std::format("node_gravity_{}", axis),
                               .label = std::format(kGravityAxisFormat, kGravityAxes[axis]),
                               .decimal_value = (*draft.node_gravity)[axis],
                               .action = std::move(edit)});
    }
  }

  PanelWidget preset {.kind = PanelWidgetKind::kPicker,
                      .id = "profile_preset",
                      .label = std::string(kShapeLabel),
                      .current = draft.preset.empty() ? std::string(kChooseShapeLabel) : draft.preset};
  preset.action = ActionOf(EditorProfilePresetCommand {}, &EditorProfilePresetCommand::preset);
  for (const std::string_view name : kProfilePresets) {
    preset.options.emplace_back(name);
  }
  panel.widgets.push_back(std::move(preset));

  z13::gui::PanelWidget canvas {.kind = PanelWidgetKind::kPolygon, .id = "cross_section"};
  canvas.polygon_scale = Eigen::Vector2f(static_cast<float>(route.profile_width),
                                         static_cast<float>(route.profile_height));
  BindProfileCanvas(canvas);
  const auto& displayed_profile = draft.preset == kCustomProfile && draft.manual_profile.size() < 3
                                      ? draft.manual_profile
                                      : *route.profile;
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
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "apply_profile", .label = std::string(kApplyProfileLabel),
                             .action = ActionOf(EditorProfileApplyCommand {})});
  }
  const std::array sizes {route.profile_width, route.profile_height};
  for (std::size_t axis = 0; axis < sizes.size(); ++axis) {
    const double meters = sizes[axis];
    const auto cells = static_cast<int>(std::lround(meters / z13::station::kCellSize));
    const auto axis_value = static_cast<std::int64_t>(axis);
    const std::string_view size_id = axis == 0 ? "profile_width" : "profile_height";
    const std::string_view size_label = axis == 0 ? kWidthLabel : kHeightLabel;
    auto input = ActionOf(EditorProfileSizeCommand {.axis = static_cast<int>(axis_value)},
                          &EditorProfileSizeCommand::cells);
    AddSteppedNumber(panel, std::string(size_id), std::format(kSizeCellsFormat, size_label), cells, std::move(input));
  }
  panel.widgets.push_back({.kind = PanelWidgetKind::kText, .id = "profile_edit_hint",
                           .label = std::string(kProfileEditHint)});
  panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "profile_clear",
                           .label = std::string(kClearContourLabel), .action = ActionOf(EditorProfileClearCommand {})});
  for (std::size_t i = 0; i < displayed_profile.size(); ++i) {
    panel.widgets.push_back({.kind = PanelWidgetKind::kButton,
                             .id = std::format("profile_delete_{}", i),
                             .label = std::format(kDeleteVertexFormat, i),
                             .action = ActionOf(EditorProfileDeleteVertexCommand {.index = static_cast<int>(i)})});
  }

  panel.widgets.push_back({.kind = PanelWidgetKind::kButton, .id = "close", .label = std::string(kClosePreviewLabel),
                           .action = std::move(close)});
  panel.tabs.push_back({.id = "profile", .label = std::string(kProfileLabel), .widgets = std::exchange(panel.widgets, {})});
  PanelWidget start {.kind = PanelWidgetKind::kPicker,
                     .id = "profile_start",
                     .label = std::string(kStartNodeLabel),
                     .current = draft.start.empty() ? std::string(kChooseStartNodeLabel) : draft.start};
  start.action = ActionOf(EditorProfileStartCommand {}, &EditorProfileStartCommand::id);
  for (const auto& node : route.nodes) {
    start.options.push_back(node.id);
  }
  panel.widgets.push_back(std::move(start));

  for (const auto& branch : draft.branches) {
    const auto selected = std::ranges::find(draft.choices, branch.from, &z13::editor::graph::RouteLink::from);
    const std::string current = selected == draft.choices.end() ? std::string(kChooseContinuationLabel) : selected->to;
    PanelWidget continuation {.kind = PanelWidgetKind::kPicker,
                              .id = std::format("profile_branch_{}", branch.from),
                              .label = std::format(kContinueFromFormat, branch.from),
                              .current = current};
    continuation.action = ActionOf(EditorProfileBranchCommand {.from = branch.from},
                                   &EditorProfileBranchCommand::to);
    continuation.options = branch.destinations;
    panel.widgets.push_back(std::move(continuation));
  }

  PanelAction link_count = ActionOf(EditorProfileLinksCommand {}, &EditorProfileLinksCommand::count);
  AddSteppedNumber(panel, "profile_link_count", std::string(kLinksLabel), draft.link_count, std::move(link_count));

  panel.tabs.push_back({.id = "route", .label = std::string(kRouteLabel), .widgets = std::exchange(panel.widgets, {})});
  panel.widgets = std::move(header);
  return panel;
}

}  // namespace z13::station_editor
