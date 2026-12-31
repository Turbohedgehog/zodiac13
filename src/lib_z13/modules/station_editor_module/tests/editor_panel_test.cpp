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

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

#include <z13/components/editor/editor_view.h>
#include <z13/components/editor/editor_camera.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gui/gui_panels.h>
#include <z13_tests/shipped_station.h>

#include "editor_test_support.h"

namespace z13::station_editor {
namespace {

using z13::gui::PanelWidget;
using z13::gui::PanelWidgetKind;
using z13::testing::Z13TestWorld;

constexpr std::string_view kPanelId = "station_editor";

rfl::Generic Str(std::string value) {
  return rfl::Generic(std::move(value));
}

const z13::gui::Panel& EditorPanel(Z13TestWorld& test_world) {
  const auto& panels = test_world.World().get<z13::gui::GuiPanels>().panels;
  return *std::ranges::find(panels, kPanelId, &z13::gui::Panel::id);
}

const PanelWidget* Widget(const z13::gui::PanelTab& tab, std::string_view id) {
  const auto found = std::ranges::find(tab.widgets, id, &PanelWidget::id);
  return found != tab.widgets.end() ? &*found : nullptr;
}

void InvokePanelAction(Z13TestWorld& test_world, const z13::gui::PanelAction& action,
                       std::optional<z13::gui::PanelArgument> value = std::nullopt) {
  action.handler(test_world.World(), value ? value : action.value);
  test_world.Tick();
  test_world.Tick();
}

class EditorPanelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test_world_.Tick();
    ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", Str(std::string(z13::testing::kPrototypeGraph))}}));
    ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
    test_world_.Tick();
  }

  Z13TestWorld test_world_;
};

TEST_F(EditorPanelTest, TheOpenWindowIsAPanelWithARowForEachRoomAndEdge) {
  const z13::gui::Panel& panel = EditorPanel(test_world_);

  EXPECT_TRUE(panel.open);
  EXPECT_TRUE(panel.on_close.IsBound());
  ASSERT_EQ(panel.tabs.size(), 3u);
  EXPECT_EQ(panel.tabs[0].label, "Overview");
  EXPECT_EQ(panel.tabs[1].label, "Rooms");
  EXPECT_EQ(panel.tabs[2].label, "Edges");
  for (const std::string_view id : {"node_hall", "node_corridor", "node_lab", "edge_hall-corridor", "edge_corridor-lab"}) {
    const std::size_t tab_index = id.starts_with("node_") ? 1 : 2;
    const PanelWidget* row = Widget(panel.tabs[tab_index], id);
    EXPECT_EQ(Widget(panel.tabs[0], id), nullptr);
    EXPECT_EQ(Widget(panel.tabs[3 - tab_index], id), nullptr);
    ASSERT_NE(row, nullptr) << id;
    EXPECT_EQ(row->kind, PanelWidgetKind::kChoice);
    EXPECT_TRUE(row->action.IsBound());
  }
  EXPECT_NE(Widget(panel.tabs[0], "editor_undo"), nullptr);
  EXPECT_NE(Widget(panel.tabs[0], "editor_pick"), nullptr);
}

TEST_F(EditorPanelTest, TheCameraButtonSaysWhetherTheOrbitCameraIsOn) {
  const PanelWidget* button = Widget(EditorPanel(test_world_).tabs[0], "editor_camera");
  ASSERT_NE(button, nullptr);
  EXPECT_EQ(button->label, "Camera: off");

  InvokePanelAction(test_world_, button->action);

  EXPECT_EQ(Widget(EditorPanel(test_world_).tabs[0], "editor_camera")->label, "Camera: on");
}

TEST_F(EditorPanelTest, ThePickedRoomLightsItsRowAndShowsItsBoxAndPropertiesByTheirKind) {
  const PanelWidget* row = Widget(EditorPanel(test_world_).tabs[1], "node_hall");
  ASSERT_NE(row, nullptr);
  ASSERT_TRUE(row->action.IsBound());
  InvokePanelAction(test_world_, row->action);
  const z13::gui::Panel& panel = EditorPanel(test_world_);

  EXPECT_TRUE(Widget(panel.tabs[1], "node_hall")->chosen);
  EXPECT_FALSE(Widget(panel.tabs[1], "node_lab")->chosen);
  const PanelWidget* width = Widget(panel.tabs[1], "hall_box_w");
  ASSERT_NE(width, nullptr);
  EXPECT_EQ(width->kind, PanelWidgetKind::kNumber);
  ASSERT_TRUE(width->action.IsBound());
  const int next_width = width->value - 1;
  InvokePanelAction(test_world_, width->action, z13::gui::PanelArgument {std::int64_t {next_width}});
  EXPECT_EQ(Widget(EditorPanel(test_world_).tabs[1], "hall_box_w")->value, next_width);

  const PanelWidget* height = Widget(EditorPanel(test_world_).tabs[1], "node_hall_height");
  ASSERT_NE(height, nullptr);
  EXPECT_EQ(height->kind, PanelWidgetKind::kNumber);
  EXPECT_LT(height->min, height->max);
  ASSERT_TRUE(height->action.IsBound());
  const int next_height = height->value < height->max ? height->value + 1 : height->value - 1;
  InvokePanelAction(test_world_, height->action, z13::gui::PanelArgument {std::int64_t {next_height}});
  EXPECT_EQ(Widget(EditorPanel(test_world_).tabs[1], "node_hall_height")->value, next_height);

  const PanelWidget* spawn = Widget(EditorPanel(test_world_).tabs[1], "node_hall_spawn");
  ASSERT_NE(spawn, nullptr);
  EXPECT_EQ(spawn->kind, PanelWidgetKind::kToggle);
  ASSERT_TRUE(spawn->action.IsBound());
  const bool next_spawn = !spawn->chosen;
  InvokePanelAction(test_world_, spawn->action,
                    z13::gui::PanelArgument {std::string(next_spawn ? "true" : "false")});
  EXPECT_EQ(Widget(EditorPanel(test_world_).tabs[1], "node_hall_spawn")->chosen, next_spawn);
}

TEST_F(EditorPanelTest, FrameGravityUsesMetersPerSecondSquared) {
  const PanelWidget* row = Widget(EditorPanel(test_world_).tabs[1], "node_hall");
  ASSERT_NE(row, nullptr);
  InvokePanelAction(test_world_, row->action);
  const auto* gravity_input = Widget(EditorPanel(test_world_).tabs[1], "gravity_2");
  ASSERT_NE(gravity_input, nullptr);
  constexpr double kGravity = -8.125;
  InvokePanelAction(test_world_, gravity_input->action, z13::gui::PanelArgument {kGravity});

  const auto* gravity = Widget(EditorPanel(test_world_).tabs[1], "gravity_2");
  ASSERT_NE(gravity, nullptr);
  EXPECT_EQ(gravity->kind, PanelWidgetKind::kDecimal);
  EXPECT_EQ(gravity->label, "Z (m/s²)");
  EXPECT_DOUBLE_EQ(gravity->decimal_value, kGravity);
}

TEST_F(EditorPanelTest, ThePickedEdgeShowsItsKindAsAPicker) {
  const PanelWidget* row = Widget(EditorPanel(test_world_).tabs[2], "edge_hall-corridor");
  ASSERT_NE(row, nullptr);
  InvokePanelAction(test_world_, row->action);

  const PanelWidget* kind = Widget(EditorPanel(test_world_).tabs[2], "edge_hall-corridor_kind");

  ASSERT_NE(kind, nullptr);
  EXPECT_EQ(kind->kind, PanelWidgetKind::kPicker);
  EXPECT_EQ(kind->current, "Door");
  EXPECT_FALSE(kind->options.empty());
}

TEST_F(EditorPanelTest, ClosingTheWindowClosesThePanel) {
  const auto action = EditorPanel(test_world_).on_close;
  ASSERT_TRUE(action.IsBound());
  InvokePanelAction(test_world_, action);

  EXPECT_FALSE(EditorPanel(test_world_).open);
}

TEST_F(EditorPanelTest, LeavingGameplayClosesTheEditorAndItsCamera) {
  auto world = test_world_.World();
  if (!world.has<z13::gameplay::Gameplay>()) {
    world.add<z13::gameplay::Gameplay>();
  }
  ASSERT_TRUE(RunCommand(test_world_, "editor_camera"));
  ASSERT_TRUE(world.get<z13::editor::EditorCamera>().active);
  ASSERT_TRUE(EditorPanel(test_world_).open);

  world.remove<z13::gameplay::Gameplay>();
  test_world_.Tick();

  EXPECT_FALSE(world.get<z13::editor::EditorView>().open);
  EXPECT_FALSE(world.get<z13::editor::EditorCamera>().active);
  EXPECT_FALSE(EditorPanel(test_world_).open);
}

}  // namespace
}  // namespace z13::station_editor
