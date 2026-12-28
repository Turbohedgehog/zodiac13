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

#include "build_validation.h"

#include <algorithm>
#include <expected>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include <primitives_generated.h>

#include <primitives/occupancy.h>
#include <primitives/placement.h>

#include <lib_core/utils/status.h>
#include <primitives/palette.h>

#include "block_entities.h"
#include "blueprint_walls.h"

namespace z13::building {

using z13::station::Block;
using z13::station::BlockSpec;
using z13::station::kCellSize;

namespace {

using z13::building::primitives::CellBox;

bool Intersects(const PlayerSphere& player, const CellBox& cells) {
  const Eigen::Vector3f min = cells.min.cast<float>() * kCellSize;
  const Eigen::Vector3f max = cells.End().cast<float>() * kCellSize;
  const Eigen::Vector3f closest = player.center.cwiseMax(min).cwiseMin(max);
  return (closest - player.center).squaredNorm() < player.radius * player.radius;
}

enum class BuildFailureKind { kOther, kOccupied };

struct BuildFailure {
  std::string message;
  BuildFailureKind kind {BuildFailureKind::kOther};
};

std::expected<void, BuildFailure> CheckBuild(
    const Block& block, const BuildView& view,
    z13::station::BrushPreview::Kind kind = z13::station::BrushPreview::Kind::kBuild,
    std::span<const grid::BlockId> ignored = {}) {
  const grid::BlockIndex& index = view.index;
  const BlockSpec& spec = block.spec;
  const auto primitive = view.palette.get().Find(spec.type_id);
  if (!primitive) {
    return std::unexpected(BuildFailure {std::format("unknown primitive {}", spec.type_id)});
  }
  const auto& limits = primitive->get();
  if ((spec.size.array() < limits.min_size.array()).any() || (spec.size.array() > limits.max_size.array()).any()) {
    return std::unexpected(BuildFailure {std::format(
        "size {}x{}x{} outside the limits of '{}'", spec.size.x(), spec.size.y(), spec.size.z(), limits.name)});
  }

  if (!spec.HasCorners() && !limits.shape.AllowsSize(spec.size, spec.slant)) {
    return std::unexpected(BuildFailure {std::format(
        "size {}x{}x{} with slant {} doesn't fit the shape of '{}'", spec.size.x(), spec.size.y(), spec.size.z(),
        spec.slant, limits.name)});
  }

  const CellBox cells = z13::building::primitives::OccupiedCells(block);
  if (cells.extent.maxCoeff() > view.tuning.get().max_block_cells) {
    return std::unexpected(BuildFailure {std::format("longer than {} cells", view.tuning.get().max_block_cells)});
  }
  if (kind != z13::station::BrushPreview::Kind::kCutIn &&
      index.Overlaps(z13::building::primitives::ShapeOfBlock(block, view.palette), ignored)) {
    return std::unexpected(BuildFailure {"cells are taken", BuildFailureKind::kOccupied});
  }
  if (std::ranges::any_of(view.players, [&cells](const PlayerSphere& player) { return Intersects(player, cells); })) {
    return std::unexpected(BuildFailure {"a player is in the way"});
  }
  if (std::ranges::any_of(view.spawn_clearances, [&cells](const CellBox& clearance) { return clearance.Overlaps(cells); })) {
    return std::unexpected(BuildFailure {"players spawn there"});
  }
  if (limits.Has(z13::building::primitives::PrimitiveFlags::Spawn) && index.Overlaps(SpawnClearance(block, view.tuning))) {
    return std::unexpected(BuildFailure {"no room above the spawn point"});
  }
  return {};
}

}  // namespace

Status ValidateBuild(
    const Block& block, const BuildView& view, z13::station::BrushPreview::Kind kind,
    std::span<const grid::BlockId> ignored) {
  auto result = CheckBuild(block, view, kind, ignored);
  if (!result) {
    return std::unexpected(std::move(result.error().message));
  }
  return {};
}

Status ValidateBlueprint(
    std::span<const Block> blocks, const z13::building::primitives::Palette& palette, const BuildingTuning& tuning,
    std::span<const Block> wall_panels) {
  grid::BlockIndex index(tuning.index_chunk_cells);
  std::vector<CellBox> spawn_clearances;
  std::vector<grid::BlockId> outlined_panels;
  for (size_t i = 0; i < blocks.size(); ++i) {
    const Block& block = blocks[i];
    // Like walls built from shared nodes, outlined panels can share cells along an oblique seam.
    const auto seams = block.spec.HasCorners() ? std::span<const grid::BlockId>(outlined_panels)
                                               : std::span<const grid::BlockId> {};
    const BuildView view {
        .palette = palette, .index = index, .tuning = tuning, .players = {}, .spawn_clearances = spawn_clearances};
    if (const Status valid = ValidateBuild(block, view, z13::station::BrushPreview::Kind::kBuild, seams); !valid) {
      return std::unexpected(std::format("block {}: {}", i, valid.error()));
    }
    index.Insert(i, z13::building::primitives::ShapeOfBlock(block, palette));
    if (block.spec.HasCorners()) {
      outlined_panels.push_back(i);
    }
    if (palette.Find(block.spec.type_id)->get().Has(z13::building::primitives::PrimitiveFlags::Spawn)) {
      spawn_clearances.push_back(SpawnClearance(block, tuning));
    }
  }
  const BuildView view {
      .palette = palette, .index = index, .tuning = tuning, .players = {}, .spawn_clearances = spawn_clearances};
  for (size_t i = 0; i < wall_panels.size(); ++i) {
    if (const auto valid = CheckBuild(wall_panels[i], view); !valid) {
      if (valid.error().kind == BuildFailureKind::kOccupied) {
        const auto wall = z13::building::primitives::ShapeOfBlock(wall_panels[i], palette);
        for (std::size_t j = 0; j < blocks.size(); ++j) {
          if (wall.Overlaps(z13::building::primitives::ShapeOfBlock(blocks[j], palette))) {
            const auto& cell = blocks[j].cell;
            return std::unexpected(std::format("wall panel {} overlaps block {} at ({}, {}, {})",
                                               i, j, cell.x(), cell.y(), cell.z()));
          }
        }
      }
      return std::unexpected(std::format("wall panel {}: {}", i, valid.error().message));
    }
  }
  return {};
}

Status ValidateBlueprintGrids(std::span<const primitives::BlueprintGridPart> grids,
                              const primitives::Palette& palette, const BuildingTuning& tuning) {
  for (const auto& part : grids) {
    auto panels = BlueprintPanels(part.walls, palette, tuning, part.openings);
    if (!panels) {
      return std::unexpected(std::format("grid {}: {}", part.grid.id, panels.error()));
    }
    for (auto& panel : *panels) {
      panel.grid = part.grid.id;
    }
    if (const Status valid = ValidateBlueprint(part.blocks, palette, tuning, *panels); !valid) {
      return std::unexpected(std::format("grid {}: {}", part.grid.id, valid.error()));
    }
  }
  return {};
}

Status ValidateDestroy(
    const Block& block, const z13::building::primitives::Palette& palette, int spawn_points) {
  const auto primitive = palette.Find(block.spec.type_id);
  if (primitive && primitive->get().Has(z13::building::primitives::PrimitiveFlags::Spawn) && spawn_points <= 1) {
    return std::unexpected(std::string {"the last spawn point"});
  }
  return {};
}

}  // namespace z13::building
