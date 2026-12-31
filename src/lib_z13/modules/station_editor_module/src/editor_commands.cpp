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

#include "editor_commands.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <lib_core/commands/command_registry.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/asset_source.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/utils/status.h>
#include <primitives/station_assets.h>
#include <z13/components/editor/editor_camera.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gui/gui_panels.h>
#include <z13/components/station/block_spec.h>
#include <z13/components/station/grid.h>
#include <z13/components/station/overlay_layers.h>
#include <z13/components/station/station_mode.h>
#include <station_graph/graph_assets.h>
#include <station_graph/graph_diagnosis.h>
#include <station_graph/graph_editor.h>
#include <station_graph/graph_geometry.h>
#include <station_graph/graph_json.h>
#include <station_graph/graph_scene_edit.h>
#include <station_graph/property_schema.h>

#include "editor_camera_system.h"
#include "editor_graph.h"
#include "editor_tag.h"
#include "editor_world.h"
#include "scene_reload.h"

namespace z13::station_editor {

namespace {

namespace graph = z13::editor::graph;

constexpr std::string_view kNodeTarget = "node";
constexpr std::string_view kEdgeTarget = "edge";

struct EditorLoadCommand {
  using Command = z13::Command<std::string,
                               "Loads the station graph `name` (assets/station/graph/<name>.json) and the property "
                               "schema, and starts its history. Answers the counts of rooms and edges.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string name;
};

struct EditorShowCommand {
  using Command = z13::Command<std::string, "Answers the graph being edited as its file's JSON.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorSaveCommand {
  using Command = z13::Command<std::string,
                               "Writes the graph being edited to the file `path` (a path on this machine, not an "
                               "asset). The blueprint comes from running the pipeline on that file.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string path;
};

struct EditorSetRoomCommand {
  using Command = z13::Command<std::string,
                               "Adds the room `id` with its box in cells, the wall ring included: lowest corner "
                               "(x, y, z), w by d across; one that exists is moved and resized instead. Rooms that "
                               "meet share one wall cell line.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
  int x {};
  int y {};
  int z {};
  int w {};
  int d {};
};

struct EditorRemoveRoomCommand {
  using Command = z13::Command<std::string, "Removes the room `id` and the edges that end in it.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
};

struct EditorAddEdgeCommand {
  using Command = z13::Command<std::string, "Adds the edge `id`: an opening between the rooms `from` and `to`.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
  std::string from;
  std::string to;
};

struct EditorRemoveEdgeCommand {
  using Command = z13::Command<std::string, "Removes the edge `id`.", Tags<kDebugTag, kEditorTag>>;
  std::string id;
};

struct EditorSetSectionCommand {
  using Command = z13::Command<std::string, "Sets the draft cross-section preset for a room.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
  std::string section;
};

struct EditorProfileCommand {
  using Command = z13::Command<std::string, "Opens a route profile draft for a room; an empty id closes it.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
};

struct ProfileDraftInfo {
  std::string room_id;
  std::string start;
  int link_count {};
  std::vector<graph::RouteLink> choices;
  std::vector<graph::ProfileCoordinates> vertices;
  double width_m {};
  double height_m {};
  std::string preview_error;
  std::string apply_error;
};

struct EditorProfileGetCommand {
  using Command = z13::Command<ProfileDraftInfo,
                               "Reads the open draft's contour as ordered [x, y] pairs in profile canvas coordinates, "
                               "dimensions in meters, route selection, and preview and Apply errors.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorProfileSetCommand {
  using Command = z13::Command<std::string,
                               "Replaces the open draft's entire contour with ordered [x, y] pairs in profile canvas "
                               "coordinates. Optional width_m and height_m override dimensions in meters. "
                               "Updates the preview without applying the draft.",
                               Tags<kDebugTag, kEditorTag>>;
  std::vector<graph::ProfileCoordinates> vertices;
  std::optional<double> width_m;
  std::optional<double> height_m;
};

struct EditorProfileSizeCommand {
  using Command = z13::Command<std::string, "Sets one draft profile dimension in cells (axis 0 width, 1 height).",
                               Tags<kDebugTag, kEditorTag>>;
  int axis {};
  int cells {};
};

struct EditorProfileStartCommand {
  using Command = z13::Command<std::string, "Sets the first node of the draft corridor.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
};

struct EditorProfileLinksCommand {
  using Command = z13::Command<std::string, "Sets the number of route links in the draft corridor.",
                               Tags<kDebugTag, kEditorTag>>;
  int count {};
};

struct EditorProfileBranchCommand {
  using Command = z13::Command<std::string, "Chooses an outgoing link at a branch in the draft corridor.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string from;
  std::string to;
};

struct EditorProfilePresetCommand {
  using Command = z13::Command<std::string, "Sets the template of the draft corridor profile.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string preset;
};

struct EditorProfileVertexCommand {
  using Command = z13::Command<std::string, "Adds a profile vertex or moves an existing vertex.",
                               Tags<kDebugTag, kEditorTag>>;
  std::int64_t index {};
  std::int64_t x {};
  std::int64_t y {};
  std::optional<std::int64_t> insert_after;
};

struct EditorProfileDeleteVertexCommand {
  using Command = z13::Command<std::string, "Deletes a profile vertex.", Tags<kDebugTag, kEditorTag>>;
  int index {};
};

struct EditorProfileClearCommand {
  using Command = z13::Command<std::string, "Clears the custom profile contour.", Tags<kDebugTag, kEditorTag>>;
};

struct EditorProfileApplyCommand {
  using Command = z13::Command<std::string, "Applies the open profile draft like the Apply button. On failure, "
                                            "returns the error and keeps the draft open.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorProfileGravityCommand {
  using Command = z13::Command<std::string, "Sets a gravity component in the open profile draft in m/s².",
                               Tags<kDebugTag, kEditorTag>>;
  int axis {};
  double value {};
};

struct EditorSetGravityCommand {
  using Command = z13::Command<std::string, "Sets a shared frame gravity component in m/s² for room id.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string id;
  int axis {};
  double value {};
};

struct EditorSetPropertyCommand {
  using Command = z13::Command<std::string,
                               "Sets the property `name` of the room or edge `id` (`target` is \"node\" or "
                               "\"edge\") to `value` (\"true\", \"14\", an enum's name); a value outside the schema is "
                               "refused with the allowed ones.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string target;
  std::string id;
  std::string name;
  std::string value;
};

struct EditorReloadSceneCommand {
  using Command = z13::Command<std::string,
                               "Builds the station scene `scene` (assets/station/blueprints/<scene>.json) again from "
                               "its file, as the pipeline wrote it, and puts the local player back where it stood. "
                               "An empty `scene` takes the current one. Station mode only.",
                               Tags<kDebugTag, kEditorTag>>;
  std::string scene;
};

struct EditorApplyGraphCommand {
  using Command = z13::Command<std::string,
                               "Replaces the current offline station's geometry with the loaded graph and applies "
                               "subsequent edits to that scene.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorGraphOverlayCommand {
  using Command = z13::Command<std::string, "Shows or hides the station graph overlay.", Tags<kDebugTag, kEditorTag>>;
};

struct EditorReturnCommand {
  using Command = z13::Command<std::string, "Closes the station editor and returns to the player's camera.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorWindowCommand {
  using Command = z13::Command<std::string, "Opens the editor's window, or closes it when it is open.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorUndoCommand {
  using Command = z13::Command<std::string, "Takes back the last edit.", Tags<kDebugTag, kEditorTag>>;
};

struct EditorRedoCommand {
  using Command = z13::Command<std::string, "Repeats the edit the last undo took back.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorDiagnoseCommand {
  using Command = z13::Command<std::vector<std::string>,
                               "Lists what keeps the graph from being built, one line each; empty when nothing does.",
                               Tags<kDebugTag, kEditorTag>>;
};

std::string SummaryOf(const graph::Graph& graph) {
  return std::format("{} rooms, {} edges", graph.nodes.size(), graph.edges.size());
}

z13::Status RequestGraphEdit(flecs::world world, graph::GraphSceneEdit edit) {
  const z13::ImmediateScope immediate(world);
  const auto request = world.entity().set(std::move(edit));
  world.event<graph::GraphSceneEdit>().id<graph::GraphSceneEdit>().entity(request).emit();
  z13::Status result = std::move(request.get_mut<graph::GraphSceneEdit>().result);
  request.destruct();
  return result;
}

z13::Status ApplyGraph(flecs::world world, const graph::GraphEditor& editor,
                       std::optional<graph::Graph> previous = std::nullopt,
                       std::optional<std::string> live_profile_scene = std::nullopt) {
  return RequestGraphEdit(world, {.graph = editor.graph(), .previous = std::move(previous), .schema = editor.schema(),
                                  .live_profile_scene = std::move(live_profile_scene)});
}

// Runs `edit` on the loaded editor and answers the graph's size, or the reason the edit was refused.
template <class Reply, class Edit>
void Edited(flecs::world world, Reply& reply, Edit&& edit) {
  const auto editor = LoadedEditor(world);
  if (!editor) {
    reply.Fail(editor.error());
    return;
  }
  auto& current = editor->get();
  const auto grid = z13::station::MainGridEntity(world);
  const auto applied_grid = world.get<EditorGraph>().applied_grid;
  if (grid.is_valid() && grid.id() == applied_grid) {
    auto candidate = current;
    if (const auto done = edit(candidate); !done) {
      reply.Fail(done.error());
      return;
    }
    if (candidate.graph() != current.graph()) {
      const auto& state = world.get<EditorGraph>();
      const auto scene = state.live_profile_edits ? std::optional(state.source_name) : std::nullopt;
      if (const auto applied = ApplyGraph(world, candidate, current.graph(), scene); !applied) {
        reply.Fail(applied.error());
        return;
      }
    }
    current = std::move(candidate);
  } else if (const z13::Status done = edit(current); !done) {
    reply.Fail(done.error());
    return;
  }
  ++world.get_mut<EditorGraph>().revision;
  reply.Succeed(SummaryOf(editor->get().graph()));
}

void SetProperty(flecs::world world, const EditorSetPropertyCommand& request,
                 ReplyOf<EditorSetPropertyCommand>& reply) {
  Edited(world, reply, [&](graph::GraphEditor& editor) -> z13::Status {
    const bool node = request.target == kNodeTarget;
    if (!node && request.target != kEdgeTarget) {
      return std::unexpected(std::format("target must be '{}' or '{}'", kNodeTarget, kEdgeTarget));
    }
    const graph::PropertySpecs& specs = node ? editor.schema().node : editor.schema().edge;
    const auto spec = specs.find(request.name);
    if (spec == specs.end()) {
      return std::unexpected(std::format("unknown property '{}'", request.name));
    }
    const auto value = graph::ParsePropertyValue(spec->second, request.value);
    if (!value) {
      return std::unexpected(std::format("'{}' {}", request.name, value.error()));
    }
    return node ? editor.SetNodeProperty(request.id, request.name, *value)
                : editor.SetEdgeProperty(request.id, request.name, *value);
  });
}

z13::Status SetRoom(graph::GraphEditor& editor, const EditorSetRoomCommand& request) {
  const graph::RoomBox box {.origin = {request.x, request.y, request.z}, .size = {request.w, request.d}};
  if (graph::FindNode(editor.graph(), request.id)) {
    return editor.SetRoomBox(request.id, box);
  }
  const auto& frames = editor.graph().frames;
  return editor.AddRoom({.id = request.id, .box = box,
                         .frame = frames.size() == 1 ? frames.front().id : std::string(graph::kDefaultFrameId)});
}

void CloseProfile(EditorGraph& state) {
  if (state.profile_draft) {
    state.profile_draft.reset();
    ++state.revision;
  }
}

void ReturnFromEditor(flecs::world world, bool scene_exit) {
  CloseEditorCamera(world, false);
  if (auto* view = world.try_get_mut<z13::editor::EditorView>()) {
    view->open = false;
  }
  if (auto* graph = world.try_get_mut<EditorGraph>()) {
    CloseProfile(*graph);
    if (scene_exit && graph->tool_owns_overlay) {
      if (auto* layers = world.try_get_mut<z13::station::OverlayLayers>();
          layers && layers->IsShown(std::string(kGraphLayerName))) {
        layers->shown = std::move(graph->previous_overlay);
      }
      graph->tool_owns_overlay = false;
      graph->previous_overlay.reset();
    }
  }
}

graph::RouteProfileSection ProfileEdit(const ProfileDraft& draft) {
  const auto& route = draft.preview.route;
  return {.links = draft.complete_route_selected ? std::vector<graph::RouteLink> {} : draft.selected_links,
          .width = route.profile_width, .height = route.profile_height, .profile = *route.profile};
}

z13::Status ApplyProfileDraft(graph::GraphEditor& candidate, const ProfileDraft& draft) {
  const auto gravity = draft.gravity_changed ? draft.node_gravity : std::nullopt;
  return candidate.ApplyRoomRouteProfile(draft.original_room.id, ProfileEdit(draft), draft.nearest_node, gravity,
                                         !draft.gravity_changed || draft.shape_changed);
}

void RestoreSelectedProfile(ProfileDraft& draft) {
  auto& route = draft.preview.route;
  const auto& saved = draft.original_route;
  if (saved.profile_sections) {
    const auto& sections = *saved.profile_sections;
    const auto selected = std::ranges::find_if(sections, [&](const graph::RouteProfileSection& section) {
      return !draft.selected_links.empty() && std::ranges::all_of(draft.selected_links, [&](const auto& link) {
        return std::ranges::contains(section.links, link);
      });
    });
    if (selected != sections.end()) {
      route.profile_width = selected->width;
      route.profile_height = selected->height;
      route.profile = selected->profile;
      draft.manual_profile = *route.profile;
      return;
    }
  }
  route.profile_width = saved.profile_width;
  route.profile_height = saved.profile_height;
  route.profile = saved.profile;
  draft.manual_profile = *route.profile;
}

void UpdateProfile(flecs::world world, EditorGraph& state) {
  auto& draft = *state.profile_draft;
  draft.apply_error.clear();
  draft.preview.fit_error.clear();
  draft.preview.windows.clear();
  auto selected = graph::SelectRoute(draft.preview.route, draft.start, static_cast<std::size_t>(draft.link_count),
                                    draft.choices);
  draft.branches = std::move(selected.branches);
  draft.selected_route_cells.clear();
  draft.selected_links.clear();
  draft.complete_route_selected = false;
  ++state.revision;
  if (!selected.error.empty()) {
    draft.preview.faces = std::unexpected(std::move(selected.error));
    return;
  }
  for (const auto& node : selected.route.nodes) {
    draft.selected_route_cells.push_back((graph::PoseOf(node).position / z13::station::kCellSize).cast<float>());
  }
  const auto& source = draft.preview.route;
  draft.complete_route_selected = selected.route.links == source.links &&
                                 selected.route.nodes.size() == source.nodes.size();
  draft.selected_links = selected.route.links;
  if (std::exchange(draft.restore_selected_profile, false)) {
    RestoreSelectedProfile(draft);
    selected.route.profile_width = source.profile_width;
    selected.route.profile_height = source.profile_height;
    selected.route.profile = source.profile;
  }
  const z13::ImmediateScope immediate(world);
  selected.route.profile_sections.reset();
  graph::ProfilePreview preview {.route = std::move(selected.route)};
  const auto& editor = *state.editor;
  const auto index = graph::FindNode(editor.graph(), draft.original_room.id);
  if (!index || editor.graph().nodes[*index] != draft.original_room) {
    preview.fit_error = "the room changed while the profile was open; reopen the draft";
  } else {
    graph::GraphEditor candidate(editor.graph(), editor.schema());
    if (auto edit = ApplyProfileDraft(candidate, draft); !edit) {
      preview.fit_error = std::move(edit.error());
    } else {
      preview.room = graph::ProfileRoomContext {.graph = candidate.graph(), .schema = candidate.schema(),
                                                .room_id = draft.original_room.id};
      if (!draft.complete_route_selected) {
        preview.room->run = std::array {draft.selected_links.front().from, draft.selected_links.back().to};
      }
    }
  }
  const auto request = world.entity().set(std::move(preview));
  world.event<graph::ProfilePreview>().id<graph::ProfilePreview>().entity(request).emit();
  auto& result = request.get_mut<graph::ProfilePreview>();
  draft.preview.faces = std::move(result.faces);
  draft.preview.fit_error = std::move(result.fit_error);
  draft.preview.windows = std::move(result.windows);
  request.destruct();
}

void OpenProfile(flecs::world world, const EditorProfileCommand& command, ReplyOf<EditorProfileCommand>& reply) {
  auto& state = world.get_mut<EditorGraph>();
  if (command.id.empty()) {
    CloseProfile(state);
    reply.Succeed("profile closed");
    return;
  }
  if (!state.editor || !world.get<z13::editor::EditorView>().open) {
    reply.Fail("open the station editor first");
    return;
  }
  const auto& graph = state.editor->graph();
  const auto index = graph::FindNode(graph, command.id);
  if (!index) {
    reply.Fail("unknown room");
    return;
  }
  const auto& room = graph.nodes[*index];
  const bool routed = graph::HasProfileRoute(room);
  if (!graph::CanEditRoomProfile(room)) {
    reply.Fail("the room already has custom geometry");
    return;
  }
  const auto source = routed ? *room.features->gravity_route : graph::StraightRoomRoute(room, state.editor->schema());
  auto route = source;
  if (route.nodes.empty() || route.links.empty() || route.links.size() > std::numeric_limits<int>::max()) {
    reply.Fail("the room needs a nonempty route");
    return;
  }
  const Eigen::Vector3d origin = room.box.origin.cast<double>() * z13::station::kCellSize;
  for (auto& node : route.nodes) {
    Eigen::Map<Eigen::Vector3d>(node.position.data()) += origin;
  }
  const graph::RouteNode* nearest = &route.nodes.front();
  if (const auto player = LocalPlayerPose(world)) {
    const Eigen::Vector3f player_world_cells = player->block<3, 1>(0, 3) / z13::station::kCellSize;
    const Eigen::Vector3d player_position =
        (GraphToWorldCells(graph).inverse() * player_world_cells).cast<double>() * z13::station::kCellSize;
    nearest = &*std::ranges::min_element(route.nodes, {}, [&](const graph::RouteNode& node) {
      return (graph::PoseOf(node).position - player_position).squaredNorm();
    });
  }

  ProfileDraft draft {.original_room = room, .original_route = source,
                      .start = route.nodes.front().id, .nearest_node = nearest->id,
                      .nearest_node_cells = (graph::PoseOf(*nearest).position / z13::station::kCellSize).cast<float>(),
                      .link_count = static_cast<int>(route.links.size()), .manual_profile = *route.profile,
                      .preview = {.route = std::move(route)}};
  const auto gravity_node = std::ranges::find(source.nodes, draft.nearest_node, &graph::RouteNode::id);
  if (routed && gravity_node != source.nodes.end() && gravity_node->gravity) {
    draft.node_gravity = Eigen::Map<const Eigen::Vector3d>(gravity_node->gravity->data());
  }
  if (const auto& sections = draft.preview.route.profile_sections) {
    auto section = std::ranges::find_if(*sections, [&](const graph::RouteProfileSection& candidate) {
      return candidate.links == source.links;
    });
    if (section == sections->end()) {
      const auto degree = [&](std::string_view node) {
        return std::ranges::count_if(source.links, [node](const graph::RouteLink& link) {
          return link.from == node || link.to == node;
        });
      };
      const auto incident_count = degree(draft.nearest_node);
      section = std::ranges::find_if(*sections, [&](const graph::RouteProfileSection& candidate) {
        const auto adjacent = std::ranges::count_if(candidate.links, [&](const graph::RouteLink& link) {
          return link.from == draft.nearest_node || link.to == draft.nearest_node;
        });
        if (adjacent == incident_count && adjacent > 0) {
          return true;
        }
        return candidate.links.size() == 1 && std::ranges::any_of(candidate.links, [&](const graph::RouteLink& link) {
          if (link.from == draft.nearest_node) {
            return degree(link.to) == 1;
          }
          return link.to == draft.nearest_node && degree(link.from) == 1;
        });
      });
    }
    if (section != sections->end()) {
      draft.start = section->links.front().from;
      draft.link_count = static_cast<int>(section->links.size());
      draft.choices = section->links;
      draft.restore_selected_profile = true;
    }
  }
  state.profile_draft = std::move(draft);
  UpdateProfile(world, state);
  reply.Succeed(room.id);
}

template <class Command, class Edit>
void ChangeProfile(flecs::world world, const Command& command, ReplyOf<Command>& reply, Edit edit) {
  auto& state = world.get_mut<EditorGraph>();
  if (!state.profile_draft || !world.get<z13::editor::EditorView>().open) {
    reply.Fail("open a route profile first");
    return;
  }
  if (auto changed = edit(*state.profile_draft, command); !changed) {
    state.profile_draft->apply_error = changed.error();
    state.profile_draft->preview.faces = std::unexpected(changed.error());
    ++state.revision;
    reply.Fail(changed.error());
    return;
  }
  UpdateProfile(world, state);
  reply.Succeed("profile draft updated");
}

void ReadProfileDraft(flecs::world world, ReplyOf<EditorProfileGetCommand>& reply) {
  const auto& state = world.get<EditorGraph>();
  if (!state.profile_draft || !world.get<z13::editor::EditorView>().open) {
    reply.Fail("open a route profile first");
    return;
  }

  const auto& draft = *state.profile_draft;
  const auto& preview = draft.preview;
  reply.Succeed(ProfileDraftInfo {
      .room_id = draft.original_room.id,
      .start = draft.start,
      .link_count = draft.link_count,
      .choices = draft.choices,
      .vertices = *preview.route.profile,
      .width_m = preview.route.profile_width,
      .height_m = preview.route.profile_height,
      .preview_error = preview.fit_error.empty() && !preview.faces ? preview.faces.error() : preview.fit_error,
      .apply_error = draft.apply_error});
}

z13::Status SetProfileDraft(ProfileDraft& draft, const EditorProfileSetCommand& command) {
  const auto invalid_dimension = [](const auto& value) {
    return value && (!std::isfinite(*value) || *value <= 0.0);
  };
  if (invalid_dimension(command.width_m) || invalid_dimension(command.height_m)) {
    return std::unexpected("profile dimensions must be finite and positive");
  }
  if (std::ranges::any_of(command.vertices, [](const auto& point) {
        return !std::isfinite(point[0]) || !std::isfinite(point[1]);
      })) {
    return std::unexpected("profile vertices must be finite");
  }

  auto& route = draft.preview.route;
  route.profile = command.vertices;
  route.profile_width = command.width_m.value_or(route.profile_width);
  route.profile_height = command.height_m.value_or(route.profile_height);
  draft.manual_profile = command.vertices;
  draft.preset = kCustomProfile;
  draft.restore_selected_profile = false;
  draft.shape_changed = true;
  return {};
}

z13::Status ResizeProfile(ProfileDraft& draft, const EditorProfileSizeCommand& command) {
  if (command.axis < 0 || command.axis > 1 || command.cells <= 0) {
    return std::unexpected("the dimension needs a positive number of grid cells");
  }
  auto& route = draft.preview.route;
  double& dimension = command.axis == 0 ? route.profile_width : route.profile_height;
  dimension = command.cells * static_cast<double>(z13::station::kCellSize);
  draft.shape_changed = true;
  return {};
}

z13::Status SetProfileStart(ProfileDraft& draft, const EditorProfileStartCommand& command) {
  const auto& nodes = draft.preview.route.nodes;
  if (std::ranges::find(nodes, command.id, &graph::RouteNode::id) == nodes.end()) {
    return std::unexpected("unknown route node");
  }
  draft.start = command.id;
  draft.restore_selected_profile = draft.preset == kOriginalProfile;
  return {};
}

z13::Status SetProfileLinks(ProfileDraft& draft, const EditorProfileLinksCommand& command) {
  if (command.count <= 0) {
    return std::unexpected("select at least one route link");
  }
  draft.link_count = command.count;
  draft.restore_selected_profile = draft.preset == kOriginalProfile;
  return {};
}

z13::Status SetProfileBranch(ProfileDraft& draft, const EditorProfileBranchCommand& command) {
  const auto branch = std::ranges::find(draft.branches, command.from, &graph::RouteBranch::from);
  if (branch == draft.branches.end() ||
      std::ranges::find(branch->destinations, command.to) == branch->destinations.end()) {
    return std::unexpected("choose an outgoing link at a branch on the selected route");
  }
  const auto choice = std::ranges::find(draft.choices, command.from, &graph::RouteLink::from);
  if (choice == draft.choices.end()) {
    draft.choices.push_back({.from = command.from, .to = command.to});
  } else {
    choice->to = command.to;
  }
  draft.restore_selected_profile = draft.preset == kOriginalProfile;
  return {};
}

z13::Status SetProfilePreset(ProfileDraft& draft, const EditorProfilePresetCommand& command) {
  using Point = graph::ProfileCoordinates;
  constexpr double kHalfExtent = 0.5;
  constexpr double kChamfer = 0.25;
  const auto selected = std::ranges::find(kProfilePresets, command.preset);
  if (selected == kProfilePresets.end()) {
    return std::unexpected("unknown cross-section template");
  }
  if (*selected == kCustomProfile) {
    if (draft.preset != kCustomProfile) {
      draft.manual_profile = *draft.preview.route.profile;
    }
    draft.preset = *selected;
    return {};
  }
  auto& profile = *draft.preview.route.profile;
  if (*selected == kRectangleProfile) {
    profile = {Point {-kHalfExtent, -kHalfExtent}, {kHalfExtent, -kHalfExtent},
               {kHalfExtent, kHalfExtent}, {-kHalfExtent, kHalfExtent}};
  } else if (*selected == kTriangleProfile) {
    profile = {Point {-kHalfExtent, -kHalfExtent}, {kHalfExtent, -kHalfExtent}, {0.0, kHalfExtent}};
  } else if (*selected == kOctagonProfile) {
    profile = {Point {-kChamfer, -kHalfExtent}, {kChamfer, -kHalfExtent}, {kHalfExtent, -kChamfer},
               {kHalfExtent, kChamfer}, {kChamfer, kHalfExtent}, {-kChamfer, kHalfExtent},
               {-kHalfExtent, kChamfer}, {-kHalfExtent, -kChamfer}};
  } else {
    draft.restore_selected_profile = true;
  }
  draft.manual_profile = profile;
  draft.preset = *selected;
  draft.shape_changed = true;
  return {};
}

z13::Status SetProfileVertex(ProfileDraft& draft, const EditorProfileVertexCommand& command) {
  if (draft.preset != kCustomProfile) {
    draft.manual_profile = *draft.preview.route.profile;
  }
  const double x = static_cast<double>(command.x) / z13::gui::kProfileCanvasCoordinateScale;
  const double y = static_cast<double>(command.y) / z13::gui::kProfileCanvasCoordinateScale;
  if (command.insert_after) {
    const auto edge = *command.insert_after;
    if (command.index >= 0 || edge < 0 || std::cmp_greater_equal(edge, draft.manual_profile.size())) {
      return std::unexpected("unknown profile edge");
    }
    draft.manual_profile.insert(draft.manual_profile.begin() + edge + 1, {x, y});
  } else if (command.index < 0) {
    draft.manual_profile.push_back({x, y});
  } else if (std::cmp_greater_equal(command.index, draft.manual_profile.size())) {
    return std::unexpected("unknown profile vertex");
  } else {
    draft.manual_profile[static_cast<std::size_t>(command.index)] = {x, y};
  }
  draft.preview.route.profile = draft.manual_profile;
  draft.preset = kCustomProfile;
  draft.shape_changed = true;
  return {};
}

z13::Status DeleteProfileVertex(ProfileDraft& draft, const EditorProfileDeleteVertexCommand& command) {
  if (draft.preset != kCustomProfile) {
    draft.manual_profile = *draft.preview.route.profile;
  }
  auto& profile = draft.manual_profile;
  if (command.index < 0 || std::cmp_greater_equal(command.index, profile.size())) {
    return std::unexpected("unknown profile vertex");
  }
  profile.erase(profile.begin() + command.index);
  draft.preview.route.profile = draft.manual_profile;
  draft.preset = kCustomProfile;
  draft.shape_changed = true;
  return {};
}

z13::Status ClearProfile(ProfileDraft& draft, const EditorProfileClearCommand&) {
  draft.manual_profile.clear();
  draft.preview.route.profile->clear();
  draft.preset = kCustomProfile;
  draft.shape_changed = true;
  return {};
}

z13::Status CommitProfile(flecs::world world, EditorGraph& state, const ProfileDraft& draft) {
  if (!draft.preview.faces) {
    return std::unexpected(draft.preview.faces.error());
  }
  const auto grid = z13::station::MainGridEntity(world);
  auto& editor = *state.editor;
  const auto index = graph::FindNode(editor.graph(), draft.original_room.id);
  if (!index || editor.graph().nodes[*index] != draft.original_room) {
    return std::unexpected("the room changed while the profile was open; reopen the draft");
  }
  if (!draft.preview.fit_error.empty()) {
    return std::unexpected(draft.preview.fit_error);
  }

  auto candidate = editor;
  if (auto changed = ApplyProfileDraft(candidate, draft); !changed) {
    return changed;
  }
  if (candidate.graph() == editor.graph()) {
    return std::unexpected("the profile is unchanged after fitting it to the room grid");
  }
  const auto* scene = world.try_get<z13::station::StationGraphIdentity>();
  const bool matching_scene = scene && scene->name == z13::building::primitives::kGraphBuiltScene &&
                              scene->name == state.source_name;
  if (matching_scene && grid.is_valid() && world.has<z13::gameplay::Gameplay>()) {
    if (grid.id() != state.applied_grid || !state.live_profile_edits) {
      const auto& assets = world.get<z13::Assets>().source;
      const auto baseline = assets.ReadAsset(graph::GraphFile(state.source_name)).and_then([](const std::string& json) {
        return graph::ParseGraph(json);
      });
      if (!baseline || *baseline != editor.graph()) {
        return std::unexpected("reload the station graph before applying a profile to the open scene");
      }
    }
    if (auto applied = ApplyGraph(world, candidate, editor.graph(), scene->name); !applied) {
      return applied;
    }
    state.applied_grid = grid.id();
    state.live_profile_edits = true;
  } else {
    if (grid.is_valid() && grid.id() == state.applied_grid) {
      return std::unexpected("the active station graph does not match this profile");
    }
    if (auto validated = RequestGraphEdit(world, {.graph = candidate.graph(), .schema = candidate.schema(),
                                                  .validate_only = true, .prototype_profile = true}); !validated) {
      return validated;
    }
  }
  editor = std::move(candidate);
  return {};
}

void ApplyProfile(flecs::world world, ReplyOf<EditorProfileApplyCommand>& reply) {
  auto& state = world.get_mut<EditorGraph>();
  if (!state.editor || !state.profile_draft || !world.get<z13::editor::EditorView>().open) {
    reply.Fail("open a route profile first");
    return;
  }
  auto& draft = *state.profile_draft;
  if (const auto committed = CommitProfile(world, state, draft); !committed) {
    draft.apply_error = committed.error();
    ++state.revision;
    reply.Fail(draft.apply_error);
    return;
  }
  CloseProfile(state);
  reply.Succeed(state.live_profile_edits ? "profile applied to the open scene" : "profile applied to the graph");
}

void Load(flecs::world world, const EditorLoadCommand& request, ReplyOf<EditorLoadCommand>& reply) {
  const z13::AssetSource& assets = world.get<z13::Assets>().source;
  auto schema = graph::StationPropertySchema();
  if (!schema) {
    reply.Fail(schema.error());
    return;
  }
  auto loaded = assets.ReadAsset(graph::GraphFile(request.name)).and_then([](const std::string& json) {
    return graph::ParseGraph(json);
  });
  if (!loaded) {
    reply.Fail(loaded.error());
    return;
  }
  const std::string summary = SummaryOf(*loaded);
  auto& state = world.get_mut<EditorGraph>();
  state.editor.emplace(std::move(*loaded), std::move(*schema));
  state.profile_draft.reset();
  ++state.revision;
  state.applied_grid = 0;
  state.live_profile_edits = false;
  state.source_name = request.name;
  reply.Succeed(summary);
}

void Save(flecs::world world, const EditorSaveCommand& request, ReplyOf<EditorSaveCommand>& reply) {
  const auto editor = LoadedEditor(world);
  if (!editor) {
    reply.Fail(editor.error());
    return;
  }
  const std::filesystem::path path = request.path;
  std::ofstream file(path, std::ios::binary);
  file << graph::WriteGraph(editor->get().graph());
  if (!file) {
    reply.Fail(std::format("cannot write {}", path.string()));
    return;
  }
  reply.Succeed(SummaryOf(editor->get().graph()));
}

void ReloadScene(flecs::world world, const EditorReloadSceneCommand& request, ReplyOf<EditorReloadSceneCommand>& reply) {
  if (!world.has<z13::station::StationMode>() || !world.has<z13::gameplay::Gameplay>()) {
    reply.Fail("not in a running station game: start a station scene first");
    return;
  }
  auto& choice = world.get_mut<z13::station::StationSceneChoice>();
  const std::string scene = request.scene.empty() ? choice.scene.value_or("") : request.scene;
  if (scene.empty()) {
    reply.Fail("no scene to reload: name one");
    return;
  }
  auto& reload = world.get_mut<SceneReload>();
  reload = {.pending = true};
  reload.pose = LocalPlayerPose(world);
  choice.scene = scene;
  world.remove<z13::gameplay::Gameplay>();
  reply.Succeed(scene);
}

}  // namespace

void RegisterEditorCommandComponents(flecs::world world) {
  flecs_tools::RegisterComponents<EditorLoadCommand, EditorShowCommand, EditorSaveCommand, EditorSetRoomCommand,
                                  EditorRemoveRoomCommand, EditorAddEdgeCommand, EditorRemoveEdgeCommand,
                                  EditorSetSectionCommand, EditorProfileCommand, EditorProfileGetCommand,
                                  EditorProfileSetCommand, EditorProfileSizeCommand,
                                  EditorProfileStartCommand, EditorProfileLinksCommand, EditorProfileBranchCommand,
                                  EditorProfilePresetCommand, EditorProfileVertexCommand,
                                  EditorProfileDeleteVertexCommand, EditorProfileClearCommand,
                                  EditorProfileApplyCommand, EditorProfileGravityCommand,
                                  EditorSetGravityCommand, EditorSetPropertyCommand, EditorReloadSceneCommand, EditorApplyGraphCommand,
                                  EditorReturnCommand, EditorWindowCommand, EditorGraphOverlayCommand,
                                  EditorUndoCommand,
                                  EditorRedoCommand, EditorDiagnoseCommand>(world);
}

void RegisterEditorCommandSystems(flecs::world world) {
  world.observer<const z13::gameplay::Gameplay>("EditorCommands::CloseOnSceneExit")
      .event(flecs::OnRemove)
      .each([](flecs::iter& it, size_t, const z13::gameplay::Gameplay&) {
        ReturnFromEditor(it.world(), true);
      });
  const auto writes = [](auto& builder) { builder.template write<EditorGraph>(); };
  const auto applies = [](auto& builder) {
    builder.immediate();
    builder.template write<EditorGraph>();
  };
  CommandSystem<EditorLoadCommand>(world, "EditorCommands::Load", writes,
                                   [](flecs::iter& it, size_t, const EditorLoadCommand& request,
                                      ReplyOf<EditorLoadCommand>& reply) { Load(it.world(), request, reply); });
  CommandSystem<EditorShowCommand>(
      world, "EditorCommands::Show",
      [](flecs::iter& it, size_t, const EditorShowCommand&, ReplyOf<EditorShowCommand>& reply) {
        const auto editor = LoadedEditor(it.world());
        if (editor) {
          reply.Succeed(graph::WriteGraph(editor->get().graph()));
        } else {
          reply.Fail(editor.error());
        }
      });
  CommandSystem<EditorSaveCommand>(world, "EditorCommands::Save",
                                   [](flecs::iter& it, size_t, const EditorSaveCommand& request,
                                      ReplyOf<EditorSaveCommand>& reply) { Save(it.world(), request, reply); });
  CommandSystem<EditorSetRoomCommand>(
      world, "EditorCommands::SetRoom", applies,
      [](flecs::iter& it, size_t, const EditorSetRoomCommand& request, ReplyOf<EditorSetRoomCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) { return SetRoom(editor, request); });
      });
  CommandSystem<EditorRemoveRoomCommand>(
      world, "EditorCommands::RemoveRoom", applies,
      [](flecs::iter& it, size_t, const EditorRemoveRoomCommand& request, ReplyOf<EditorRemoveRoomCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) { return editor.RemoveNode(request.id); });
      });
  CommandSystem<EditorAddEdgeCommand>(
      world, "EditorCommands::AddEdge", applies,
      [](flecs::iter& it, size_t, const EditorAddEdgeCommand& request, ReplyOf<EditorAddEdgeCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) {
          return editor.AddEdge({.id = request.id, .from = request.from, .to = request.to});
        });
      });
  CommandSystem<EditorRemoveEdgeCommand>(
      world, "EditorCommands::RemoveEdge", applies,
      [](flecs::iter& it, size_t, const EditorRemoveEdgeCommand& request, ReplyOf<EditorRemoveEdgeCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) { return editor.RemoveEdge(request.id); });
      });
  CommandSystem<EditorSetSectionCommand>(
      world, "EditorCommands::SetSection", applies,
      [](flecs::iter& it, size_t, const EditorSetSectionCommand& request, ReplyOf<EditorSetSectionCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) {
          return editor.SetNodeSection(request.id, request.section);
        });
      });
  const auto profile = [](auto& builder) {
    builder.immediate();
    builder.template write<EditorGraph>().template read<z13::editor::EditorView>();
  };
  CommandSystem<EditorProfileCommand>(
      world, "EditorCommands::Profile", profile,
      [](flecs::iter& it, size_t, const EditorProfileCommand& request, ReplyOf<EditorProfileCommand>& reply) {
        OpenProfile(it.world(), request, reply);
      });
  CommandSystem<EditorProfileGetCommand>(
      world, "EditorCommands::ProfileGet",
      [](auto& builder) { builder.template read<EditorGraph>().template read<z13::editor::EditorView>(); },
      [](flecs::iter& it, size_t, const EditorProfileGetCommand&, ReplyOf<EditorProfileGetCommand>& reply) {
        ReadProfileDraft(it.world(), reply);
      });
  CommandSystem<EditorProfileSetCommand>(
      world, "EditorCommands::ProfileSet", profile,
      [](flecs::iter& it, size_t, const EditorProfileSetCommand& request, ReplyOf<EditorProfileSetCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfileDraft);
      });
  CommandSystem<EditorProfileSizeCommand>(
      world, "EditorCommands::ProfileSize", profile,
      [](flecs::iter& it, size_t, const EditorProfileSizeCommand& request, ReplyOf<EditorProfileSizeCommand>& reply) {
        ChangeProfile(it.world(), request, reply, ResizeProfile);
      });
  CommandSystem<EditorProfileStartCommand>(
      world, "EditorCommands::ProfileStart", profile,
      [](flecs::iter& it, size_t, const EditorProfileStartCommand& request, ReplyOf<EditorProfileStartCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfileStart);
      });
  CommandSystem<EditorProfileLinksCommand>(
      world, "EditorCommands::ProfileLinks", profile,
      [](flecs::iter& it, size_t, const EditorProfileLinksCommand& request, ReplyOf<EditorProfileLinksCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfileLinks);
      });
  CommandSystem<EditorProfileBranchCommand>(
      world, "EditorCommands::ProfileBranch", profile,
      [](flecs::iter& it, size_t, const EditorProfileBranchCommand& request, ReplyOf<EditorProfileBranchCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfileBranch);
      });
  CommandSystem<EditorProfilePresetCommand>(
      world, "EditorCommands::ProfilePreset", profile,
      [](flecs::iter& it, size_t, const EditorProfilePresetCommand& request, ReplyOf<EditorProfilePresetCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfilePreset);
      });
  CommandSystem<EditorProfileVertexCommand>(
      world, "EditorCommands::ProfileVertex", profile,
      [](flecs::iter& it, size_t, const EditorProfileVertexCommand& request,
         ReplyOf<EditorProfileVertexCommand>& reply) {
        ChangeProfile(it.world(), request, reply, SetProfileVertex);
      });
  CommandSystem<EditorProfileDeleteVertexCommand>(
      world, "EditorCommands::ProfileDeleteVertex", profile,
      [](flecs::iter& it, size_t, const EditorProfileDeleteVertexCommand& request,
         ReplyOf<EditorProfileDeleteVertexCommand>& reply) {
        ChangeProfile(it.world(), request, reply, DeleteProfileVertex);
      });
  CommandSystem<EditorProfileClearCommand>(
      world, "EditorCommands::ProfileClear", profile,
      [](flecs::iter& it, size_t, const EditorProfileClearCommand& request,
         ReplyOf<EditorProfileClearCommand>& reply) {
        ChangeProfile(it.world(), request, reply, ClearProfile);
      });
  CommandSystem<EditorProfileApplyCommand>(
      world, "EditorCommands::ProfileApply",
      [](auto& builder) {
        builder.immediate();
        builder.template write<EditorGraph>()
            .template read<z13::editor::EditorView>()
            .template read<z13::station::Grid>()
            .template read<z13::station::StationGraphIdentity>()
            .template read<z13::gameplay::Gameplay>()
            .template read<z13::Assets>();
      },
      [](flecs::iter& it, size_t, const EditorProfileApplyCommand&, ReplyOf<EditorProfileApplyCommand>& reply) {
        ApplyProfile(it.world(), reply);
      });
  CommandSystem<EditorProfileGravityCommand>(
      world, "EditorCommands::ProfileGravity", profile,
      [](flecs::iter& it, size_t, const EditorProfileGravityCommand& command, ReplyOf<EditorProfileGravityCommand>& reply) {
        ChangeProfile(it.world(), command, reply, [](ProfileDraft& draft, const EditorProfileGravityCommand& request) -> z13::Status {
          constexpr double kMaxGravity = 100.;
          if (!draft.node_gravity || request.axis < 0 || request.axis >= 3) {
            return std::unexpected("select a route node with a gravity vector");
          }
          if (!std::isfinite(request.value) || std::abs(request.value) > kMaxGravity) {
            return std::unexpected("gravity components must be between -100 and 100 m/s²");
          }
          (*draft.node_gravity)[request.axis] = request.value;
          draft.gravity_changed = true;
          return {};
        });
      });
  CommandSystem<EditorSetGravityCommand>(
      world, "EditorCommands::SetGravity", applies,
      [](flecs::iter& it, size_t, const EditorSetGravityCommand& request, ReplyOf<EditorSetGravityCommand>& reply) {
        Edited(it.world(), reply, [&](graph::GraphEditor& editor) {
          return editor.SetFrameGravity(request.id, request.axis, request.value);
        });
      });
  CommandSystem<EditorSetPropertyCommand>(
      world, "EditorCommands::SetProperty", applies,
      [](flecs::iter& it, size_t, const EditorSetPropertyCommand& request, ReplyOf<EditorSetPropertyCommand>& reply) {
        SetProperty(it.world(), request, reply);
      });
  CommandSystem<EditorReloadSceneCommand>(
      world, "EditorCommands::ReloadScene",
      [](auto& builder) { builder.template write<SceneReload>().template write<z13::station::StationSceneChoice>(); },
      [](flecs::iter& it, size_t, const EditorReloadSceneCommand& request, ReplyOf<EditorReloadSceneCommand>& reply) {
        ReloadScene(it.world(), request, reply);
      });
  CommandSystem<EditorApplyGraphCommand>(
      world, "EditorCommands::ApplyGraph", applies,
      [](flecs::iter& it, size_t, const EditorApplyGraphCommand&, ReplyOf<EditorApplyGraphCommand>& reply) {
        const auto editor = LoadedEditor(it.world());
        if (!editor) {
          reply.Fail(editor.error());
          return;
        }
        if (const auto applied = ApplyGraph(it.world(), editor->get()); !applied) {
          reply.Fail(applied.error());
          return;
        }
        it.world().get_mut<EditorGraph>().applied_grid = z13::station::MainGridEntity(it.world()).id();
        it.world().get_mut<EditorGraph>().live_profile_edits = false;
        reply.Succeed(SummaryOf(editor->get().graph()));
      });
  CommandSystem<EditorGraphOverlayCommand>(
      world, "EditorCommands::GraphOverlay",
      [](auto& builder) {
        builder.template write<z13::station::OverlayLayers>().template write<EditorGraph>();
      },
      [](flecs::iter& it, size_t, const EditorGraphOverlayCommand&, ReplyOf<EditorGraphOverlayCommand>& reply) {
        auto* layers = it.world().try_get_mut<z13::station::OverlayLayers>();
        if (layers == nullptr || layers->Find(std::string(kGraphLayerName)) == nullptr) {
          reply.Fail("the station graph overlay is unavailable");
          return;
        }
        if (layers->IsShown(std::string(kGraphLayerName))) {
          layers->shown.reset();
          reply.Succeed("the station graph overlay is hidden");
        } else {
          auto& graph = it.world().get_mut<EditorGraph>();
          if (graph.tool_equipped && !graph.tool_owns_overlay) {
            graph.previous_overlay = layers->shown;
            graph.tool_owns_overlay = true;
          }
          layers->shown = std::string(kGraphLayerName);
          reply.Succeed("the station graph overlay is shown");
        }
      });
  CommandSystem<EditorReturnCommand>(
      world, "EditorCommands::Return",
      [](auto& builder) {
        builder.template write<z13::editor::EditorCamera>()
            .template write<z13::gameplay::FreeCursor>()
            .template write<z13::editor::EditorView>().template write<EditorGraph>()
            .template write<z13::station::OverlayLayers>();
      },
      [](flecs::iter& it, size_t, const EditorReturnCommand&, ReplyOf<EditorReturnCommand>& reply) {
        ReturnFromEditor(it.world(), false);
        reply.Succeed("returned to the game");
      });
  CommandSystem<EditorWindowCommand>(
      world, "EditorCommands::Window",
      [](auto& builder) {
        builder.template write<z13::editor::EditorCamera>()
            .template write<z13::gameplay::FreeCursor>()
            .template write<z13::editor::EditorView>().template write<EditorGraph>();
      },
      [](flecs::iter& it, size_t, const EditorWindowCommand&, ReplyOf<EditorWindowCommand>& reply) {
        auto& view = it.world().get_mut<z13::editor::EditorView>();
        view.open = !view.open;
        if (!view.open) {
          CloseProfile(it.world().get_mut<EditorGraph>());
          CloseEditorCamera(it.world(), true);
        }
        reply.Succeed(view.open ? "the editor's window is open" : "the editor's window is closed");
      });
  CommandSystem<EditorUndoCommand>(
      world, "EditorCommands::Undo", applies,
      [](flecs::iter& it, size_t, const EditorUndoCommand&, ReplyOf<EditorUndoCommand>& reply) {
        Edited(it.world(), reply, [](graph::GraphEditor& editor) { return editor.Undo(); });
      });
  CommandSystem<EditorRedoCommand>(
      world, "EditorCommands::Redo", applies,
      [](flecs::iter& it, size_t, const EditorRedoCommand&, ReplyOf<EditorRedoCommand>& reply) {
        Edited(it.world(), reply, [](graph::GraphEditor& editor) { return editor.Redo(); });
      });
  CommandSystem<EditorDiagnoseCommand>(
      world, "EditorCommands::Diagnose",
      [](flecs::iter& it, size_t, const EditorDiagnoseCommand&, ReplyOf<EditorDiagnoseCommand>& reply) {
        const auto editor = LoadedEditor(it.world());
        if (editor) {
          reply.Succeed(graph::Diagnose(editor->get().graph(), editor->get().schema()));
        } else {
          reply.Fail(editor.error());
        }
      });
}

}  // namespace z13::station_editor
