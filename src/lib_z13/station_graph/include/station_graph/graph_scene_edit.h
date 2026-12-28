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

#include <optional>

#include <lib_core/utils/status.h>

#include "station_graph/graph.h"
#include "station_graph/property_schema.h"

namespace z13::editor::graph {

// Emitted synchronously by the editor and answered by the building module.
struct GraphSceneEdit {
  Graph graph;
  std::optional<Graph> previous;
  PropertySchema schema;
  Status result = std::unexpected("no station builder is available");
  bool validate_only {};
  bool prototype_profile {};
  std::optional<std::string> live_profile_scene;
};

}  // namespace z13::editor::graph
