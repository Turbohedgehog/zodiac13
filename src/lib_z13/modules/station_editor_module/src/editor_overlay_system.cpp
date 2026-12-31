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

#include "editor_overlay_system.h"

#include <algorithm>
#include <memory>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <flecs.h>

#include <lib_core/state/state_markers.h>
#include <lib_core/time/simulation_clock.h>
#include <lib_core/utils/asset_source.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/world/lifecycle.h>
#include <player/gameplay_entities.h>
#include <primitives/palette.h>
#include <station_graph/graph_assets.h>
#include <station_graph/graph_preview.h>
#include <station_graph/graph_json.h>
#include <station_graph/graph_diagnosis.h>
#include <station_graph/graph_editor.h>
#include <station_graph/graph_drag.h>
#include <station_graph/graph_geometry.h>
#include <station_graph/property_schema.h>
#include <z13/components/editor/editor_drag.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gameplay/inventory.h>
#include <z13/components/gameplay/net.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/station/overlay_layers.h>
#include <z13/components/station/block_spec.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/spawn_stamp.h>
#include <z13/components/station/station_mode.h>

#include "editor_cache.h"
#include "editor_graph.h"
#include "editor_tag.h"
#include "editor_world.h"

namespace z13::station_editor {

namespace {

namespace graph = z13::editor::graph;
using z13::editor::EditorTarget;
using z13::station::OverlayLayers;

constexpr std::string_view kKindProperty = "kind";

constexpr z13::Rgba kProfileTint {90, 195, 255, 92};
constexpr z13::Rgba kProfileWindowTint {175, 245, 255, 42};
constexpr z13::Rgba kProfileRouteColor {90, 195, 255, 255};
constexpr z13::Rgba kNearestProfileNodeColor {255, 110, 235, 255};
constexpr z13::Rgba kRoomColor {120, 170, 255, 255};
constexpr z13::Rgba kGravityRouteColor {128, 240, 175, 255};
constexpr z13::Rgba kDoorColor {90, 220, 110, 255};
constexpr z13::Rgba kWindowColor {110, 220, 230, 255};
constexpr z13::Rgba kPassageColor {240, 220, 70, 255};
constexpr z13::Rgba kUnknownKindColor {220, 70, 60, 255};
constexpr z13::Rgba kSelectedColor {255, 255, 255, 255};
constexpr z13::Rgba kProblemColor {255, 60, 60, 255};
constexpr z13::Rgba kDragColor {255, 160, 40, 255};
constexpr z13::Rgba kNodeMarkerColor {255, 255, 255, 255};
constexpr z13::Rgba kLinkColor {255, 180, 65, 255};

struct KindColor {
  std::string_view kind;
  z13::Rgba color;
};

// The schema's enumerators of an edge's kind (fbs/station_properties.fbs).
constexpr std::array kKindColors {KindColor {"Door", kDoorColor}, KindColor {"Window", kWindowColor},
                                  KindColor {"Passage", kPassageColor}};

void AddBox(z13::station::OverlayLayer& layer, const graph::CellBox& cells, const z13::Rgba& color,
            const Eigen::Isometry3f& pose) {
  const Eigen::AlignedBox3f box(cells.min.cast<float>(), (cells.min + cells.extent).cast<float>());
  constexpr std::array kAxisBits {1, 2, 4};
  constexpr int kBoxCorners = 8;
  for (int corner = 0; corner < kBoxCorners; ++corner) {
    for (const int axis : kAxisBits) {
      if ((corner & axis) == 0) {
        layer.segments.push_back({.a = pose * box.corner(static_cast<Eigen::AlignedBox3f::CornerType>(corner)),
                                  .b = pose * box.corner(static_cast<Eigen::AlignedBox3f::CornerType>(corner | axis)),
                                  .color = color});
      }
    }
  }
}

z13::Rgba ColorOfKind(const graph::Edge& edge, const graph::PropertySchema& schema) {
  const graph::PropertyMap values = graph::WithDefaults(schema.edge, edge.properties);
  const auto kind = values.find(std::string(kKindProperty));
  if (kind == values.end() || !std::holds_alternative<std::string>(kind->second)) {
    return kUnknownKindColor;
  }
  const auto color = std::ranges::find(kKindColors, std::get<std::string>(kind->second), &KindColor::kind);
  return color != kKindColors.end() ? color->color : kUnknownKindColor;
}

Eigen::Vector3f NodeCenter(const graph::Node& node, const graph::PropertySchema& schema) {
  const graph::CellBox box = graph::CellsOfRoom(node, schema);
  return box.min.cast<float>() + box.extent.cast<float>() * 0.5f;
}

void AddNodeMarker(z13::station::OverlayLayer& layer, const Eigen::Vector3f& center,
                   const Eigen::Isometry3f& pose, const z13::Rgba& color) {
  constexpr float kRadius = 1.5f;
  for (int axis = 0; axis < 3; ++axis) {
    const int next = (axis + 1) % 3;
    for (const float sign : {-1.f, 1.f}) {
      for (const float next_sign : {-1.f, 1.f}) {
        const Eigen::Vector3f a = center + sign * kRadius * Eigen::Vector3f::Unit(axis);
        const Eigen::Vector3f b = center + next_sign * kRadius * Eigen::Vector3f::Unit(next);
        layer.segments.push_back({.a = pose * a, .b = pose * b, .color = color});
      }
    }
  }
}

void AddRoutePreview(flecs::world world, z13::station::OverlayLayer& layer, const graph::Graph& graph,
                     const Eigen::Isometry3f& pose) {
  const auto has_gravity_route = [](const graph::Node& room) {
    return room.features && room.features->gravity_route.has_value();
  };
  if (graph.routes.empty() && std::ranges::none_of(graph.nodes, has_gravity_route)) {
    return;
  }
  const z13::ImmediateScope immediate(world);
  const auto request = world.entity().set(graph::GraphPreview {.graph = graph});
  world.event<graph::GraphPreview>().id<graph::GraphPreview>().entity(request).emit();
  const auto& preview = request.get<graph::GraphPreview>();
  for (const auto& segment : preview.segments) {
    layer.segments.push_back({.a = pose * segment.a, .b = pose * segment.b, .color = kRoomColor});
  }
  for (const auto& segment : preview.gravity_arrows) {
    layer.segments.push_back({.a = pose * segment.a, .b = pose * segment.b, .color = kGravityRouteColor});
  }
  request.destruct();
}

void Fill(flecs::world world, z13::station::OverlayLayer& layer, const graph::GraphEditor& editor,
          const std::optional<z13::editor::EditorSelection>& selected, const z13::editor::EditorDrag& drag) {
  const graph::Graph& graph = editor.graph();
  const graph::PropertySchema& schema = editor.schema();
  layer.boxes.clear();
  layer.segments.clear();
  const auto pose = GraphToWorldCells(graph);
  const std::vector<graph::Problem> problems = graph::Problems(graph, schema);
  const auto has_problem = [&problems](const std::string& room) {
    return std::ranges::any_of(problems, [&room](const graph::Problem& problem) {
      return std::ranges::find(problem.rooms, room) != problem.rooms.end();
    });
  };
  for (const graph::Node& node : graph.nodes) {
    const bool picked = selected && selected->target == EditorTarget::kRoom && selected->id == node.id;
    const z13::Rgba& color = picked ? kSelectedColor : has_problem(node.id) ? kProblemColor : kRoomColor;
    AddBox(layer, graph::CellsOfRoom(node, schema), color, pose);
    AddNodeMarker(layer, NodeCenter(node, schema), pose, picked ? kSelectedColor : kNodeMarkerColor);
  }
  for (const graph::Edge& edge : graph.edges) {
    const auto from = graph::FindNode(graph, edge.from);
    const auto to = graph::FindNode(graph, edge.to);
    if (from && to) {
      layer.segments.push_back({.a = pose * NodeCenter(graph.nodes[*from], schema),
                                .b = pose * NodeCenter(graph.nodes[*to], schema),
                                .color = selected && selected->target == EditorTarget::kEdge && selected->id == edge.id
                                             ? kSelectedColor : kLinkColor});
    }
    const auto wall = from && to ? graph::SharedWall(graph.nodes[*from], graph.nodes[*to], schema) : std::nullopt;
    if (wall) {
      const bool picked = selected && selected->target == EditorTarget::kEdge && selected->id == edge.id;
      AddBox(layer, *wall, picked ? kSelectedColor : ColorOfKind(edge, schema), pose);
    }
  }
  AddRoutePreview(world, layer, graph, pose);
  const auto topology = graph::BuildDisplayTopology(graph);
  // Display nodes use graph-local meters, while overlay coordinates use cells.
  const auto display_position = [&](std::string_view id) -> std::optional<Eigen::Vector3f> {
    const auto found = std::ranges::find(topology.nodes, id, &graph::DisplayNode::id);
    if (found == topology.nodes.end()) {
      return std::nullopt;
    }
    return Eigen::Vector3f {static_cast<float>(found->position[0] / z13::station::kCellSize),
                             static_cast<float>(found->position[1] / z13::station::kCellSize),
                             static_cast<float>(found->position[2] / z13::station::kCellSize)};
  };
  const auto position = [&](std::string_view id) -> std::optional<Eigen::Vector3f> {
    if (const auto node = graph::FindNode(graph, id)) {
      return NodeCenter(graph.nodes[*node], schema);
    }
    return display_position(id);
  };
  for (const auto& node : topology.nodes) {
    if (const auto center = display_position(node.id)) {
      AddNodeMarker(layer, *center, pose, kNodeMarkerColor);
    }
  }
  for (const auto& edge : topology.edges) {
    const auto from = position(edge.from);
    const auto to = position(edge.to);
    if (from && to) {
      const Eigen::Vector3f a = pose * *from;
      const Eigen::Vector3f b = pose * *to;
      layer.segments.push_back({.a = a, .b = b, .color = kLinkColor});
    }
  }
  if (const auto moved = drag.active ? graph::FindNode(graph, drag.room) : std::nullopt) {
    graph::Node preview = graph.nodes[*moved];
    preview.box = graph::Dragged(preview.box, {drag.low_follows, drag.high_follows}, drag.offset_cells);
    AddBox(layer, graph::CellsOfRoom(preview, schema), kDragColor, pose);
  }
  layer.label = std::format("Station graph: {} rooms, {} edges, {} problems", graph.nodes.size(), graph.edges.size(),
                            problems.size());
}

void UpdateGraphTool(flecs::world world, EditorGraph& graph, OverlayLayers& layers) {
  bool equipped = false;
  const auto* local = world.try_get<z13::gameplay::LocalPlayer>();
  if (world.has<z13::gameplay::Gameplay>() && local && local->id) {
    const auto player = world.lookup(z13::gameplay::PlayerEntityName(*local->id).c_str());
    if (player.is_valid()) {
      if (const auto* active = player.try_get<z13::inventory::ActiveItem>()) {
        const auto item = world.entity(active->item);
        const auto* kind = item.is_alive() ? item.try_get<z13::inventory::Item>() : nullptr;
        equipped = kind && kind->kind == z13::inventory::ItemKind::kStationGraphTool;
      }
    }
  }
  const auto* scene = world.try_get<z13::station::StationGraphIdentity>();
  if (equipped && graph.tool_owns_overlay && (!scene || scene->name.empty() || graph.source_name != scene->name)) {
    if (layers.IsShown(std::string(kGraphLayerName))) {
      layers.shown = std::move(graph.previous_overlay);
    }
    graph.tool_owns_overlay = false;
    graph.tool_equipped = false;
    graph.previous_overlay.reset();
  }
  if (equipped && graph.tool_owns_overlay && !layers.IsShown(std::string(kGraphLayerName))) {
    graph.tool_owns_overlay = false;
    graph.previous_overlay.reset();
  }
  if (equipped && (!scene || scene->name.empty())) {
    return;
  }
  if (equipped == graph.tool_equipped) {
    return;
  }
  graph.tool_equipped = equipped;
  if (!equipped) {
    if (graph.tool_owns_overlay && layers.IsShown(std::string(kGraphLayerName))) {
      layers.shown = std::move(graph.previous_overlay);
    }
    graph.tool_owns_overlay = false;
    graph.previous_overlay.reset();
    return;
  }
  if (graph.editor && (!scene || scene->name.empty() || graph.source_name != scene->name)) {
    return;
  }
  if (!graph.editor) {
    const auto* assets = world.try_get<z13::Assets>();
    if (scene && !scene->name.empty() && assets) {
      auto schema = z13::editor::graph::StationPropertySchema();
      auto loaded = assets->source.ReadAsset(z13::editor::graph::GraphFile(scene->name))
                        .and_then([](const std::string& json) { return z13::editor::graph::ParseGraph(json); });
      if (schema && loaded) {
        graph.editor.emplace(std::move(*loaded), std::move(*schema));
        ++graph.revision;
        graph.applied_grid = 0;
        graph.live_profile_edits = false;
        graph.source_name = scene->name;
      }
    }
  }
  if (graph.editor && !layers.IsShown(std::string(kGraphLayerName)) && layers.Find(std::string(kGraphLayerName))) {
    graph.previous_overlay = layers.shown;
    graph.tool_owns_overlay = true;
    layers.shown = std::string(kGraphLayerName);
  }
}

struct OverlayCache {
  bool valid {};
  std::uint64_t revision {};
  std::uint64_t restores {};
  std::optional<z13::editor::EditorSelection> selection;
  z13::editor::EditorDrag drag;
  std::size_t boxes {};
  std::size_t segments {};
  std::size_t triangles {};
  bool window_open {};
};

bool SamePreview(const z13::editor::EditorDrag& a, const z13::editor::EditorDrag& b) {
  if (a.active != b.active) {
    return false;
  }
  return !a.active || (a.room == b.room && (a.low_follows.array() == b.low_follows.array()).all() &&
                       (a.high_follows.array() == b.high_follows.array()).all() &&
                       (a.offset_cells.array() == b.offset_cells.array()).all());
}

void RegisterSystems(flecs::world world) {
  world.system<EditorGraph, OverlayLayers>("EditorGraphTool::Update")
      .kind(flecs::PreFrame)
      .read<z13::gameplay::LocalPlayer>()
      .read<z13::inventory::ActiveItem>()
      .read<z13::inventory::Item>()
      .each([](flecs::iter& it, size_t, EditorGraph& graph, OverlayLayers& layers) {
        UpdateGraphTool(it.world(), graph, layers);
      });
  // station_module makes the layers; without it (a headless world of the editor alone) there is nothing to fill.
  if (auto* layers = world.try_get_mut<OverlayLayers>()) {
    layers->layers.push_back({.name = std::string(kGraphLayerName)});
  }
  const auto cache = std::make_shared<OverlayCache>();
  world.system<OverlayLayers, const EditorGraph, const z13::editor::EditorView, const z13::editor::EditorDrag>(
           "EditorOverlaySystem::Update")
      .kind(flecs::PreFrame)  // a frame phase: the editor works in the menu and on pause as well
      .immediate()
      .read<building::primitives::BlockPalette>()
      .each([cache](flecs::iter& it, size_t, OverlayLayers& layers, const EditorGraph& graph, const z13::editor::EditorView& view,
               const z13::editor::EditorDrag& drag) {
        z13::station::OverlayLayer* layer = layers.Find(std::string(kGraphLayerName));
        if (layer == nullptr) {
          cache->valid = false;
          return;
        }
        if (!layers.IsShown(layer->name) || !graph.editor) {
          if (cache->valid || !layer->boxes.empty() || !layer->segments.empty() || !layer->triangles.empty() || !layer->label.empty()) {
            *layer = {.name = layer->name};
          }
          cache->valid = false;
          return;
        }
        const auto restores = RestoreCount(it.world());
        if (cache->valid && cache->revision == graph.revision && cache->restores == restores &&
            cache->selection == view.selected && cache->window_open == view.open && SamePreview(cache->drag, drag) &&
            cache->boxes == layer->boxes.size() && cache->segments == layer->segments.size() &&
            cache->triangles == layer->triangles.size()) {
          return;
        }
        Fill(it.world(), *layer, *graph.editor, view.selected, drag);
        layer->triangles.clear();
        if (view.open && graph.profile_draft) {
          const auto pose = GraphToWorldCells(graph.editor->graph());
          const auto& draft = *graph.profile_draft;
          const auto& route = draft.selected_route_cells;
          for (std::size_t i = 1; i < route.size(); ++i) {
            layer->segments.push_back({.a = pose * route[i - 1], .b = pose * route[i], .color = kProfileRouteColor});
          }
          AddNodeMarker(*layer, draft.nearest_node_cells, pose, kNearestProfileNodeColor);
          if (draft.gravity_changed && draft.node_gravity) {
            const Eigen::Vector3f start = pose * draft.nearest_node_cells;
            constexpr float kArrowCellsPerAcceleration = 0.3f;
            const Eigen::Vector3f end = start + draft.node_gravity->cast<float>() * kArrowCellsPerAcceleration;
            layer->segments.push_back({.a = start, .b = end, .color = kNearestProfileNodeColor});
          }
          if (draft.preview.faces) {
            for (const auto& face : *draft.preview.faces) {
              layer->triangles.push_back({.vertices = {pose * face[0].cast<float>(), pose * face[1].cast<float>(),
                                                       pose * face[2].cast<float>()},
                                          .color = kProfileTint});
            }
            for (const auto& face : draft.preview.windows) {
              layer->triangles.push_back({.vertices = {pose * face[0].cast<float>(), pose * face[1].cast<float>(),
                                                       pose * face[2].cast<float>()},
                                          .color = kProfileWindowTint});
            }
          }
        }
        cache->valid = true;
        cache->revision = graph.revision;
        cache->restores = restores;
        cache->selection = view.selected;
        cache->drag = drag;
        cache->boxes = layer->boxes.size();
        cache->segments = layer->segments.size();
        cache->triangles = layer->triangles.size();
        cache->window_open = view.open;
      });
}

}  // namespace

void EditorOverlaySystem::Register(flecs::world& world) {
  z13::OnInitSystems(world, RegisterSystems);
}

}  // namespace z13::station_editor
