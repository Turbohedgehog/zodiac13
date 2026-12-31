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

#include "panel_windows.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include <Eigen/Core>
#include <imgui.h>
#include <imgui_internal.h>

#include <lib_core/commands/command_registry.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/utils/log.h>

#include "gui_widgets.h"

namespace z13::raylib::gui {

namespace {

using z13::gui::PanelAction;
using z13::gui::PanelArgument;
using z13::gui::PanelWidget;
using z13::gui::PanelWidgetKind;

constexpr float kWindowWidthEm = 26.f;
constexpr float kWindowHeightEm = 30.f;
constexpr float kRowHeightEm = 2.2f;
constexpr float kFieldWidthEm = 10.f;
constexpr float kPolygonCanvasHeightEm = 14.f;
constexpr float kPolygonViewportHeightFraction = 0.4f;
constexpr float kPolygonPadding = 24.f;
constexpr int kStep = 1;
constexpr int kFastStep = 5;
constexpr std::string_view kTrue = "true";
constexpr std::string_view kFalse = "false";
constexpr float kVertexHitRadius = 14.f;
constexpr float kEdgeHitRadius = 14.f;
constexpr float kTouchVertexHitRadiusEm = 2.f;
constexpr float kTouchVertexMarkerRadiusEm = 0.45f;

std::string Labeled(std::string_view caption, std::string_view id) {
  return std::format("{}##{}", caption, id);
}

void DrawPolygon(const PanelWidget& widget, std::vector<PanelAction>& actions,
                 std::optional<PolygonDrag>& drag, bool touch_screen) {
  const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
  const ImVec2 available = ImGui::GetContentRegionAvail();
  const float viewport_height = ImGui::GetMainViewport()->WorkSize.y;
  const float canvas_height = std::min(Em(kPolygonCanvasHeightEm), viewport_height * kPolygonViewportHeightFraction);
  const ImVec2 canvas_size(std::max(1.f, available.x), std::max(1.f, canvas_height));
  if (widget.polygon_editable) {
    ImGui::InvisibleButton(widget.id.c_str(), canvas_size);
  } else {
    ImGui::Dummy(canvas_size);
  }
  const ImVec2 canvas_max(canvas_min.x + canvas_size.x, canvas_min.y + canvas_size.y);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(canvas_min, canvas_max, IM_COL32(18, 22, 28, 255), 3.f);
  draw->AddRect(canvas_min, canvas_max, IM_COL32(70, 78, 88, 255), 3.f);

  if (widget.polygon.empty() && !widget.polygon_editable) {
    constexpr std::string_view empty = "No polygon";
    const ImVec2 text_size = ImGui::CalcTextSize(empty.data());
    draw->AddText({canvas_min.x + (canvas_size.x - text_size.x) * .5f,
                   canvas_min.y + (canvas_size.y - text_size.y) * .5f},
                  IM_COL32(150, 158, 168, 255), empty.data());
    return;
  }
  if (widget.polygon.empty()) {
    constexpr std::string_view empty = "Tap or click to add vertices";
    const ImVec2 text_size = ImGui::CalcTextSize(empty.data());
    draw->AddText({canvas_min.x + (canvas_size.x - text_size.x) * .5f,
                   canvas_min.y + (canvas_size.y - text_size.y) * .5f},
                  IM_COL32(150, 158, 168, 255), empty.data());
  }

  Eigen::Vector2f minimum = widget.polygon.empty() ? Eigen::Vector2f::Constant(-0.5f) : widget.polygon.front();
  Eigen::Vector2f maximum = widget.polygon.empty() ? Eigen::Vector2f::Constant(0.5f) : widget.polygon.front();
  for (const Eigen::Vector2f& point : widget.polygon) {
    minimum = minimum.cwiseMin(point);
    maximum = maximum.cwiseMax(point);
  }
  const Eigen::Vector2f extent = maximum - minimum;
  const float plot_width = std::max(1.f, canvas_size.x - 2.f * kPolygonPadding);
  const float plot_height = std::max(1.f, canvas_size.y - 2.f * kPolygonPadding);
  const Eigen::Vector2f canvas_extent = widget.polygon_editable ? widget.polygon_scale : extent;
  const float safe_width = std::isfinite(canvas_extent.x()) && canvas_extent.x() > 0.f ? canvas_extent.x() : 1.f;
  const float safe_height = std::isfinite(canvas_extent.y()) && canvas_extent.y() > 0.f ? canvas_extent.y() : 1.f;
  const float scale = std::min(plot_width / safe_width, plot_height / safe_height);
  const Eigen::Vector2f display_extent = widget.polygon_editable ? canvas_extent : extent;
  Eigen::Vector2f center = (minimum + maximum) * .5f;
  if (widget.polygon_editable) {
    center.setZero();
  }
  const ImVec2 canvas_center(canvas_min.x + canvas_size.x * .5f, canvas_min.y + canvas_size.y * .5f);
  const auto to_screen = [&](const Eigen::Vector2f& point) {
    const Eigen::Vector2f offset = (point - center) * scale;
    return ImVec2(canvas_center.x + offset.x(), canvas_center.y - offset.y());
  };

  draw->PushClipRect(canvas_min, canvas_max, true);
  const float left = canvas_center.x - display_extent.x() * scale * .5f;
  const float right = canvas_center.x + display_extent.x() * scale * .5f;
  const float top = canvas_center.y - display_extent.y() * scale * .5f;
  const float bottom = canvas_center.y + display_extent.y() * scale * .5f;
  const ImU32 axis_color = IM_COL32(90, 102, 116, 150);
  if (minimum.y() <= 0.f && maximum.y() >= 0.f) {
    const float y = canvas_center.y + center.y() * scale;
    draw->AddLine({left, y}, {right, y}, axis_color);
  }
  if (minimum.x() <= 0.f && maximum.x() >= 0.f) {
    const float x = canvas_center.x - center.x() * scale;
    draw->AddLine({x, top}, {x, bottom}, axis_color);
  }
  std::vector<ImVec2> points;
  points.reserve(widget.polygon.size());
  for (const Eigen::Vector2f& point : widget.polygon) {
    points.push_back(to_screen(point));
  }
  if (!points.empty()) {
    draw->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(125, 190, 235, 255),
                      widget.polygon.size() >= 3 ? ImDrawFlags_Closed : ImDrawFlags_None, 2.f);
  }
  if (widget.polygon_editable) {
    const float marker_radius = touch_screen ? std::max(5.f, Em(kTouchVertexMarkerRadiusEm)) : 5.f;
    for (std::size_t i = 0; i < points.size(); ++i) {
      draw->AddCircleFilled(points[i], marker_radius, IM_COL32(235, 190, 90, 255));
      draw->AddText({points[i].x + 6.f, points[i].y + 3.f}, IM_COL32(235, 235, 235, 255),
                    std::format("{}", i).c_str());
    }
    const auto& io = ImGui::GetIO();
    const Eigen::Vector2f pointer {io.MousePos.x, io.MousePos.y};
    if (ImGui::IsItemActivated()) {
      drag.reset();
      const bool touch = touch_screen || io.MouseSource == ImGuiMouseSource_TouchScreen;
      const float hit_radius = touch ? std::max(kVertexHitRadius, Em(kTouchVertexHitRadiusEm)) : kVertexHitRadius;
      std::size_t nearest = points.size();
      float distance_squared = hit_radius * hit_radius;
      for (std::size_t i = 0; i < points.size(); ++i) {
        const Eigen::Vector2f vertex {points[i].x, points[i].y};
        const float candidate = (vertex - pointer).squaredNorm();
        if (candidate < distance_squared) {
          nearest = i;
          distance_squared = candidate;
        }
      }
      if (nearest != points.size()) {
        const Eigen::Vector2f vertex {points[nearest].x, points[nearest].y};
        // Keep the gesture in the same coordinate frame as the original vertex.
        drag = PolygonDrag {.vertex = static_cast<std::int64_t>(nearest),
                            .input_offset = widget.polygon_input_offset,
                            .input_extent = widget.polygon_input_extent,
                            .grab_offset = vertex - pointer,
                            .last_pointer = pointer};
      }
    }

    const bool released = ImGui::IsItemDeactivated();
    const ImVec2 tap_travel = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
    const bool add_vertex = released && !drag && ImGui::IsItemHovered() &&
                            tap_travel.x == 0.f && tap_travel.y == 0.f;
    bool move_vertex = false;
    if (drag && (ImGui::IsItemActive() || released)) {
      const float travel = (pointer - drag->last_pointer).squaredNorm();
      move_vertex = travel > 0.f && (drag->moved || travel >= io.MouseDragThreshold * io.MouseDragThreshold);
      if (move_vertex) {
        drag->last_pointer = pointer;
        drag->moved = true;
      }
    }
    const bool valid_canvas_input = pointer.allFinite() && std::isfinite(scale) && scale > 0.f;
    if ((add_vertex || move_vertex) && valid_canvas_input) {
      Eigen::Vector2f target = pointer;
      std::optional<std::int64_t> insert_after;
      if (drag) {
        target += drag->grab_offset;
      } else if (points.size() >= 3) {
        float nearest = kEdgeHitRadius * kEdgeHitRadius;
        for (std::size_t i = 0; i < points.size(); ++i) {
          const auto& first = points[i];
          const auto& last = points[(i + 1) % points.size()];
          const Eigen::Vector2f start {first.x, first.y};
          const Eigen::Vector2f edge {last.x - first.x, last.y - first.y};
          const float length_squared = edge.squaredNorm();
          if (length_squared <= 0.f) {
            continue;
          }
          const float fraction = std::clamp((pointer - start).dot(edge) / length_squared, 0.f, 1.f);
          const Eigen::Vector2f projected = start + fraction * edge;
          const float distance = (pointer - projected).squaredNorm();
          if (distance < nearest) {
            nearest = distance;
            target = projected;
            insert_after = static_cast<std::int64_t>(i);
          }
        }
      }
      const Eigen::Vector2f meter_point {(target.x() - canvas_center.x) / scale + center.x(),
                                        (canvas_center.y - target.y()) / scale + center.y()};
      const Eigen::Vector2f normalized = (meter_point.cwiseQuotient(Eigen::Vector2f(safe_width, safe_height))).cwiseMax(-0.5f).cwiseMin(0.5f);
      const Eigen::Vector2f input_point =
          (normalized.array() + 0.5f).matrix().cwiseProduct(drag ? drag->input_extent : widget.polygon_input_extent) +
          (drag ? drag->input_offset : widget.polygon_input_offset);
      PanelAction action = widget.action;
      action.arguments["index"] = drag ? drag->vertex : std::int64_t {-1};
      if (insert_after) {
        action.arguments["insert_after"] = *insert_after;
      }
      action.arguments["x"] = static_cast<std::int64_t>(std::lround(input_point.x() *
                                                                    z13::gui::kProfileCanvasCoordinateScale));
      action.arguments["y"] = static_cast<std::int64_t>(std::lround(input_point.y() *
                                                                    z13::gui::kProfileCanvasCoordinateScale));
      actions.push_back(std::move(action));
    }
    if (released || !ImGui::IsItemActive()) {
      drag.reset();
    }
  }

  const std::string width = std::format("{:.2f} m", display_extent.x());
  const std::string height = std::format("{:.2f} m", display_extent.y());
  const ImVec2 width_size = ImGui::CalcTextSize(width.c_str());
  const ImVec2 height_size = ImGui::CalcTextSize(height.c_str());
  draw->AddText({canvas_center.x - width_size.x * .5f, std::max(canvas_min.y + 3.f, top - width_size.y - 3.f)},
                IM_COL32(218, 224, 232, 255), width.c_str());
  draw->AddText({std::min(canvas_max.x - height_size.x - 4.f, right + 5.f),
                 std::clamp(canvas_center.y - height_size.y * .5f, canvas_min.y + 2.f,
                            canvas_max.y - height_size.y - 2.f)},
                IM_COL32(218, 224, 232, 255), height.c_str());
  draw->PopClipRect();
}

}  // namespace

void RunPanelAction(flecs::world world, const PanelAction& action) {
  rfl::Generic::Object arguments;
  for (const auto& [name, value] : action.arguments) {
    arguments[name] = std::visit([](const auto& argument) { return rfl::Generic(argument); }, value);
  }
  const auto reply = [](z13::CommandResult result) {
    if (!result) {
      log_error("{}", result.error());
    }
  };
  const z13::ImmediateScope immediate(world);
  const z13::Status submitted = z13::SubmitCommand(world, {.tags = {action.tag}}, action.command,
                                                   rfl::Generic(std::move(arguments)), reply);
  if (!submitted) {
    log_error("{}", submitted.error());
  }
}

void PanelWindows::Draw(const z13::gui::GuiPanels& panels, bool touch_screen) {
  for (const z13::gui::Panel& panel : panels.panels) {
    if (panel.open) {
      DrawPanel(panel, touch_screen);
    }
  }
}

void PanelWindows::QueueAction(PanelAction action) {
  actions_.push_back(std::move(action));
}

std::vector<PanelAction> PanelWindows::TakeActions() {
  return std::exchange(actions_, {});
}

void PanelWindows::DrawPanel(const z13::gui::Panel& panel, bool touch_screen) {
  const auto viewport = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSizeConstraints({0.f, 0.f}, viewport);
  ImGui::SetNextWindowSize({std::min(Em(kWindowWidthEm), viewport.x), std::min(Em(kWindowHeightEm), viewport.y)},
                           ImGuiCond_FirstUseEver);
  if (panel.center_on_open) {
    const auto* viewport = ImGui::GetMainViewport();
    const auto center = viewport->GetWorkCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowCollapsed(false, ImGuiCond_Appearing);
  }
  const bool has_tabs = !panel.tabs.empty();
  const ImGuiWindowFlags window_flags = has_tabs ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
                                                : ImGuiWindowFlags_None;
  bool kept = true;
  if (ImGui::Begin(Labeled(panel.title, panel.id).c_str(), &kept, window_flags)) {
    const bool reset_on_open = panel.center_on_open && ImGui::IsWindowAppearing();
    if (reset_on_open) {
      ImGui::SetWindowFocus();
      ImGui::SetScrollY(0.f);
    }
    if (!has_tabs) {
      UpdateTouchScroll();
    }
    const auto draw_widgets = [this, touch_screen](const std::vector<PanelWidget>& widgets) {
      for (const PanelWidget& widget : widgets) {
        if (widget.same_line) {
          ImGui::SameLine();
        }
        DrawWidget(widget, touch_screen);
      }
    };
    draw_widgets(panel.widgets);
    if (has_tabs && ImGui::BeginTabBar("##panel_tabs")) {
      for (const auto& tab : panel.tabs) {
        const bool select_on_open = reset_on_open && &tab == &panel.tabs.front();
        const auto flags = select_on_open ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem(tab.label.c_str(), nullptr, flags)) {
          ImGui::PushID(tab.label.c_str());
          if (ImGui::BeginChild("##content")) {
            if (reset_on_open) {
              ImGui::SetScrollY(0.f);
            }
            UpdateTouchScroll();
            draw_widgets(tab.widgets);
          }
          ImGui::EndChild();
          ImGui::PopID();
          ImGui::EndTabItem();
        }
      }
      ImGui::EndTabBar();
    }
  }
  ImGui::End();
  if (!kept && !panel.on_close.command.empty()) {
    actions_.push_back(panel.on_close);
  }
}

void PanelWindows::UpdateTouchScroll() {
  const auto& io = ImGui::GetIO();
  constexpr auto button = ImGuiMouseButton_Left;
  if (io.MouseSource != ImGuiMouseSource_TouchScreen || !ImGui::IsMouseDown(button)) {
    touch_scroll_window_ = 0;
    touch_scrolling_ = false;
    return;
  }
  const auto* window = ImGui::GetCurrentWindowRead();
  if (ImGui::IsMouseClicked(button) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
      window->InnerRect.Contains(io.MousePos) && ImGui::GetScrollMaxY() > 0.f) {
    touch_scroll_window_ = window->ID;
    touch_scrolling_ = false;
  }
  if (touch_scroll_window_ != window->ID) {
    return;
  }
  const ImVec2 travel = ImGui::GetMouseDragDelta(button);
  if (!touch_scrolling_ && std::abs(travel.y) > std::abs(travel.x)) {
    touch_scrolling_ = true;
    ImGui::ClearActiveID();
  }
  if (touch_scrolling_) {
    ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseDelta.y);
  }
}

void PanelWindows::DrawWidget(const PanelWidget& widget, bool touch_screen) {
  const std::string label = Labeled(widget.label, widget.id);
  switch (widget.kind) {
    case PanelWidgetKind::kHeading:
      ImGui::SeparatorText(widget.label.c_str());
      break;
    case PanelWidgetKind::kText:
      ImGui::TextUnformatted(widget.label.c_str());
      break;
    case PanelWidgetKind::kProblem:
      ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
      ImGui::TextWrapped("%s", widget.label.c_str());
      ImGui::PopStyleColor();
      if (widget.copyable_problem && ImGui::Button(Labeled("Copy error", widget.id).c_str())) {
        ImGui::SetClipboardText(widget.label.c_str());
      }
      break;
    case PanelWidgetKind::kButton:
      if (ImGui::Button(label.c_str(), {0.f, Em(kRowHeightEm)})) {
        Ask(widget.action, {});
      }
      break;
    case PanelWidgetKind::kChoice:
      if (ImGui::Selectable(label.c_str(), widget.chosen, ImGuiSelectableFlags_None, {0.f, Em(kRowHeightEm)})) {
        Ask(widget.action, {});
      }
      break;
    case PanelWidgetKind::kNumber: {
      int number = widget.value;
      ImGui::SetNextItemWidth(Em(kFieldWidthEm));
      if (ImGui::InputInt(label.c_str(), &number, kStep, kFastStep, ImGuiInputTextFlags_EnterReturnsTrue)) {
        Ask(widget.action, std::int64_t {widget.min < widget.max ? std::clamp(number, widget.min, widget.max) : number});
      }
      break;
    }
    case PanelWidgetKind::kDecimal: {
      double number = widget.decimal_value;
      ImGui::SetNextItemWidth(Em(kFieldWidthEm));
      if (ImGui::InputDouble(label.c_str(), &number, 0., 0., "%.9g", ImGuiInputTextFlags_EnterReturnsTrue)) {
        Ask(widget.action, number);
      }
      break;
    }
    case PanelWidgetKind::kToggle: {
      bool on = widget.chosen;
      if (ImGui::Checkbox(label.c_str(), &on)) {
        Ask(widget.action, std::string(on ? kTrue : kFalse));
      }
      break;
    }
    case PanelWidgetKind::kPicker:
      ImGui::SetNextItemWidth(Em(kFieldWidthEm));
      if (ImGui::BeginCombo(label.c_str(), widget.current.c_str(), ImGuiComboFlags_HeightRegular)) {
        UpdateTouchScroll();
        for (std::size_t i = 0; i < widget.options.size(); ++i) {
          const auto& option = widget.options[i];
          ImGui::PushID(static_cast<int>(i));
          if (ImGui::Selectable(option.c_str(), option == widget.current)) {
            Ask(widget.action, i < widget.option_values.size() ? widget.option_values[i] : option);
          }
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }
      break;
    case PanelWidgetKind::kPolygon:
      DrawPolygon(widget, actions_, polygon_drag_, touch_screen);
      if (ImGui::IsItemActivated()) {
        touch_scroll_window_ = 0;
      }
      break;
  }
}

void PanelWindows::Ask(const PanelAction& action, const PanelArgument& value) {
  PanelAction asked = action;
  if (!action.value_argument.empty()) {
    asked.arguments[action.value_argument] = action.value_as_text ? PanelArgument {std::visit(
                                                                        [](const auto& shown) {
                                                                          return std::format("{}", shown);
                                                                        },
                                                                        value)}
                                                                  : value;
  }
  actions_.push_back(std::move(asked));
}

}  // namespace z13::raylib::gui
