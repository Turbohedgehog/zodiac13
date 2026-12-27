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
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include <Eigen/Core>
#include <imgui.h>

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
constexpr float kPolygonPadding = 24.f;
constexpr int kStep = 1;
constexpr int kFastStep = 5;
constexpr std::string_view kTrue = "true";
constexpr std::string_view kFalse = "false";

std::string Labeled(std::string_view caption, std::string_view id) {
  return std::format("{}##{}", caption, id);
}

void DrawPolygon(const PanelWidget& widget) {
  const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
  const ImVec2 available = ImGui::GetContentRegionAvail();
  const ImVec2 canvas_size(std::max(1.f, available.x), Em(kPolygonCanvasHeightEm));
  ImGui::Dummy(canvas_size);
  const ImVec2 canvas_max(canvas_min.x + canvas_size.x, canvas_min.y + canvas_size.y);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(canvas_min, canvas_max, IM_COL32(18, 22, 28, 255), 3.f);
  draw->AddRect(canvas_min, canvas_max, IM_COL32(70, 78, 88, 255), 3.f);

  if (widget.polygon.size() < 3) {
    const char* empty = "No polygon";
    const ImVec2 text_size = ImGui::CalcTextSize(empty);
    draw->AddText({canvas_min.x + (canvas_size.x - text_size.x) * .5f,
                   canvas_min.y + (canvas_size.y - text_size.y) * .5f},
                  IM_COL32(150, 158, 168, 255), empty);
    return;
  }

  Eigen::Vector2f minimum = widget.polygon.front();
  Eigen::Vector2f maximum = widget.polygon.front();
  for (const Eigen::Vector2f& point : widget.polygon) {
    minimum = minimum.cwiseMin(point);
    maximum = maximum.cwiseMax(point);
  }
  const Eigen::Vector2f extent = maximum - minimum;
  const float plot_width = std::max(1.f, canvas_size.x - 2.f * kPolygonPadding);
  const float plot_height = std::max(1.f, canvas_size.y - 2.f * kPolygonPadding);
  const float scale = std::min(plot_width / std::max(extent.x(), 0.001f),
                               plot_height / std::max(extent.y(), 0.001f));
  const Eigen::Vector2f center = (minimum + maximum) * .5f;
  const ImVec2 canvas_center(canvas_min.x + canvas_size.x * .5f, canvas_min.y + canvas_size.y * .5f);
  const auto to_screen = [&](const Eigen::Vector2f& point) {
    const Eigen::Vector2f offset = (point - center) * scale;
    return ImVec2(canvas_center.x + offset.x(), canvas_center.y - offset.y());
  };

  draw->PushClipRect(canvas_min, canvas_max, true);
  const float left = canvas_center.x - extent.x() * scale * .5f;
  const float right = canvas_center.x + extent.x() * scale * .5f;
  const float top = canvas_center.y - extent.y() * scale * .5f;
  const float bottom = canvas_center.y + extent.y() * scale * .5f;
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
  draw->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(125, 190, 235, 255),
                    ImDrawFlags_Closed, 2.f);

  const std::string width = std::format("{:.2f} m", extent.x());
  const std::string height = std::format("{:.2f} m", extent.y());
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

void PanelWindows::Draw(const z13::gui::GuiPanels& panels) {
  for (const z13::gui::Panel& panel : panels.panels) {
    if (panel.open) {
      DrawPanel(panel);
    }
  }
}

std::vector<PanelAction> PanelWindows::TakeActions() {
  return std::exchange(actions_, {});
}

void PanelWindows::DrawPanel(const z13::gui::Panel& panel) {
  const auto viewport = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSizeConstraints({0.f, 0.f}, viewport);
  ImGui::SetNextWindowSize({std::min(Em(kWindowWidthEm), viewport.x), std::min(Em(kWindowHeightEm), viewport.y)},
                           ImGuiCond_FirstUseEver);
  bool kept = true;
  if (ImGui::Begin(Labeled(panel.title, panel.id).c_str(), &kept)) {
    for (const PanelWidget& widget : panel.widgets) {
      if (widget.same_line) {
        ImGui::SameLine();
      }
      DrawWidget(widget);
    }
  }
  ImGui::End();
  if (!kept && !panel.on_close.command.empty()) {
    actions_.push_back(panel.on_close);
  }
}

void PanelWindows::DrawWidget(const PanelWidget& widget) {
  const std::string label = Labeled(widget.label, widget.id);
  switch (widget.kind) {
    case PanelWidgetKind::kHeading:
      ImGui::SeparatorText(widget.label.c_str());
      break;
    case PanelWidgetKind::kText:
      ImGui::TextUnformatted(widget.label.c_str());
      break;
    case PanelWidgetKind::kProblem:
      ImGui::TextColored(kErrorColor, "%s", widget.label.c_str());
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
    case PanelWidgetKind::kToggle: {
      bool on = widget.chosen;
      if (ImGui::Checkbox(label.c_str(), &on)) {
        Ask(widget.action, std::string(on ? kTrue : kFalse));
      }
      break;
    }
    case PanelWidgetKind::kPicker:
      ImGui::SetNextItemWidth(Em(kFieldWidthEm));
      if (ImGui::BeginCombo(label.c_str(), widget.current.c_str())) {
        for (const std::string& option : widget.options) {
          if (ImGui::Selectable(option.c_str(), option == widget.current)) {
            Ask(widget.action, option);
          }
        }
        ImGui::EndCombo();
      }
      break;
    case PanelWidgetKind::kPolygon:
      DrawPolygon(widget);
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
