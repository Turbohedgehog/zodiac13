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

#include "editor_camera_system.h"

#include <algorithm>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include <flecs.h>

#include <editor_camera/orbit_camera.h>
#include <lib_core/commands/command_registry.h>
#include <lib_core/state/world_state.h>
#include <lib_core/world/lifecycle.h>
#include <station_graph/graph_decks.h>
#include <station_graph/graph_geometry.h>
#include <z13/components/editor/editor_camera.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/input/input_events.h>
#include <z13_settings/settings.h>

#include "editor_selection_commands.h"
#include "editor_tag.h"
#include "editor_world.h"

namespace z13::station_editor {

namespace {

namespace camera = z13::editor::camera;
using z13::editor::EditorCamera;
using z13::editor::EditorFinger;
using z13::editor::OrbitCamera;
using z13::fbs::input::Keycode;

constexpr std::size_t kPinchFingers = 2;
constexpr float kTapTravelPixels = 12.f;
// Before a graph is framed: the origin from about a hall's distance, tipped to look from above.
OrbitCamera StartView() {
  return {.distance = 80.f, .yaw_degrees = 35.f, .pitch_degrees = 55.f};
}

struct EditorCameraCommand {
  using Command = z13::Command<std::string,
                               "Switches the editor's orbit camera on, framing the graph, or off when it is on. "
                               "Right drag pans, middle drag orbits, the wheel zooms; tap to pick, two fingers pan, pinch and turn.",
                               Tags<kDebugTag, kEditorTag>>;
};

struct EditorSliceCommand {
  using Command = z13::Command<std::string,
                               "Cuts the view at the next deck below (step -1) or above (step 1), so the ceilings do "
                               "not hide it from above; past the highest deck the view is whole again.",
                               Tags<kDebugTag, kEditorTag>>;
  int step {};
};

camera::DistanceLimits LimitsOf(const z13::EditorCameraTuning& tuning) {
  return {.min = tuning.min_distance_cells, .max = tuning.max_distance_cells};
}

// The loaded graph in view, or `from` when there is none.
OrbitCamera Framing(flecs::world world, const OrbitCamera& from, const z13::EditorCameraTuning& tuning) {
  const auto editor = LoadedEditor(world);
  if (!editor || editor->get().graph().nodes.empty()) {
    return from;
  }
  const auto& graph = editor->get().graph();
  Eigen::Vector3i low = Eigen::Vector3i::Constant(std::numeric_limits<int>::max());
  Eigen::Vector3i high = Eigen::Vector3i::Constant(std::numeric_limits<int>::lowest());
  for (const auto& node : graph.nodes) {
    const auto cells = z13::editor::graph::CellsOfRoom(node, editor->get().schema());
    low = low.cwiseMin(cells.min);
    high = high.cwiseMax(cells.min + cells.extent);
  }
  return camera::Framed(from, low.cast<float>(), (high - low).cast<float>(), tuning.fov_degrees, LimitsOf(tuning));
}

void Toggle(flecs::world world, ReplyOf<EditorCameraCommand>& reply) {
  auto& state = world.get_mut<EditorCamera>();
  const auto& tuning = world.get<z13::EditorCameraTuning>();
  const bool on = !state.active;
  const bool tool_opened = on && state.tool_opened;
  const bool cursor_was_free = on ? world.has<z13::gameplay::FreeCursor>() : state.cursor_was_free;
  state = EditorCamera {.active = on,
                        .tool_opened = tool_opened,
                        .cursor_was_free = cursor_was_free,
                        .orbit = on ? Framing(world, state.orbit, tuning) : state.orbit,
                        .screen_pixels = state.screen_pixels};
  if (on) {
    world.add<z13::gameplay::FreeCursor>();
  } else if (!cursor_was_free) {
    world.remove<z13::gameplay::FreeCursor>();
  }
  reply.Succeed(on ? "the orbit camera is on" : "the orbit camera is off");
}

void Slice(flecs::world world, const EditorSliceCommand& request, ReplyOf<EditorSliceCommand>& reply) {
  auto& state = world.get_mut<EditorCamera>();
  const auto editor = LoadedEditor(world);
  if (!state.active || !editor) {
    reply.Fail(state.active ? std::string(kNoGraph) : "switch the orbit camera on first (editor_camera)");
    return;
  }
  const auto cuts = z13::editor::graph::DeckCuts(editor->get().graph(), editor->get().schema());
  state.slice_cells = z13::editor::graph::SteppedCut(cuts, state.slice_cells, request.step);
  reply.Succeed(state.slice_cells ? std::format("the view is cut at {} cells", *state.slice_cells) : "the view is whole");
}

void OnMouseDown(flecs::iter& it, size_t, const z13::input::MouseButtonDownEvent& event, EditorCamera& state,
                 const z13::EditorCameraTuning& tuning) {
  if (!state.active || it.world().has<z13::gameplay::Pause>()) {
    return;
  }
  switch (event.button) {
    case Keycode::MOUSE_BUTTON_RIGHT:
      state.pan_held = true;
      break;
    case Keycode::MOUSE_BUTTON_MIDDLE:
      state.orbit_held = true;
      break;
    case Keycode::MOUSE_WHEEL_UP:
      state.orbit = camera::Zoomed(state.orbit, camera::NotchFactor(tuning.zoom_per_notch, true), LimitsOf(tuning));
      break;
    case Keycode::MOUSE_WHEEL_DOWN:
      state.orbit = camera::Zoomed(state.orbit, camera::NotchFactor(tuning.zoom_per_notch, false), LimitsOf(tuning));
      break;
    default:
      break;
  }
}

void OnMouseUp(const z13::input::MouseButtonUpEvent& event, EditorCamera& state) {
  if (event.button == Keycode::MOUSE_BUTTON_RIGHT) {
    state.pan_held = false;
  } else if (event.button == Keycode::MOUSE_BUTTON_MIDDLE) {
    state.orbit_held = false;
  }
}

void OnMouseMove(const z13::input::MouseMoveEvent& event, EditorCamera& state, const z13::EditorCameraTuning& tuning) {
  const Eigen::Vector2f drag(static_cast<float>(event.delta.x), static_cast<float>(event.delta.y));
  if (state.active && state.pan_held) {
    state.orbit = camera::Panned(state.orbit, drag, tuning.pan_per_pixel);
  }
  if (state.active && state.orbit_held) {
    state.orbit = camera::Orbited(state.orbit, drag, tuning.orbit_degrees_per_pixel);
  }
}

void OnTouchDown(const z13::input::TouchDownEvent& event, EditorCamera& state) {
  if (!state.active) {
    return;
  }
  if (state.fingers.empty()) {
    state.tap_start = event.position;
  } else {
    state.tap_start.reset();
  }
  state.fingers.push_back({.finger = event.finger, .position = event.position});
}

bool WithinTapTravel(const EditorCamera& state, const Eigen::Vector2f& position) {
  return state.tap_start && (position - *state.tap_start).squaredNorm() <= kTapTravelPixels * kTapTravelPixels;
}

void OnTouchMove(const z13::input::TouchMoveEvent& event, EditorCamera& state, const z13::EditorCameraTuning& tuning) {
  const auto moved = std::ranges::find(state.fingers, event.finger, &EditorFinger::finger);
  if (moved == state.fingers.end()) {
    return;
  }
  if (!WithinTapTravel(state, event.position)) {
    state.tap_start.reset();
  }
  const std::vector<EditorFinger> before = state.fingers;
  moved->position = event.position;
  if (state.fingers.size() != kPinchFingers) {
    return;
  }
  const camera::Gesture gesture = camera::TwoFingerGesture(before[0].position, before[1].position,
                                                           state.fingers[0].position, state.fingers[1].position);
  state.orbit = camera::Panned(state.orbit, gesture.pan_pixels, tuning.pan_per_pixel);
  state.orbit = camera::Zoomed(state.orbit, gesture.zoom_factor, LimitsOf(tuning));
  state.orbit = camera::Turned(state.orbit, gesture.twist_degrees);
}

void OnTouchUp(flecs::iter& it, size_t, const z13::input::TouchUpEvent& event, EditorCamera& state) {
  if (std::erase_if(state.fingers, [&event](const EditorFinger& finger) { return finger.finger == event.finger; }) == 0) {
    return;
  }
  const bool pick = state.active && !event.cancelled && WithinTapTravel(state, event.position);
  state.tap_start.reset();
  if (pick) {
    SubmitPixelPick(it.world(), event.position.cast<int>());
  }
}

void RegisterSystems(flecs::world world) {
  world.observer<const z13::input::MouseButtonDownEvent, EditorCamera, const z13::EditorCameraTuning>(
           "EditorCameraSystem::OnMouseDown")
      .event<z13::input::SystemInputEventType>()
      .each(OnMouseDown);
  world.observer<const z13::input::MouseButtonUpEvent, EditorCamera>("EditorCameraSystem::OnMouseUp")
      .event<z13::input::SystemInputEventType>()
      .each(OnMouseUp);
  world.observer<const z13::input::MouseMoveEvent, EditorCamera, const z13::EditorCameraTuning>(
           "EditorCameraSystem::OnMouseMove")
      .event<z13::input::SystemInputEventType>()
      .each(OnMouseMove);
  world.observer<const z13::input::TouchDownEvent, EditorCamera>("EditorCameraSystem::OnTouchDown")
      .event<z13::input::SystemInputEventType>()
      .each(OnTouchDown);
  world.observer<const z13::input::TouchMoveEvent, EditorCamera, const z13::EditorCameraTuning>(
           "EditorCameraSystem::OnTouchMove")
      .event<z13::input::SystemInputEventType>()
      .each(OnTouchMove);
  world.observer<const z13::input::TouchUpEvent, EditorCamera>("EditorCameraSystem::OnTouchUp")
      .event<z13::input::SystemInputEventType>()
      .each(OnTouchUp);

  CommandSystem<EditorCameraCommand>(
      world, "EditorCommands::Camera",
      [](auto& builder) { builder.template write<EditorCamera>().template write<z13::gameplay::FreeCursor>(); },
      [](flecs::iter& it, size_t, const EditorCameraCommand&, ReplyOf<EditorCameraCommand>& reply) {
        Toggle(it.world(), reply);
      });
  CommandSystem<EditorSliceCommand>(
      world, "EditorCommands::Slice", [](auto& builder) { builder.template write<EditorCamera>(); },
      [](flecs::iter& it, size_t, const EditorSliceCommand& request, ReplyOf<EditorSliceCommand>& reply) {
        Slice(it.world(), request, reply);
      });
}

}  // namespace

void CloseEditorCamera(flecs::world world, bool tool_only) {
  auto* camera = world.try_get_mut<EditorCamera>();
  if (!camera || !camera->active || (tool_only && !camera->tool_opened)) {
    return;
  }
  const bool cursor_was_free = camera->cursor_was_free;
  camera->active = false;
  camera->tool_opened = false;
  camera->pan_held = false;
  camera->orbit_held = false;
  camera->fingers.clear();
  camera->tap_start.reset();
  if (!cursor_was_free) {
    world.remove<z13::gameplay::FreeCursor>();
  }
}

void EditorCameraSystem::Register(flecs::world& world) {
  z13::OnRegisterComponents(world, [](flecs::world& w) {
    flecs_tools::RegisterComponent<EditorCamera>(w);
    flecs_tools::RegisterComponent<z13::EditorCameraTuning>(w);
    flecs_tools::RegisterComponent<EditorCameraCommand>(w);
    flecs_tools::RegisterComponent<EditorSliceCommand>(w);
  });
  z13::OnInitSystems(world, [](flecs::world& w) {
    w.set(EditorCamera {.orbit = StartView()});
    w.add<z13::EditorCameraTuning>();
    RegisterSystems(w);
  });
}

}  // namespace z13::station_editor
