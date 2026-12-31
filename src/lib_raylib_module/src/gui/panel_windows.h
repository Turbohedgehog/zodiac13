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
#include <optional>
#include <variant>
#include <vector>

#include <flecs.h>

#include <z13/components/gui/gui_panels.h>

namespace z13::raylib::gui {

struct QueuedPolygonEdit {
  z13::gui::PolygonCanvasHandler handler;
  z13::gui::PolygonCanvasEdit edit;
};

using PanelRequest = std::variant<z13::gui::PanelAction, QueuedPolygonEdit>;

void RunPanelAction(flecs::world world, const z13::gui::PanelAction& action);

struct PolygonDrag {
  std::int64_t vertex {};
  Eigen::Vector2f input_offset {Eigen::Vector2f::Zero()};
  Eigen::Vector2f input_extent {Eigen::Vector2f::Ones()};
  Eigen::Vector2f grab_offset {Eigen::Vector2f::Zero()};
  Eigen::Vector2f last_pointer {Eigen::Vector2f::Zero()};
  bool moved {};
};

// Draws every open panel the modules describe (z13/components/gui/gui_panels.h) and collects the actions its widgets
// ask; they run in a system outside the drawing one, which may not write entities. Singleton; never state.
class PanelWindows {
 public:
  using Singleton = void;

  void Draw(const z13::gui::GuiPanels& panels, bool touch_screen);

  void QueueAction(z13::gui::PanelAction action);

  std::vector<PanelRequest> TakeActions();

 private:
  void DrawPanel(const z13::gui::Panel& panel, bool touch_screen);
  void UpdateTouchScroll();
  void DrawWidget(const z13::gui::PanelWidget& widget, bool touch_screen);
  void Ask(const z13::gui::PanelAction& action, std::optional<z13::gui::PanelArgument> value);

  std::vector<PanelRequest> actions_;
  std::optional<PolygonDrag> polygon_drag_;
  std::uint32_t touch_scroll_window_ {};
  bool touch_scrolling_ {};
};

}  // namespace z13::raylib::gui
