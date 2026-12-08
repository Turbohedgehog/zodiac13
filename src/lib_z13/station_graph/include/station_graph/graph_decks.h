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
#include <vector>

#include "station_graph/graph.h"
#include "station_graph/property_schema.h"

namespace z13::editor::graph {

// Ascending cut heights in cells, below the tallest room's ceiling on each deck.
std::vector<float> DeckCuts(const Graph& graph, const PropertySchema& schema);

// Steps down to the lowest cut or up past the highest to disable the cut.
// If `current` is between cuts, start from the next higher one.
std::optional<float> SteppedCut(const std::vector<float>& cuts, std::optional<float> current, int step);

}  // namespace z13::editor::graph
