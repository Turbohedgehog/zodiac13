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

#include <flecs.h>

namespace z13::station_editor {

// The editor's orbit camera: `editor_camera` switches it on and off, the pointer works it while it is on.
class EditorCameraSystem {
 public:
  static void Register(flecs::world& world);
};

// Closes the orbit view and restores the cursor state from before it opened.
// When tool_only is set, a manually opened camera is left alone.
void CloseEditorCamera(flecs::world world, bool tool_only);

}  // namespace z13::station_editor
