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

#include "input_publisher.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <Eigen/Dense>
#include <SDL3/SDL.h>
#include <flecs.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <lib_core/utils/flecs_utils.h>
#include <lib_core/world/components.h>
#include <lib_core/world/lifecycle.h>

#include <z13/components/editor/editor_camera.h>
#include <z13/components/editor/editor_view.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/input/input_events.h>
#include <z13/components/input/input_event_emitter.h>

#include <input_config_generated.h>

#include <raylib_module/raylib_components.h>

#include "gui/console_state.h"
#include "gui/console_window.h"
#include "platform/sdl_platform.h"

namespace z13::raylib {

namespace {

namespace zkey = z13::fbs::input;

constexpr std::string_view kInputSourceName = "z13::raylib::InputEventSource";

// SDL keycode -> z13 Keycode. The z13 enum names mirror SDL's, so this is a
// straight rename table.
constexpr auto kKeyMap = std::to_array<std::pair<SDL_Keycode, zkey::Keycode>>({
      {SDLK_A, zkey::Keycode::KEY_A}, {SDLK_B, zkey::Keycode::KEY_B},
      {SDLK_C, zkey::Keycode::KEY_C}, {SDLK_D, zkey::Keycode::KEY_D},
      {SDLK_E, zkey::Keycode::KEY_E}, {SDLK_F, zkey::Keycode::KEY_F},
      {SDLK_G, zkey::Keycode::KEY_G}, {SDLK_H, zkey::Keycode::KEY_H},
      {SDLK_I, zkey::Keycode::KEY_I}, {SDLK_J, zkey::Keycode::KEY_J},
      {SDLK_K, zkey::Keycode::KEY_K}, {SDLK_L, zkey::Keycode::KEY_L},
      {SDLK_M, zkey::Keycode::KEY_M}, {SDLK_N, zkey::Keycode::KEY_N},
      {SDLK_O, zkey::Keycode::KEY_O}, {SDLK_P, zkey::Keycode::KEY_P},
      {SDLK_Q, zkey::Keycode::KEY_Q}, {SDLK_R, zkey::Keycode::KEY_R},
      {SDLK_S, zkey::Keycode::KEY_S}, {SDLK_T, zkey::Keycode::KEY_T},
      {SDLK_U, zkey::Keycode::KEY_U}, {SDLK_V, zkey::Keycode::KEY_V},
      {SDLK_W, zkey::Keycode::KEY_W}, {SDLK_X, zkey::Keycode::KEY_X},
      {SDLK_Y, zkey::Keycode::KEY_Y}, {SDLK_Z, zkey::Keycode::KEY_Z},
      {SDLK_0, zkey::Keycode::KEY_0}, {SDLK_1, zkey::Keycode::KEY_1},
      {SDLK_2, zkey::Keycode::KEY_2}, {SDLK_3, zkey::Keycode::KEY_3},
      {SDLK_4, zkey::Keycode::KEY_4}, {SDLK_5, zkey::Keycode::KEY_5},
      {SDLK_6, zkey::Keycode::KEY_6}, {SDLK_7, zkey::Keycode::KEY_7},
      {SDLK_8, zkey::Keycode::KEY_8}, {SDLK_9, zkey::Keycode::KEY_9},
      {SDLK_F1, zkey::Keycode::KEY_F1}, {SDLK_F2, zkey::Keycode::KEY_F2},
      {SDLK_F3, zkey::Keycode::KEY_F3}, {SDLK_F4, zkey::Keycode::KEY_F4},
      {SDLK_F5, zkey::Keycode::KEY_F5}, {SDLK_F6, zkey::Keycode::KEY_F6},
      {SDLK_F7, zkey::Keycode::KEY_F7}, {SDLK_F8, zkey::Keycode::KEY_F8},
      {SDLK_F9, zkey::Keycode::KEY_F9}, {SDLK_F10, zkey::Keycode::KEY_F10},
      {SDLK_F11, zkey::Keycode::KEY_F11}, {SDLK_F12, zkey::Keycode::KEY_F12},
      {SDLK_UP, zkey::Keycode::KEY_UP}, {SDLK_DOWN, zkey::Keycode::KEY_DOWN},
      {SDLK_LEFT, zkey::Keycode::KEY_LEFT}, {SDLK_RIGHT, zkey::Keycode::KEY_RIGHT},
      {SDLK_SPACE, zkey::Keycode::KEY_SPACE}, {SDLK_ESCAPE, zkey::Keycode::KEY_ESCAPE},
      // Android's back button.
      {SDLK_AC_BACK, zkey::Keycode::KEY_ESCAPE},
      {SDLK_RETURN, zkey::Keycode::KEY_RETURN}, {SDLK_TAB, zkey::Keycode::KEY_TAB},
      {SDLK_BACKSPACE, zkey::Keycode::KEY_BACKSPACE}, {SDLK_DELETE, zkey::Keycode::KEY_DELETE},
      {SDLK_INSERT, zkey::Keycode::KEY_INSERT}, {SDLK_HOME, zkey::Keycode::KEY_HOME},
      {SDLK_END, zkey::Keycode::KEY_END}, {SDLK_PAGEUP, zkey::Keycode::KEY_PAGEUP},
      {SDLK_PAGEDOWN, zkey::Keycode::KEY_PAGEDOWN},
      {SDLK_LSHIFT, zkey::Keycode::KEY_LSHIFT}, {SDLK_LCTRL, zkey::Keycode::KEY_LCTRL},
      {SDLK_LALT, zkey::Keycode::KEY_LALT}, {SDLK_RSHIFT, zkey::Keycode::KEY_RSHIFT},
      {SDLK_RCTRL, zkey::Keycode::KEY_RCTRL}, {SDLK_RALT, zkey::Keycode::KEY_RALT},
      {SDLK_MINUS, zkey::Keycode::KEY_MINUS}, {SDLK_EQUALS, zkey::Keycode::KEY_EQUALS},
      {SDLK_LEFTBRACKET, zkey::Keycode::KEY_LEFTBRACKET},
      {SDLK_RIGHTBRACKET, zkey::Keycode::KEY_RIGHTBRACKET},
      {SDLK_BACKSLASH, zkey::Keycode::KEY_BACKSLASH}, {SDLK_SEMICOLON, zkey::Keycode::KEY_SEMICOLON},
      {SDLK_APOSTROPHE, zkey::Keycode::KEY_QUOTE}, {SDLK_GRAVE, zkey::Keycode::KEY_BACKQUOTE},
      {SDLK_COMMA, zkey::Keycode::KEY_COMMA}, {SDLK_PERIOD, zkey::Keycode::KEY_PERIOD},
      {SDLK_SLASH, zkey::Keycode::KEY_SLASH},
      {SDLK_EXCLAIM, zkey::Keycode::KEY_EXCLAIM}, {SDLK_DBLAPOSTROPHE, zkey::Keycode::KEY_QUOTEDBL},
      {SDLK_HASH, zkey::Keycode::KEY_HASH}, {SDLK_PERCENT, zkey::Keycode::KEY_PERCENT},
      {SDLK_DOLLAR, zkey::Keycode::KEY_DOLLAR}, {SDLK_AMPERSAND, zkey::Keycode::KEY_AMPERSAND},
      {SDLK_LEFTPAREN, zkey::Keycode::KEY_LEFTPAREN}, {SDLK_RIGHTPAREN, zkey::Keycode::KEY_RIGHTPAREN},
      {SDLK_ASTERISK, zkey::Keycode::KEY_ASTERISK}, {SDLK_PLUS, zkey::Keycode::KEY_PLUS},
      {SDLK_COLON, zkey::Keycode::KEY_COLON}, {SDLK_LESS, zkey::Keycode::KEY_LESS},
      {SDLK_GREATER, zkey::Keycode::KEY_GREATER}, {SDLK_QUESTION, zkey::Keycode::KEY_QUESTION},
      {SDLK_AT, zkey::Keycode::KEY_AT}, {SDLK_CARET, zkey::Keycode::KEY_CARET},
      {SDLK_UNDERSCORE, zkey::Keycode::KEY_UNDERSCORE},
      {SDLK_CAPSLOCK, zkey::Keycode::KEY_CAPSLOCK}, {SDLK_PRINTSCREEN, zkey::Keycode::KEY_PRINTSCREEN},
      {SDLK_SCROLLLOCK, zkey::Keycode::KEY_SCROLLLOCK}, {SDLK_PAUSE, zkey::Keycode::KEY_PAUSE},
      {SDLK_NUMLOCKCLEAR, zkey::Keycode::KEY_NUMLOCKCLEAR},
      {SDLK_KP_DIVIDE, zkey::Keycode::KEY_KP_DIVIDE}, {SDLK_KP_MULTIPLY, zkey::Keycode::KEY_KP_MULTIPLY},
      {SDLK_KP_MINUS, zkey::Keycode::KEY_KP_MINUS}, {SDLK_KP_PLUS, zkey::Keycode::KEY_KP_PLUS},
      {SDLK_KP_ENTER, zkey::Keycode::KEY_KP_ENTER},
      {SDLK_KP_0, zkey::Keycode::KEY_KP_0}, {SDLK_KP_1, zkey::Keycode::KEY_KP_1},
      {SDLK_KP_2, zkey::Keycode::KEY_KP_2}, {SDLK_KP_3, zkey::Keycode::KEY_KP_3},
      {SDLK_KP_4, zkey::Keycode::KEY_KP_4}, {SDLK_KP_5, zkey::Keycode::KEY_KP_5},
      {SDLK_KP_6, zkey::Keycode::KEY_KP_6}, {SDLK_KP_7, zkey::Keycode::KEY_KP_7},
      {SDLK_KP_8, zkey::Keycode::KEY_KP_8}, {SDLK_KP_9, zkey::Keycode::KEY_KP_9},
      {SDLK_KP_PERIOD, zkey::Keycode::KEY_KP_PERIOD},
      {SDLK_LGUI, zkey::Keycode::KEY_LGUI}, {SDLK_RGUI, zkey::Keycode::KEY_RGUI},
});

std::optional<zkey::Keycode> ToKeycode(SDL_Keycode key) {
  const auto it = std::ranges::find(kKeyMap, key, &std::pair<SDL_Keycode, zkey::Keycode>::first);
  if (it == kKeyMap.end()) {
    return std::nullopt;
  }
  return it->second;
}

// Compact bitmask (bit0 Shift, bit1 Ctrl, bit2 Alt, bit3 GUI), not the raw
// 16-bit SDL_Keymod.
int8_t EncodeModifiers(SDL_Keymod mod) {
  int8_t result = 0;
  if ((mod & SDL_KMOD_SHIFT) != 0) {
    result |= 1 << 0;
  }
  if ((mod & SDL_KMOD_CTRL) != 0) {
    result |= 1 << 1;
  }
  if ((mod & SDL_KMOD_ALT) != 0) {
    result |= 1 << 2;
  }
  if ((mod & SDL_KMOD_GUI) != 0) {
    result |= 1 << 3;
  }
  return result;
}

zkey::Keycode MouseButtonToKeycode(Uint8 sdl_button) {
  switch (sdl_button) {
    case SDL_BUTTON_LEFT:
      return zkey::Keycode::MOUSE_BUTTON_LEFT;
    case SDL_BUTTON_RIGHT:
      return zkey::Keycode::MOUSE_BUTTON_RIGHT;
    case SDL_BUTTON_MIDDLE:
      return zkey::Keycode::MOUSE_BUTTON_MIDDLE;
    case SDL_BUTTON_X1:
      return zkey::Keycode::MOUSE_BUTTON_X1;
    case SDL_BUTTON_X2:
      return zkey::Keycode::MOUSE_BUTTON_X2;
    default:
      return zkey::Keycode::MOUSE_BUTTON_UNKNOWN;
  }
}

// Relative-mouse look during gameplay; a free cursor while paused, while the GUI wants it or while the console is down.
bool CursorShown(flecs::world world, const gui::ConsoleState* console) {
  const auto* editor = world.try_get<z13::editor::EditorView>();
  return world.has<z13::gameplay::Pause>() || world.has<z13::gameplay::FreeCursor>() ||
         (console != nullptr && console->open) || (editor != nullptr && editor->open);
}

// The console's key by position, so it is the same one on any layout (the ё key of a Russian one).
constexpr SDL_Scancode kConsoleScancode = SDL_SCANCODE_GRAVE;

// A touch on the console's button is the console's, not the game's.
bool OnConsoleButton(const gui::ConsoleState& console, const SDL_TouchFingerEvent& finger) {
  return console.button_area && console.button_area->contains(Eigen::Vector2f(finger.x, finger.y));
}

// SDL gives a finger's position as a fraction of the window.
z13::input::TouchEvent ToTouchEvent(const SDL_TouchFingerEvent& finger, const SdlPlatform& platform) {
  const Eigen::Vector2f screen_size = platform.Size().cast<float>();
  return {
      .finger = finger.fingerID,
      .position = Eigen::Vector2f(finger.x, finger.y).cwiseProduct(screen_size),
      .screen_size = screen_size,
  };
}

bool EditorUiActive(flecs::world world) {
  const auto* camera = world.try_get<z13::editor::EditorCamera>();
  const auto* view = world.try_get<z13::editor::EditorView>();
  return (camera && camera->active) || (view && view->open);
}

bool EditorGuiHasPointer(flecs::world world) {
  return EditorUiActive(world) && ImGui::GetIO().WantCaptureMouse;
}

bool EditorGuiHasTouch(flecs::world world, const z13::input::TouchEvent& touch) {
  if (!EditorUiActive(world)) {
    return false;
  }
  ImGuiWindow* hovered = nullptr;
  ImGuiWindow* under_moving = nullptr;
  ImGui::FindHoveredWindowEx({touch.position.x(), touch.position.y()}, false, &hovered, &under_moving);
  return hovered != nullptr;
}

void ReadInput(flecs::world world, SdlPlatform& platform, gui::ConsoleState* console) {
  // Pump here rather than in a separate system: same-phase order isn't
  // guaranteed, and a separate PumpEvents could run after this, one tick late.
  platform.PumpEvents();
  z13::WorldNoDeferGuard no_defer(world);
  flecs::entity source = world.entity(kInputSourceName.data());

  const std::vector<SDL_Event>& events = platform.FrameEvents();
  const bool touch_screen = gui::IsTouchScreen(world.try_get<z13::input::TouchControls>());
  for (const SDL_Event& event : events) {
    // The console takes the keyboard and the pointer while it is down; releases still reach the game, so no
    // key or finger stays held.
    const bool console_down = console != nullptr && console->open;
    const bool pointer_taken = console_down || EditorGuiHasPointer(world);
    switch (event.type) {
      case SDL_EVENT_KEY_DOWN:
        [[fallthrough]];
      case SDL_EVENT_KEY_UP: {
        if (event.key.scancode == kConsoleScancode) {
          if (console != nullptr && event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
            gui::ToggleConsole(*console, touch_screen);
            console->ignore_text = true;
          }
          break;
        }
        if (console_down && event.type == SDL_EVENT_KEY_DOWN) {
          break;
        }
        const auto code = ToKeycode(event.key.key);
        if (!code) {
          break;
        }
        z13::input::Keycode keycode{};
        keycode.code = *code;
        keycode.raw_code = static_cast<int32_t>(event.key.key);
        keycode.mod = EncodeModifiers(event.key.mod);
        keycode.repeat = event.key.repeat ? 1 : 0;
        if (event.type == SDL_EVENT_KEY_DOWN) {
          z13::input::EmitInputEvent(world, source, z13::input::KeyboardDownEvent{{keycode}});
        } else {
          z13::input::EmitInputEvent(world, source, z13::input::KeyboardUpEvent{{keycode}});
        }
        break;
      }
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        [[fallthrough]];
      case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (event.button.which == SDL_TOUCH_MOUSEID || (pointer_taken && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
          break;
        }
        z13::input::MouseButtonEvent button{};
        // event.button.{x,y}, not the frame's aggregated `position`, which would
        // report the frame-end position for a fast move-then-click.
        button.pos = {static_cast<int>(event.button.x), static_cast<int>(event.button.y)};
        button.button = MouseButtonToKeycode(event.button.button);
        button.clicks = event.button.clicks;
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          z13::input::EmitInputEvent(world, source, z13::input::MouseButtonDownEvent{button});
        } else {
          z13::input::EmitInputEvent(world, source, z13::input::MouseButtonUpEvent{button});
        }
        break;
      }
      case SDL_EVENT_MOUSE_WHEEL: {
        if (pointer_taken) {
          break;
        }
        // Whole notches (SDL sums a touchpad's fractions), each a press and a release.
        const zkey::Keycode notch =
            event.wheel.integer_y > 0 ? zkey::Keycode::MOUSE_WHEEL_UP : zkey::Keycode::MOUSE_WHEEL_DOWN;
        z13::input::MouseButtonEvent button {.pos = {static_cast<int>(event.wheel.mouse_x),
                                                     static_cast<int>(event.wheel.mouse_y)},
                                             .button = notch, .clicks = 1};
        for (int i = 0; i < std::abs(event.wheel.integer_y); ++i) {
          z13::input::EmitInputEvent(world, source, z13::input::MouseButtonDownEvent {button});
          z13::input::EmitInputEvent(world, source, z13::input::MouseButtonUpEvent {button});
        }
        break;
      }
      case SDL_EVENT_MOUSE_MOTION: {
        if (event.motion.which == SDL_TOUCH_MOUSEID || console_down) {
          break;
        }
        z13::input::EmitInputEvent(
            world, source,
            z13::input::MousePos{static_cast<int>(event.motion.x),
                                 static_cast<int>(event.motion.y)});
        const auto* editor = world.try_get<z13::editor::EditorView>();
        const auto* camera = world.try_get<z13::editor::EditorCamera>();
        if (editor && editor->open && !(camera && camera->active)) {
          break;
        }
        z13::input::MouseMoveEvent move{};
        move.delta = {static_cast<int>(event.motion.xrel), static_cast<int>(event.motion.yrel)};
        z13::input::EmitInputEvent(world, source, move);
        break;
      }
      case SDL_EVENT_FINGER_DOWN: {
        const auto touch = ToTouchEvent(event.tfinger, platform);
        if (console != nullptr && OnConsoleButton(*console, event.tfinger)) {
          if (!console->button_finger) {
            console->button_finger = touch.finger;
          }
          break;
        }
        if (console_down || EditorGuiHasTouch(world, touch)) {
          break;
        }
        z13::input::EmitInputEvent(world, source, z13::input::TouchDownEvent {touch});
        break;
      }
      case SDL_EVENT_FINGER_MOTION: {
        const auto touch = ToTouchEvent(event.tfinger, platform);
        if (console_down || (console != nullptr && console->button_finger == touch.finger)) {
          break;
        }
        z13::input::EmitInputEvent(world, source, z13::input::TouchMoveEvent {touch});
        break;
      }
      case SDL_EVENT_FINGER_UP:
        [[fallthrough]];
      case SDL_EVENT_FINGER_CANCELED: {
        const auto touch = ToTouchEvent(event.tfinger, platform);
        if (console != nullptr && console->button_finger == touch.finger) {
          console->button_finger.reset();
          if (event.type == SDL_EVENT_FINGER_UP && OnConsoleButton(*console, event.tfinger)) {
            gui::ToggleConsole(*console, touch_screen);
          }
          break;
        }
        const bool cancelled = event.type == SDL_EVENT_FINGER_CANCELED || console_down || EditorGuiHasTouch(world, touch);
        z13::input::EmitInputEvent(world, source, z13::input::TouchUpEvent {touch, cancelled});
        break;
      }
      case SDL_EVENT_WINDOW_FOCUS_GAINED:
        world.set(z13::gameplay::WindowFocusEvent{.has_focus = true});
        break;
      case SDL_EVENT_WINDOW_FOCUS_LOST:
        world.set(z13::gameplay::WindowFocusEvent{.has_focus = false});
        break;
      default:
        break;
    }
  }

  platform.SetRelativeMouse(!CursorShown(world, console));
}

void RegisterSystems(flecs::world world) {
  // .immediate(): ReadInput emits events synchronously (WorldNoDeferGuard), which
  // is only legal from a non-deferred system.
  world.system<const RaylibData, SdlPlatformData, gui::ConsoleState*>("InputPublisher::ReadInput")
      .kind<ReadEvents>()
      .read<z13::editor::EditorCamera>()
      .read<z13::editor::EditorView>()
      .immediate()
      .each([](flecs::iter& it, size_t, const RaylibData&, SdlPlatformData& platform_data,
               gui::ConsoleState* console) { ReadInput(it.world(), *platform_data.platform, console); });
}

void CreateDefaults(flecs::world world) {
  world.entity(kInputSourceName.data());
  // RaylibSystem::CreateDefaults runs first and may have already torn down SDL
  // (and called Core::Shutdown(), which only sets a pending flag) on init failure.
  SdlPlatform& platform = *world.get_mut<SdlPlatformData>().platform;
  if (!platform.IsReady()) {
    return;
  }
  platform.SetRelativeMouse(!CursorShown(world, world.try_get<gui::ConsoleState>()));
}

}  // namespace

void InputPublisher::Register(flecs::world& world) {
  OnInitSystems(world, RegisterSystems);

  OnInitWorldData(world, CreateDefaults);
}

}  // namespace z13::raylib
