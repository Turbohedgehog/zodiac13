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

#include "editor_view_system.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <variant>

#include <flecs.h>

#include <lib_core/state/world_state.h>
#include <lib_core/world/lifecycle.h>
#include <station_graph/graph_diagnosis.h>
#include <station_graph/graph_editor.h>
#include <z13/components/editor/editor_camera.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/gui/gui_panels.h>
#include <z13/components/station/overlay_layers.h>

#include "editor_cache.h"
#include "editor_graph.h"
#include "editor_panel.h"
#include "editor_tag.h"

namespace z13::station_editor {

namespace {

namespace graph = z13::editor::graph;
using z13::editor::EditorItemView;
using z13::editor::EditorPropertyKind;
using z13::editor::EditorPropertyView;
using z13::editor::EditorView;

EditorPropertyKind KindOf(graph::PropertyKind kind) {
  switch (kind) {
    case graph::PropertyKind::kInt:
      return EditorPropertyKind::kInt;
    case graph::PropertyKind::kBool:
      return EditorPropertyKind::kBool;
    case graph::PropertyKind::kEnum:
      return EditorPropertyKind::kEnum;
  }
  return EditorPropertyKind::kInt;
}

std::string TextOf(const graph::PropertyValue& value) {
  struct Text {
    std::string operator()(bool flag) const { return flag ? "true" : "false"; }
    std::string operator()(int number) const { return std::to_string(number); }
    std::string operator()(const std::string& name) const { return name; }
  };
  return std::visit(Text {}, value);
}

std::vector<EditorPropertyView> PropertiesOf(const graph::PropertySpecs& specs, const graph::PropertyMap& given) {
  const graph::PropertyMap values = graph::WithDefaults(specs, given);
  std::vector<EditorPropertyView> properties;
  for (const auto& [name, spec] : specs) {
    properties.push_back({.name = name,
                          .title = spec.title,
                          .unit = spec.unit,
                          .kind = KindOf(spec.kind),
                          .min = spec.min,
                          .max = spec.max,
                          .values = spec.values,
                          .value = TextOf(values.at(name))});
  }
  return properties;
}

EditorView ViewOf(const graph::GraphEditor& editor, bool open) {
  const graph::Graph& graph = editor.graph();
  const graph::PropertySchema& schema = editor.schema();
  EditorView view {.open = open, .loaded = true, .problems = graph::Diagnose(graph, schema)};
  for (const graph::Node& node : graph.nodes) {
    std::array<int, 3> gravity {0, 0, -981};
    if (const auto frame = std::ranges::find(graph.frames, node.frame, &graph::GraphFrame::id);
        frame != graph.frames.end()) {
      for (int axis = 0; axis < 3; ++axis) {
        gravity[axis] = static_cast<int>(std::lround(frame->gravity[axis] * 100.));
      }
    }
    view.rooms.push_back({.id = node.id,
                          .label = node.name.empty() ? node.id : node.name,
                          .detail = std::format("at {}, {}, {}; {} x {} cells", node.box.origin.x(), node.box.origin.y(),
                                                node.box.origin.z(), node.box.size.x(), node.box.size.y()),
                          .box = z13::editor::EditorBox {.origin = node.box.origin, .size = node.box.size},
                          .properties = PropertiesOf(schema.node, node.properties),
                          .gravity = gravity, .frame = node.frame, .section = node.section,
                          .has_route_profile = node.features && node.features->gravity_route &&
                                               node.features->gravity_route->profile.has_value()});
  }
  for (const graph::Edge& edge : graph.edges) {
    view.edges.push_back({.id = edge.id,
                          .label = std::format("{}: {} - {}", edge.id, edge.from, edge.to),
                          .properties = PropertiesOf(schema.edge, edge.properties)});
  }
  return view;
}

void PublishPanel(z13::gui::GuiPanels& panels, z13::gui::Panel panel) {
  const auto known = std::ranges::find(panels.panels, panel.id, &z13::gui::Panel::id);
  if (known != panels.panels.end()) {
    *known = std::move(panel);
  } else {
    panels.panels.push_back(std::move(panel));
  }
}

void ClosePanel(z13::gui::GuiPanels& panels, std::string_view id) {
  const auto found = std::ranges::find(panels.panels, id, &z13::gui::Panel::id);
  if (found != panels.panels.end()) {
    found->open = false;
  }
}

struct ViewCache {
  bool valid {};
  std::uint64_t revision {};
  std::uint64_t restores {};
  std::optional<z13::editor::EditorSelection> selection;
  bool camera_on {};
  bool graph_shown {};
};

void RegisterSystems(flecs::world world) {
  const auto cache = std::make_shared<ViewCache>();
  world.system<EditorView, const EditorGraph, z13::gui::GuiPanels*, const z13::editor::EditorCamera*, const z13::station::OverlayLayers*>(
           "EditorViewSystem::Update")
      .kind(flecs::PreFrame)
      .each([cache](flecs::iter& it, size_t, EditorView& view, const EditorGraph& graph, z13::gui::GuiPanels* panels,
               const z13::editor::EditorCamera* camera, const z13::station::OverlayLayers* layers) {
        if (!view.open) {
          cache->valid = false;
          if (panels) {
            ClosePanel(*panels, kEditorPanelId);
            ClosePanel(*panels, kProfilePanelId);
          }
          return;
        }
        const auto restores = RestoreCount(it.world());
        const bool camera_on = camera && camera->active;
        const bool graph_shown = layers && layers->IsShown(std::string(kGraphLayerName));
        const bool rebuild_view = !cache->valid || cache->revision != graph.revision ||
                                  cache->restores != restores || view.loaded != graph.editor.has_value();
        if (rebuild_view) {
          auto selected = std::move(view.selected);
          view = graph.editor ? ViewOf(*graph.editor, true) : EditorView {.open = true};
          view.selected = std::move(selected);
        }
        view.camera_on = camera_on;
        const bool changed = rebuild_view || cache->selection != view.selected || cache->camera_on != camera_on ||
                             cache->graph_shown != graph_shown;
        if (!panels) {
          cache->valid = false;
          return;
        }
        const auto shown = std::ranges::find(panels->panels, kEditorPanelId, &z13::gui::Panel::id);
        if (changed || shown == panels->panels.end() || !shown->open) {
          PublishPanel(*panels, BuildEditorPanel(view, graph_shown));
          if (graph.profile_draft) {
            PublishPanel(*panels, BuildProfilePanel(*graph.profile_draft));
          } else {
            ClosePanel(*panels, kProfilePanelId);
          }
        }
        cache->valid = true;
        cache->revision = graph.revision;
        cache->restores = restores;
        cache->selection = view.selected;
        cache->camera_on = camera_on;
        cache->graph_shown = graph_shown;
      });
}

}  // namespace

void EditorViewSystem::Register(flecs::world& world) {
  z13::OnRegisterComponents(world, [](flecs::world& w) {
    flecs_tools::RegisterComponent<EditorView>(w);
    flecs_tools::RegisterComponent<z13::gui::GuiPanels>(w);
  });
  z13::OnInitSystems(world, [](flecs::world& w) {
    w.set(EditorView {});
    if (!w.has<z13::gui::GuiPanels>()) {
      w.set(z13::gui::GuiPanels {});
    }
    RegisterSystems(w);
  });
}

}  // namespace z13::station_editor
