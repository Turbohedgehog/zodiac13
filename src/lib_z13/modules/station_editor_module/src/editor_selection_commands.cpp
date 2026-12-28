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

#include "editor_selection_commands.h"

#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include <flecs.h>

#include <lib_core/commands/command_registry.h>
#include <editor_camera/orbit_camera.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/log.h>
#include <z13/components/input/input_events.h>
#include <z13_settings/settings.h>
#include <station_graph/graph_pick.h>
#include <station_graph/graph_geometry.h>
#include <touch/touch_mapping.h>
#include <z13/components/editor/editor_camera.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/station/block_spec.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gameplay/inventory.h>
#include <z13/components/gameplay/player.h>
#include <player/gameplay_entities.h>

#include "editor_tag.h"
#include "editor_world.h"

namespace z13::station_editor {

namespace {

namespace graph = z13::editor::graph;
using z13::editor::EditorSelection;
using z13::editor::EditorTarget;

constexpr std::string_view kNodeTarget = "node";
constexpr std::string_view kEdgeTarget = "edge";
constexpr std::string_view kNothingAimedAt = "nothing is aimed at";
constexpr std::string_view kNoPlayer = "the local player is not in the world";
constexpr std::string_view kCameraOff = "the orbit camera is off (editor_camera) or has not drawn yet";
constexpr std::string_view kPickAtName = "editor_pick_at";
constexpr std::string_view kProfileCommand = "editor_profile";
constexpr std::string_view kReturnCommand = "editor_return";
// The player's forward axis in its pose (the building module aims along the same column).
constexpr int kForwardColumn = 0;

struct EditorSelectCommand {
  using Command = z13::Command<std::string,
                               "Picks the room or edge `id` (`target` is \"node\" or \"edge\"): the window shows its "
                               "properties and the graph layer highlights it.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string target;
  std::string id;
};

struct EditorPickCommand {
  using Command = z13::Command<std::string,
                               "Picks the room, or the opening, the local player's view points at. A ray that "
                               "meets nothing picks nothing.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorPickAtCommand {
  using Command = z13::Command<std::string,
                               "Picks the room, or the opening, under the pixel (x, y) of the window, seen from the "
                               "orbit camera. A ray that meets nothing picks nothing.",
                               Tags<kDebugTag, kEditorTag>>;
  int x {};
  int y {};
};

bool Exists(const graph::Graph& graph, EditorTarget target, std::string_view id) {
  return (target == EditorTarget::kRoom ? graph::FindNode(graph, id) : graph::FindEdge(graph, id)).has_value();
}

std::string Describe(const EditorSelection& selection) {
  return std::format("{} {}", selection.target == EditorTarget::kRoom ? "room" : "edge", selection.id);
}

template <class Reply>
void Select(flecs::world world, const EditorSelection& selection, Reply& reply) {
  const auto editor = LoadedEditor(world);
  if (!editor) {
    reply.Fail(editor.error());
    return;
  }
  if (!Exists(editor->get().graph(), selection.target, selection.id)) {
    reply.Fail(std::format("there is no {}", Describe(selection)));
    return;
  }
  world.get_mut<z13::editor::EditorView>().selected = selection;
  reply.Succeed(Describe(selection));
}

void SelectByName(flecs::world world, const EditorSelectCommand& request, ReplyOf<EditorSelectCommand>& reply) {
  if (request.target != kNodeTarget && request.target != kEdgeTarget) {
    reply.Fail(std::format("target must be '{}' or '{}'", kNodeTarget, kEdgeTarget));
    return;
  }
  Select(world, {.target = request.target == kNodeTarget ? EditorTarget::kRoom : EditorTarget::kEdge, .id = request.id},
         reply);
}

template <class Reply>
void PickAlongRay(flecs::world world, const graph::GraphEditor& editor, const Eigen::Vector3f& origin,
                  const Eigen::Vector3f& direction, Reply& reply, std::optional<float> ceiling_cells = std::nullopt) {
  const auto pose = GraphToWorldCells(editor.graph());
  const auto ray = GraphLocalRay(pose, {.origin = origin, .direction = direction});
  const auto pick = graph::PickAlong(editor.graph(), editor.schema(), ray.origin, ray.direction,
                                     GraphSlice(pose, ceiling_cells));
  if (!pick) {
    reply.Fail(std::string(kNothingAimedAt));
    return;
  }
  Select(world, {.target = pick->kind == graph::PickKind::kRoom ? EditorTarget::kRoom : EditorTarget::kEdge, .id = pick->id},
         reply);
}

void PickAimed(flecs::world world, ReplyOf<EditorPickCommand>& reply) {
  const auto editor = LoadedEditor(world);
  if (!editor) {
    reply.Fail(editor.error());
    return;
  }
  const auto pose = LocalPlayerPose(world);
  if (!pose) {
    reply.Fail(std::string(kNoPlayer));
    return;
  }
  const Eigen::Vector3f origin = pose->block<3, 1>(0, 3) / z13::station::kCellSize;
  const Eigen::Vector3f forward = pose->block<3, 3>(0, 0).col(kForwardColumn);
  PickAlongRay(world, editor->get(), origin, forward, reply);
}

void PickAtPixel(flecs::world world, const EditorPickAtCommand& request, ReplyOf<EditorPickAtCommand>& reply) {
  const auto editor = LoadedEditor(world);
  if (!editor) {
    reply.Fail(editor.error());
    return;
  }
  const auto& view = world.get<z13::editor::EditorCamera>();
  const auto ray = PixelRay(view, world.get<z13::EditorCameraTuning>(),
                            Eigen::Vector2f(static_cast<float>(request.x), static_cast<float>(request.y)));
  if (!ray) {
    reply.Fail(std::string(kCameraOff));
    return;
  }
  PickAlongRay(world, editor->get(), ray->origin, ray->direction, reply, view.slice_cells);
}

bool HoldsGraphTool(flecs::world world) {
  const auto* local = world.try_get<z13::gameplay::LocalPlayer>();
  if (local == nullptr || !local->id) {
    return false;
  }
  const auto player = world.lookup(z13::gameplay::PlayerEntityName(*local->id).c_str());
  const auto* active = player.is_valid() ? player.try_get<z13::inventory::ActiveItem>() : nullptr;
  if (active == nullptr) {
    return false;
  }
  const auto item = world.entity(active->item);
  const auto* kind = item.is_alive() ? item.try_get<z13::inventory::Item>() : nullptr;
  return kind != nullptr && kind->kind == z13::inventory::ItemKind::kStationGraphTool;
}

void SubmitToolCommand(flecs::world world, std::string_view command, rfl::Generic::Object arguments = {}) {
  const CommandFilter filter {.tags = {std::string(z13::editor::kEditorTagName)}};
  const auto submitted = SubmitCommand(world, filter, command, rfl::Generic(std::move(arguments)),
                                       [](CommandResult result) {
                                         if (!result) {
                                           log_error("{}", result.error());
                                         }
                                       });
  if (!submitted) {
    log_error("{}", submitted.error());
  }
}

void PickToolRoom(flecs::world world) {
  const auto editor = LoadedEditor(world);
  const auto player = LocalPlayerPose(world);
  if (!editor || !player) {
    return;
  }
  const auto& graph = editor->get().graph();
  const auto pose = GraphToWorldCells(graph);
  const Eigen::Vector3f origin = player->block<3, 1>(0, 3) / z13::station::kCellSize;
  const Eigen::Vector3f direction = player->block<3, 3>(0, 0).col(kForwardColumn);
  const auto ray = GraphLocalRay(pose, {.origin = origin, .direction = direction});
  const auto pick = graph::PickRoomAlong(graph, editor->get().schema(), ray.origin, ray.direction);
  const graph::Node* room = nullptr;
  if (pick) {
    const auto index = graph::FindNode(graph, pick->id);
    if (index) {
      room = &graph.nodes[*index];
    }
  }
  world.get_mut<z13::editor::EditorCamera>().tool_opened = true;
  auto& view = world.get_mut<z13::editor::EditorView>();
  view.open = true;
  if (!room) {
    view.selected.reset();
    return;
  }
  view.selected = EditorSelection {.target = EditorTarget::kRoom, .id = room->id};
  if (graph::CanEditRoomProfile(*room)) {
    rfl::Generic::Object arguments;
    arguments["id"] = rfl::Generic(room->id);
    SubmitToolCommand(world, kProfileCommand, std::move(arguments));
  }
}

void OnToolTouch(flecs::iter& it, size_t, const z13::input::TouchDownEvent& event,
                 const z13::TouchLayout& layout, const z13::input::TouchControls& controls) {
  auto world = it.world();
  if (controls.layer != z13::input::TouchLayer::kGraph || world.has<z13::gameplay::Pause>() || !HoldsGraphTool(world)) {
    return;
  }
  if (z13::input::touch::ControlAt(layout, controls.layer, event.position, event.screen_size) !=
      z13::input::TouchControl::kPrimary) {
    return;
  }
  if (world.get<z13::editor::EditorView>().open) {
    SubmitToolCommand(world, kReturnCommand);
  } else {
    PickToolRoom(world);
  }
}

// A miss leaves the selection as it was.
void OnClick(flecs::iter& it, size_t, const z13::input::MouseButtonDownEvent& event, const z13::editor::EditorCamera& view) {
  if (it.world().has<z13::gameplay::Pause>() || event.button != z13::fbs::input::Keycode::MOUSE_BUTTON_LEFT) {
    return;
  }
  if (view.active) {
    SubmitPixelPick(it.world(), {event.pos.x, event.pos.y});
  } else if (!it.world().get<z13::editor::EditorView>().open && HoldsGraphTool(it.world())) {
    PickToolRoom(it.world());
  }
}

}  // namespace

void SubmitPixelPick(flecs::world world, const Eigen::Vector2i& pixel) {
  rfl::Generic::Object arguments;
  arguments["x"] = rfl::Generic(pixel.x());
  arguments["y"] = rfl::Generic(pixel.y());
  const auto submitted = SubmitCommand(world, {.tags = {std::string(z13::editor::kEditorTagName)}}, kPickAtName,
                                       rfl::Generic(std::move(arguments)), [](CommandResult) {});
  if (!submitted) {
    log_error("{}", submitted.error());
  }
}

void RegisterEditorSelectionComponents(flecs::world world) {
  flecs_tools::RegisterComponents<EditorSelectCommand, EditorPickCommand, EditorPickAtCommand>(world);
}

void RegisterEditorSelectionSystems(flecs::world world) {
  const auto writes = [](auto& builder) { builder.template write<z13::editor::EditorView>(); };
  CommandSystem<EditorSelectCommand>(
      world, "EditorCommands::Select", writes,
      [](flecs::iter& it, size_t, const EditorSelectCommand& request, ReplyOf<EditorSelectCommand>& reply) {
        SelectByName(it.world(), request, reply);
      });
  CommandSystem<EditorPickCommand>(
      world, "EditorCommands::Pick", writes,
      [](flecs::iter& it, size_t, const EditorPickCommand&, ReplyOf<EditorPickCommand>& reply) {
        PickAimed(it.world(), reply);
      });
  CommandSystem<EditorPickAtCommand>(
      world, "EditorCommands::PickAt", writes,
      [](flecs::iter& it, size_t, const EditorPickAtCommand& request, ReplyOf<EditorPickAtCommand>& reply) {
        PickAtPixel(it.world(), request, reply);
      });
  world.observer<const z13::input::MouseButtonDownEvent, const z13::editor::EditorCamera>("EditorSelection::OnClick")
      .event<z13::input::SystemInputEventType>()
      .each(OnClick);
  world.observer<const z13::input::TouchDownEvent, const z13::TouchLayout,
                 const z13::input::TouchControls>("EditorSelection::OnToolTouch")
      .event<z13::input::SystemInputEventType>()
      .each(OnToolTouch);
}

}  // namespace z13::station_editor
