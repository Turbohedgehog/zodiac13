// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#pragma once

#include "graph_blueprint.h"

#include <span>

#include <primitives/blueprint.h>

namespace z13::building {

// Trim only the graph-generated floor and ceiling rectangles against the occupied cells of wall panels.
void ClipGraphSlabs(building::primitives::BlueprintGridPart& part, editor::graph::GeneratedSlabRange slabs,
                    std::span<const station::Block> panels,
                    const building::primitives::Palette& palette);

}  // namespace z13::building
