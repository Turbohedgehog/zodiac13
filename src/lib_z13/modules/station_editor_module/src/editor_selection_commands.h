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

#include <Eigen/Core>
#include <flecs.h>

namespace z13::station_editor {

// `editor_select` and `editor_pick`, which set `EditorView::selected`.
void RegisterEditorSelectionComponents(flecs::world world);
void RegisterEditorSelectionSystems(flecs::world world);
void SubmitPixelPick(flecs::world world, const Eigen::Vector2i& pixel);

}  // namespace z13::station_editor
