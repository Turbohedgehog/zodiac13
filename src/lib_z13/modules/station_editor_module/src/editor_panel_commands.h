/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <lib_core/commands/command.h>

#include "editor_tag.h"

namespace z13::station_editor {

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

struct ProfileVertexPosition {
  std::int64_t x {};
  std::int64_t y {};
};

struct ProfileVertexMoveCommand {
  using Command = z13::Command<std::string, "Moves a profile vertex from the profile canvas.", Tags<>>;
  std::int64_t vertex {};
  ProfileVertexPosition position;
};

struct ProfileVertexInsertCommand {
  using Command = z13::Command<std::string, "Inserts a profile vertex from the profile canvas.", Tags<>>;
  std::optional<std::int64_t> after_edge;
  ProfileVertexPosition position;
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

struct EditorUndoCommand {
  using Command = z13::Command<std::string, "Takes back the last edit.", Tags<kDebugTag, kEditorTag>>;
};

struct EditorRedoCommand {
  using Command = z13::Command<std::string, "Repeats the edit the last undo took back.",
                               Tags<kDebugTag, kEditorTag>>;
};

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

}  // namespace z13::station_editor
