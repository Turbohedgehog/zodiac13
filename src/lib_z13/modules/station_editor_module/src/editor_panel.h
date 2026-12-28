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

#include <z13/components/editor/editor_view.h>
#include <z13/components/gui/gui_panels.h>

namespace z13::station_editor {

struct ProfileDraft;

inline constexpr std::string_view kProfilePanelId = "station_profile";
inline constexpr std::string_view kEditorPanelId = "station_editor";

// The editor's window as a panel: undo and pick, the rooms and edges to pick from, and for the one picked its box and
// its properties by the schema. Every widget asks one editor command.
z13::gui::Panel BuildEditorPanel(const z13::editor::EditorView& view, bool graph_shown);

z13::gui::Panel BuildProfilePanel(const ProfileDraft& draft, bool camera_on);

}  // namespace z13::station_editor
