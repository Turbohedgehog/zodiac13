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
#include <ranges>
#include <string>

#include <input_config_generated.h>
#include <lib_core/commands/command_registry.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/gui/gui_panels.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/input/input_events.h>
#include <z13/components/station/overlay_layers.h>
#include <z13_tests/shipped_station.h>

#include "editor_test_support.h"

namespace z13::station_editor {
namespace {

using z13::testing::Z13TestWorld;

constexpr std::string_view kLayerName = "graph";
constexpr std::string_view kPrototype = "prototype";
constexpr std::size_t kPrototypeRooms = 3;
constexpr std::size_t kPrototypeEdges = 2;
constexpr int kHallWidth = 40;  // assets/station/graph/prototype.json
constexpr int kHallDepth = 24;
constexpr std::size_t kBoxSegments = 12;
constexpr std::size_t kMarkerSegments = 12;

const z13::station::OverlayLayer& GraphLayer(Z13TestWorld& test_world) {
  return *test_world.World().get<z13::station::OverlayLayers>().Find(std::string(kLayerName));
}

class EditorDisplayTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test_world_.Tick();
    ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(std::string(kPrototype))}}));
  }

  void Show() {
    test_world_.World().get_mut<z13::station::OverlayLayers>().shown = std::string(kLayerName);
    test_world_.Tick();
  }

  Z13TestWorld test_world_;
};

TEST_F(EditorDisplayTest, TheGraphLayerIsRegisteredAndEmptyWhileNotShown) {
  EXPECT_TRUE(GraphLayer(test_world_).segments.empty());
}

TEST_F(EditorDisplayTest, ShownItDrawsRoomWallsMarkersAndLinksAndCountsProblems) {
  Show();

  const z13::station::OverlayLayer& layer = GraphLayer(test_world_);

  EXPECT_TRUE(layer.boxes.empty());
  EXPECT_EQ(layer.segments.size(), kBoxSegments * (kPrototypeRooms + kPrototypeEdges) +
                                      kMarkerSegments * kPrototypeRooms + kPrototypeEdges);
  const Eigen::Vector3f hall_center(20.f, 12.f, 8.f);
  const Eigen::Vector3f corridor_center(59.5f, 12.f, 7.f);
  EXPECT_TRUE(std::ranges::any_of(layer.segments, [&](const z13::station::OverlaySegment& segment) {
    return (segment.a - hall_center).isZero() && (segment.b - corridor_center).isZero();
  }));
  EXPECT_NE(layer.label.find("3 rooms, 2 edges, 0 problems"), std::string::npos) << layer.label;
}

TEST_F(EditorDisplayTest, AnEditShowsAtOnceAndAnEdgeWithoutAWallHasOnlyALink) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_remove_edge", {{"id", rfl::Generic(std::string("hall-corridor"))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_add_edge", {{"id", rfl::Generic(std::string("hall-lab"))},
                                                  {"from", rfl::Generic(std::string("hall"))},
                                                  {"to", rfl::Generic(std::string("lab"))}}));
  Show();

  const z13::station::OverlayLayer& layer = GraphLayer(test_world_);

  EXPECT_EQ(layer.segments.size(), kBoxSegments * (kPrototypeRooms + 1) +
                                      kMarkerSegments * kPrototypeRooms + kPrototypeEdges)
      << "only the corridor-lab edge has a wall";
  EXPECT_NE(layer.label.find("1 problems"), std::string::npos) << layer.label;
}

TEST_F(EditorDisplayTest, TheLayerEmptiesWhenItIsSteppedPast) {
  Show();
  test_world_.World().get_mut<z13::station::OverlayLayers>().shown.reset();
  test_world_.Tick();

  EXPECT_TRUE(GraphLayer(test_world_).segments.empty());
}

const z13::editor::EditorItemView& RoomOf(Z13TestWorld& test_world, std::string_view id) {
  const auto& rooms = test_world.World().get<z13::editor::EditorView>().rooms;
  return *std::ranges::find(rooms, id, &z13::editor::EditorItemView::id);
}

const z13::editor::EditorPropertyView& PropertyOf(const z13::editor::EditorItemView& item, std::string_view name) {
  return *std::ranges::find(item.properties, name, &z13::editor::EditorPropertyView::name);
}

TEST_F(EditorDisplayTest, TheViewStaysEmptyWhileTheWindowIsClosed) {
  EXPECT_FALSE(test_world_.World().get<z13::editor::EditorView>().loaded);
  EXPECT_TRUE(test_world_.World().get<z13::editor::EditorView>().rooms.empty());
}

TEST_F(EditorDisplayTest, TheWindowCommandOpensItAndTheViewHoldsTheGraphWithTheSchemasProperties) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  test_world_.Tick();

  const z13::editor::EditorView& view = test_world_.World().get<z13::editor::EditorView>();

  EXPECT_TRUE(view.open);
  EXPECT_TRUE(view.loaded);
  EXPECT_EQ(view.rooms.size(), kPrototypeRooms);
  EXPECT_EQ(view.edges.size(), kPrototypeEdges);
  EXPECT_TRUE(view.problems.empty());
  const auto& height = PropertyOf(RoomOf(test_world_, "hall"), "height");
  EXPECT_EQ(height.kind, z13::editor::EditorPropertyKind::kInt);
  EXPECT_LT(height.min, height.max);
  EXPECT_FALSE(height.value.empty());
}

TEST_F(EditorDisplayTest, AnEditChangesTheValueTheViewShowsAndTheWindowCommandClosesIt) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  test_world_.Tick();
  const int taller = std::stoi(PropertyOf(RoomOf(test_world_, "hall"), "height").value) + 1;

  ASSERT_TRUE(RunCommand(test_world_, "editor_set_property",
                         {{"target", rfl::Generic(std::string("node"))},
                          {"id", rfl::Generic(std::string("hall"))},
                          {"name", rfl::Generic(std::string("height"))},
                          {"value", rfl::Generic(std::to_string(taller))}}));
  test_world_.Tick();

  EXPECT_EQ(PropertyOf(RoomOf(test_world_, "hall"), "height").value, std::to_string(taller));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  EXPECT_FALSE(test_world_.World().get<z13::editor::EditorView>().open);
}

TEST_F(EditorDisplayTest, OpensTheBridgeAsARectangularProfileWithoutChangingTheGraph) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_load",
                         {{"name", rfl::Generic(std::string(z13::testing::kDiscoveryScene))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  const auto before = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(before);
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  test_world_.Tick();
  const auto& panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
  const auto profile = std::ranges::find(panels, "station_profile", &z13::gui::Panel::id);
  ASSERT_NE(profile, panels.end());
  ASSERT_FALSE(profile->tabs.empty());
  const auto& widgets = profile->tabs.front().widgets;
  const auto canvas = std::ranges::find(widgets, "cross_section", &z13::gui::PanelWidget::id);
  ASSERT_NE(canvas, widgets.end());
  EXPECT_EQ(canvas->polygon.size(), 4u);
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());
  EXPECT_EQ(std::ranges::find(widgets, "fit_problem", &z13::gui::PanelWidget::id), widgets.end());
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), before);
}

TEST_F(EditorDisplayTest, RouteProfileDraftUpdatesTheOverlayAndClosesWithoutEditingTheGraph) {
  const std::string discovery(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(discovery)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  const auto base_segments = GraphLayer(test_world_).segments.size();
  const auto original = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(original);

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("spine-helix"))}}));
  test_world_.Tick();
  const auto& initial = GraphLayer(test_world_).triangles;
  ASSERT_FALSE(initial.empty());
  const auto outer_y = [](const auto& triangles) {
    return std::ranges::max(triangles | std::views::transform([](const auto& triangle) {
      return std::ranges::max(triangle.vertices | std::views::transform([](const auto& vertex) {
        return vertex.y();
      }));
    }));
  };
  const float initial_y = outer_y(initial);
  const auto& initial_panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
  const auto initial_profile = std::ranges::find(initial_panels, "station_profile", &z13::gui::Panel::id);
  ASSERT_NE(initial_profile, initial_panels.end());
  ASSERT_EQ(initial_profile->tabs.size(), 2u);
  EXPECT_EQ(initial_profile->tabs.front().label, "Profile");
  EXPECT_EQ(initial_profile->tabs.back().label, "Route");
  const auto camera_button = std::ranges::find(initial_profile->widgets, "editor_camera", &z13::gui::PanelWidget::id);
  ASSERT_NE(camera_button, initial_profile->widgets.end());
  EXPECT_EQ(camera_button->label, "External view");
  const auto& initial_widgets = initial_profile->tabs.front().widgets;
  const auto shape = std::ranges::find(initial_widgets, "profile_preset", &z13::gui::PanelWidget::id);
  const auto canvas = std::ranges::find(initial_widgets, "cross_section", &z13::gui::PanelWidget::id);
  const auto nearest_node = std::ranges::find(initial_widgets, "nearest_node", &z13::gui::PanelWidget::id);
  ASSERT_NE(shape, initial_widgets.end());
  ASSERT_NE(canvas, initial_widgets.end());
  ASSERT_NE(nearest_node, initial_widgets.end());
  EXPECT_EQ(shape->current, "Original");
  EXPECT_GE(canvas->polygon.size(), 3u);
  EXPECT_GT(canvas->polygon_scale.x(), 0.f);
  EXPECT_GT(canvas->polygon_scale.y(), 0.f);

  constexpr std::int64_t kResizedWidth = 21;
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_size",
                         {{"axis", rfl::Generic(std::int64_t {0})}, {"cells", rfl::Generic(kResizedWidth)}}));
  test_world_.Tick();
  const auto& resized = GraphLayer(test_world_).triangles;
  ASSERT_FALSE(resized.empty());
  EXPECT_GT(outer_y(resized), initial_y);

  constexpr std::int64_t kSelectedLinks = 2;
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_links", {{"count", rfl::Generic(kSelectedLinks)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_preset", {{"preset", rfl::Generic(std::string("Triangle"))}}));
  test_world_.Tick();
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());
  EXPECT_EQ(GraphLayer(test_world_).segments.size(), base_segments + kMarkerSegments + kSelectedLinks);
  const auto& panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
  const auto profile_panel = std::ranges::find(panels, "station_profile", &z13::gui::Panel::id);
  ASSERT_NE(profile_panel, panels.end());
  ASSERT_FALSE(profile_panel->tabs.empty());
  const auto& widgets = profile_panel->tabs.front().widgets;
  EXPECT_NE(std::ranges::find(widgets, "apply_profile", &z13::gui::PanelWidget::id), widgets.end());
  EXPECT_EQ(std::ranges::find(widgets, "fit_problem", &z13::gui::PanelWidget::id), widgets.end());
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), original);

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_clear"));
  test_world_.Tick();
  EXPECT_TRUE(GraphLayer(test_world_).triangles.empty());
  EXPECT_EQ(GraphLayer(test_world_).segments.size(), base_segments + kMarkerSegments + kSelectedLinks);

  constexpr std::int64_t kBeyondRoute = 100;
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_links", {{"count", rfl::Generic(kBeyondRoute)}}));
  test_world_.Tick();
  EXPECT_TRUE(GraphLayer(test_world_).triangles.empty());
  EXPECT_EQ(GraphLayer(test_world_).segments.size(), base_segments + kMarkerSegments);

  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  test_world_.Tick();
  EXPECT_TRUE(GraphLayer(test_world_).triangles.empty());
  const auto after = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(after);
  EXPECT_EQ(*after, *original);
}

TEST_F(EditorDisplayTest, EscapeClosesTheProfileAndKeepsTheGraphVisible) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_load",
                         {{"name", rfl::Generic(std::string(z13::testing::kDiscoveryScene))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  test_world_.Tick();
  ASSERT_FALSE(GraphLayer(test_world_).triangles.empty());

  z13::input::KeyboardDownEvent escape;
  escape.keycode.code = z13::fbs::input::Keycode::KEY_ESCAPE;
  test_world_.EmitInput(escape);
  test_world_.Tick();
  test_world_.Tick();

  const auto world = test_world_.World();
  EXPECT_FALSE(world.has<z13::gameplay::Pause>());
  EXPECT_FALSE(world.get<z13::editor::EditorView>().open);
  EXPECT_TRUE(GraphLayer(test_world_).triangles.empty());
  EXPECT_FALSE(GraphLayer(test_world_).segments.empty());

  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  test_world_.Tick();
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());
}

TEST_F(EditorDisplayTest, ProfileInsertionKeepsTheSelectedEdgeOrder) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_load",
                         {{"name", rfl::Generic(std::string(z13::testing::kDiscoveryScene))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("bridge"))}}));
  constexpr auto kHalf = z13::gui::kProfileCanvasCoordinateScale / 2;
  const auto insert = [&](std::int64_t edge, std::int64_t x, std::int64_t y) {
    return RunCommand(test_world_, "editor_profile_vertex",
        {{"index", rfl::Generic(std::int64_t {-1})}, {"insert_after", rfl::Generic(edge)},
         {"x", rfl::Generic(x)}, {"y", rfl::Generic(y)}});
  };
  ASSERT_TRUE(insert(2, 0, kHalf));
  ASSERT_TRUE(insert(4, -kHalf, 0));
  test_world_.Tick();

  const auto& panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
  const auto profile = std::ranges::find(panels, "station_profile", &z13::gui::Panel::id);
  ASSERT_NE(profile, panels.end());
  ASSERT_FALSE(profile->tabs.empty());
  const auto& widgets = profile->tabs.front().widgets;
  const auto canvas = std::ranges::find(widgets, "cross_section", &z13::gui::PanelWidget::id);
  ASSERT_NE(canvas, widgets.end());
  ASSERT_EQ(canvas->polygon.size(), 6u);
  const Eigen::Vector2f roof_middle {0.f, canvas->polygon_scale.y() * 0.5f};
  const Eigen::Vector2f side_middle {-canvas->polygon_scale.x() * 0.5f, 0.f};
  EXPECT_EQ(canvas->polygon[3], roof_middle);
  EXPECT_EQ(canvas->polygon[5], side_middle);
}

TEST_F(EditorDisplayTest, ProfileCanvasUsesTypedMoveAndInsertRequests) {
  constexpr auto kHalfScale = z13::gui::kProfileCanvasCoordinateScale / 2;
  const auto tick_edit = [this] {
    test_world_.Tick();
    test_world_.Tick();
  };
  ASSERT_TRUE(RunCommand(test_world_, "editor_load",
                         {{"name", rfl::Generic(std::string(z13::testing::kDiscoveryScene))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", { {"id", rfl::Generic(std::string("bridge"))} }));
  test_world_.Tick();

  const auto find_canvas = [&]() -> const z13::gui::PanelWidget* {
    const auto& panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
    const auto profile = std::ranges::find(panels, "station_profile", &z13::gui::Panel::id);
    if (profile == panels.end() || profile->tabs.empty()) {
      return nullptr;
    }
    const auto& widgets = profile->tabs.front().widgets;
    const auto canvas = std::ranges::find(widgets, "cross_section", &z13::gui::PanelWidget::id);
    return canvas == widgets.end() ? nullptr : &*canvas;
  };
  const auto* canvas = find_canvas();
  ASSERT_NE(canvas, nullptr);
  ASSERT_TRUE(canvas->polygon_handler);
  EXPECT_FALSE(canvas->action.IsBound());

  canvas->polygon_handler(test_world_.World(),
                          z13::gui::PolygonVertexInsert {.after_edge = 2, .x = 0, .y = kHalfScale});
  tick_edit();
  canvas = find_canvas();
  ASSERT_NE(canvas, nullptr);
  ASSERT_EQ(canvas->polygon.size(), 5u);
  EXPECT_EQ(canvas->polygon[3].x(), 0.f);
  EXPECT_FLOAT_EQ(canvas->polygon[3].y(), canvas->polygon_scale.y() * 0.5f);

  canvas->polygon_handler(test_world_.World(), z13::gui::PolygonVertexMove {.vertex = 3, .x = 0, .y = 0});
  tick_edit();
  canvas = find_canvas();
  ASSERT_NE(canvas, nullptr);
  ASSERT_EQ(canvas->polygon.size(), 5u);
  EXPECT_EQ(canvas->polygon[3], Eigen::Vector2f::Zero());

  const std::size_t closing_edge = canvas->polygon.size() - 1;
  canvas->polygon_handler(test_world_.World(),
                          z13::gui::PolygonVertexInsert {.after_edge = static_cast<std::int64_t>(closing_edge),
                                                         .x = -kHalfScale,
                                                         .y = 0});
  tick_edit();
  canvas = find_canvas();
  ASSERT_NE(canvas, nullptr);
  ASSERT_EQ(canvas->polygon.size(), 6u);
  EXPECT_FLOAT_EQ(canvas->polygon.back().x(), -canvas->polygon_scale.x() * 0.5f);
  EXPECT_EQ(canvas->polygon.back().y(), 0.f);

  canvas->polygon_handler(test_world_.World(),
                          z13::gui::PolygonVertexInsert {.after_edge = std::nullopt, .x = 0, .y = -kHalfScale});
  tick_edit();
  canvas = find_canvas();
  ASSERT_NE(canvas, nullptr);
  ASSERT_EQ(canvas->polygon.size(), 7u);
  EXPECT_EQ(canvas->polygon.back(), Eigen::Vector2f(0.f, -canvas->polygon_scale.y() * 0.5f));
}

TEST_F(EditorDisplayTest, PrototypeAppliesATriangleAndRecordsOneEdit) {
  const std::string discovery(z13::testing::kDiscoveryScene);
  const std::string room = "spine-helix";
  ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(discovery)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  const auto initial = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(initial);
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(room)}}));
  test_world_.Tick();

  const auto find_widget = [&](std::string_view id) -> const z13::gui::PanelWidget* {
    const auto& panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
    const auto profile_panel = std::ranges::find(panels, "station_profile", &z13::gui::Panel::id);
    if (profile_panel == panels.end() || profile_panel->tabs.empty()) {
      return nullptr;
    }
    const auto& widgets = profile_panel->tabs.front().widgets;
    const auto widget = std::ranges::find(widgets, id, &z13::gui::PanelWidget::id);
    return widget == widgets.end() ? nullptr : &*widget;
  };
  const auto* width = find_widget("Width");
  const auto* width_up = find_widget("Width_1");
  ASSERT_NE(width, nullptr);
  ASSERT_NE(width_up, nullptr);
  ASSERT_TRUE(width_up->action.value);
  const int next_width = width->value + 1;
  EXPECT_EQ(std::get<std::int64_t>(*width_up->action.value), next_width);
  width_up->action.handler(test_world_.World(), width_up->action.value);
  test_world_.Tick();
  test_world_.Tick();
  EXPECT_EQ(find_widget("Width")->value, next_width);

  const auto* preset = find_widget("profile_preset");
  ASSERT_NE(preset, nullptr);
  ASSERT_TRUE(preset->action.IsBound());
  preset->action.handler(test_world_.World(),
                         z13::gui::PanelArgument {std::string("Triangle")});
  test_world_.Tick();
  test_world_.Tick();
  EXPECT_EQ(find_widget("fit_problem"), nullptr);
  const auto* apply = find_widget("apply_profile");
  ASSERT_NE(apply, nullptr);
  ASSERT_TRUE(apply->action.IsBound());
  apply->action.handler(test_world_.World(), apply->action.value);
  test_world_.Tick();
  test_world_.Tick();
  const auto changed = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(changed);
  EXPECT_NE(*changed, *initial);
  EXPECT_TRUE(GraphLayer(test_world_).triangles.empty());

  ASSERT_TRUE(RunCommand(test_world_, "editor_undo"));
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), initial);
  EXPECT_FALSE(RunCommand(test_world_, "editor_undo"));
  ASSERT_TRUE(RunCommand(test_world_, "editor_redo"));
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), changed);

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(room)}}));
  test_world_.Tick();
  const auto& reopened_panels = test_world_.World().get<z13::gui::GuiPanels>().panels;
  const auto reopened = std::ranges::find(reopened_panels, "station_profile", &z13::gui::Panel::id);
  ASSERT_NE(reopened, reopened_panels.end());
  ASSERT_FALSE(reopened->tabs.empty());
  const auto& reopened_widgets = reopened->tabs.front().widgets;
  const auto canvas = std::ranges::find(reopened_widgets, "cross_section", &z13::gui::PanelWidget::id);
  ASSERT_NE(canvas, reopened_widgets.end());
  EXPECT_EQ(canvas->polygon.size(), 3u);
}

TEST_F(EditorDisplayTest, AppliesAProfileToTwoLinksAndRestoresItOnUndoAndRedo) {
  const std::string discovery(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(discovery)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  const auto before = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(before);
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("spine-helix"))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_links", {{"count", rfl::Generic(std::int64_t {2})}}));
  constexpr auto kCanvasScale = z13::gui::kProfileCanvasCoordinateScale;
  const auto move_ceiling_corner = [&](std::int64_t index, std::int64_t x) {
    return RunCommand(test_world_, "editor_profile_vertex",
                      {{"index", rfl::Generic(index)}, {"x", rfl::Generic(x)}, {"y", rfl::Generic(kCanvasScale / 2)}});
  };
  ASSERT_TRUE(move_ceiling_corner(4, kCanvasScale / 10));
  ASSERT_TRUE(move_ceiling_corner(5, -kCanvasScale / 10));
  const auto applied = RunCommand(test_world_, "editor_profile_apply");
  ASSERT_TRUE(applied) << applied.error();
  const auto after = RunCommand(test_world_, "editor_show");
  ASSERT_TRUE(after);
  EXPECT_NE(*after, *before);
  ASSERT_TRUE(RunCommand(test_world_, "editor_undo"));
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), before);
  ASSERT_TRUE(RunCommand(test_world_, "editor_redo"));
  EXPECT_EQ(RunCommand(test_world_, "editor_show"), after);
}

TEST_F(EditorDisplayTest, PrototypeKeepsPreviewWhenVerticesCoincide) {
  const std::string discovery(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(discovery)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("spine-helix"))}}));
  // Discovery One's lower edge spans -0.3 to 0.3 in the saved profile.
  constexpr std::int64_t kBottomEdgeHalfWidth = 3 * z13::gui::kProfileCanvasCoordinateScale / 10;

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_vertex",
                         {{"index", rfl::Generic(std::int64_t {-1})}, {"x", rfl::Generic(std::int64_t {0})},
                          {"y", rfl::Generic(std::int64_t {0})}}));
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_vertex",
                         {{"index", rfl::Generic(std::int64_t {1})}, {"x", rfl::Generic(-kBottomEdgeHalfWidth)},
                          {"y", rfl::Generic(std::int64_t {-500000})}}));
  test_world_.Tick();
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_vertex",
                         {{"index", rfl::Generic(std::int64_t {1})}, {"x", rfl::Generic(kBottomEdgeHalfWidth)},
                          {"y", rfl::Generic(std::int64_t {-500000})}}));
  test_world_.Tick();
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());

  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_delete_vertex", {{"index", rfl::Generic(8)}}));
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());
}

TEST_F(EditorDisplayTest, CustomProfileAcceptsAnInteriorCanvasDrawing) {
  const std::string discovery(z13::testing::kDiscoveryScene);
  ASSERT_TRUE(RunCommand(test_world_, "editor_load", {{"name", rfl::Generic(discovery)}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  Show();
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile", {{"id", rfl::Generic(std::string("spine-helix"))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_preset", {{"preset", rfl::Generic(std::string("Custom"))}}));
  ASSERT_TRUE(RunCommand(test_world_, "editor_profile_clear"));

  const auto add_vertex = [&](std::int64_t x, std::int64_t y) {
    return RunCommand(test_world_, "editor_profile_vertex",
                      {{"index", rfl::Generic(std::int64_t {-1})}, {"x", rfl::Generic(x)}, {"y", rfl::Generic(y)}});
  };
  ASSERT_TRUE(add_vertex(-250000, -250000));
  ASSERT_TRUE(add_vertex(250000, -250000));
  ASSERT_TRUE(add_vertex(0, 250000));
  test_world_.Tick();
  EXPECT_FALSE(GraphLayer(test_world_).triangles.empty());
}

TEST_F(EditorDisplayTest, ARoomsBoxIsInTheViewAndMovingItChangesIt) {
  ASSERT_TRUE(RunCommand(test_world_, "editor_window"));
  test_world_.Tick();
  const auto before = RoomOf(test_world_, "hall").box;
  ASSERT_TRUE(before);
  EXPECT_EQ(before->size, Eigen::Vector2i(kHallWidth, kHallDepth));

  ASSERT_TRUE(RunCommand(test_world_, "editor_set_room",
                         {{"id", rfl::Generic(std::string("hall"))},
                          {"x", rfl::Generic(std::int64_t {before->origin.x()})},
                          {"y", rfl::Generic(std::int64_t {before->origin.y() + 1})},
                          {"z", rfl::Generic(std::int64_t {before->origin.z()})},
                          {"w", rfl::Generic(std::int64_t {before->size.x()})},
                          {"d", rfl::Generic(std::int64_t {before->size.y()})}}));
  test_world_.Tick();

  const auto after = RoomOf(test_world_, "hall").box;
  ASSERT_TRUE(after);
  EXPECT_EQ(after->origin.y(), before->origin.y() + 1);
  EXPECT_FALSE(RoomOf(test_world_, "corridor").box->origin == after->origin);
}

}  // namespace
}  // namespace z13::station_editor
