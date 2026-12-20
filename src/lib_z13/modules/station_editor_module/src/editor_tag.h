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

#include <lib_core/commands/command.h>
#include <z13/components/editor/editor_view.h>

namespace z13::station_editor {

// The commands that edit the station graph (docs/station-editor-plan.md).
inline constexpr z13::FixedText kEditorTag("editor");
inline constexpr std::string_view kGraphLayerName = "graph";
inline constexpr std::string_view kEditorGraphOverlayCommand = "editor_graph_overlay";
inline constexpr std::string_view kEditorApplyCommand = "editor_apply_graph";
static_assert(kEditorTag.View() == z13::editor::kEditorTagName);

}  // namespace z13::station_editor
