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

#include <primitives/blueprint.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <span>

#include <flatbuffers/idl.h>
#include <flatbuffers/reflection.h>

#include <blueprint_generated.h>
#include <primitives/palette.h>
#include <primitives/panel_prism.h>
#include <primitives/triangle_panel.h>

namespace z13::building::primitives {

namespace {

namespace fbs_station = fbs::station;

using z13::station::Orientation;

static_assert(static_cast<size_t>(fbs_station::Orientation::MAX) == static_cast<size_t>(Orientation::kFaceNegZUpNegY));
static_assert(static_cast<size_t>(fbs_station::WallAxis::MAX) == static_cast<size_t>(z13::station::WallAxis::kZ));
static_assert(static_cast<size_t>(fbs_station::WallDiagonal::MAX) ==
              static_cast<size_t>(z13::station::WallDiagonal::kTipToBase));
static_assert(static_cast<size_t>(fbs_station::OpeningKind::MAX) ==
              static_cast<size_t>(z13::station::OpeningKind::kPassage));

std::expected<fbs_station::BlueprintT, std::string> ParseSource(std::string_view json) {
  flatbuffers::Parser parser;
  if (!parser.Deserialize(reflection::GetSchema(fbs_station::BlueprintBinarySchema::data()))) {
    return std::unexpected("blueprint: failed to deserialize the binary schema");
  }
  if (!parser.Parse(std::string(json).c_str())) {
    return std::unexpected(std::format("blueprint: {}", parser.error_));
  }
  fbs_station::BlueprintT source;
  fbs_station::GetBlueprint(parser.builder_.GetBufferPointer())->UnPackTo(&source);
  return source;
}

using BlockEntries = std::vector<std::unique_ptr<fbs_station::BlueprintBlockT>>;
using WallEntries = std::vector<std::unique_ptr<fbs_station::BlueprintWallT>>;

std::expected<z13::station::Block, std::string> OutlinePanel(
    std::span<const fbs_station::Cell> outline, const Palette& palette) {
  if (outline.size() < kTriangleCorners || outline.size() > kSectionCorners) {
    return std::unexpected("a panel outline needs three or four corners");
  }
  const int z = outline.front().z();
  if (z == std::numeric_limits<int>::max()) {
    return std::unexpected("the panel thickness extends beyond the grid");
  }
  std::array<PrismCorner, kSectionCorners> prism;
  int winding = 0;
  for (size_t i = 0; i < outline.size(); ++i) {
    const auto& a = outline[i];
    const auto& b = outline[(i + 1) % outline.size()];
    const auto& c = outline[(i + 2) % outline.size()];
    constexpr int64_t kMaxPanelSpan = std::numeric_limits<uint16_t>::max();
    const int64_t dx = int64_t{b.x()} - a.x();
    const int64_t dy = int64_t{b.y()} - a.y();
    const int64_t next_x = int64_t{c.x()} - b.x();
    const int64_t next_y = int64_t{c.y()} - b.y();
    if (a.z() != z || std::max({std::abs(dx), std::abs(dy), std::abs(next_x), std::abs(next_y)}) > kMaxPanelSpan) {
      return std::unexpected("panel outline must be horizontal and fit within the panel size limits");
    }
    const int64_t cross = dx * next_y - dy * next_x;
    const int turn = (cross > 0) - (cross < 0);
    if (turn == 0 || (winding != 0 && winding != turn)) {
      return std::unexpected("panel outline must be strictly convex");
    }
    winding = turn;
    prism[i] = {.plan = {a.x(), a.y()}, .from = z, .to = z + 1};
  }
  return PrismBlock({.x_axis = 0, .y_axis = 2, .z_axis = 1}, std::span(prism).first(outline.size()), palette);
}

std::expected<z13::station::Block, std::string> OutwardPanel(
    std::span<const fbs_station::Cell> outline, const Palette& palette) {
  if (outline.size() != kTriangleCorners) {
    return std::unexpected("an outward panel needs three corners");
  }
  Triangle triangle;
  for (size_t i = 0; i < outline.size(); ++i) {
    triangle[i] = {outline[i].x(), outline[i].y(), outline[i].z()};
    const auto offset = triangle[i].cast<int64_t>() - triangle.front().cast<int64_t>();
    if (offset.cwiseAbs().maxCoeff() > palette.max_size_cells ||
        triangle[i].minCoeff() < std::numeric_limits<int>::min() + palette.max_size_cells ||
        triangle[i].maxCoeff() > std::numeric_limits<int>::max() - palette.max_size_cells) {
      return std::unexpected("the panel triangle exceeds grid or panel limits");
    }
  }
  const auto axis = ThickeningAxisOf(triangle);
  if (!axis) {
    return std::unexpected("the panel triangle has no area");
  }
  const int sign = TriangleNormal(triangle)[*axis] > 0 ? 1 : -1;
  const int x_axis = *axis == 0 ? 1 : 0;
  const int z_axis = *axis == 2 ? 1 : 2;
  std::array<PrismCorner, kTriangleCorners> prism;
  for (size_t i = 0; i < triangle.size(); ++i) {
    const auto& point = triangle[i];
    prism[i] = {.plan = {point[x_axis], point[z_axis]}, .from = point[*axis], .to = point[*axis] + sign};
  }
  return PrismBlock({.x_axis = x_axis, .y_axis = *axis, .z_axis = z_axis}, prism, palette);
}

std::expected<std::vector<z13::station::Block>, std::string> BlocksOf(
    const BlockEntries& entries, const Palette& palette, z13::station::GridId grid) {
  std::vector<z13::station::Block> blocks;
  blocks.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    const fbs_station::BlueprintBlockT& entry = *entries[i];
    if (!entry.panel_outline.empty() || entry.panel_outward) {
      if (!entry.primitive.empty() || entry.cell || entry.size || entry.slant != 0 ||
          entry.orientation != fbs_station::Orientation::FacePosXUpPosZ) {
        return std::unexpected(std::format("blueprint: block {}: panel outline cannot be combined with block fields", i));
      }
      auto panel = entry.panel_outward ? OutwardPanel(entry.panel_outline, palette)
                                      : OutlinePanel(entry.panel_outline, palette);
      if (!panel) {
        return std::unexpected(std::format("blueprint: block {}: {}", i, panel.error()));
      }
      panel->grid = grid;
      blocks.push_back(*panel);
      continue;
    }
    const auto primitive = palette.Find(entry.primitive);
    if (!primitive) {
      return std::unexpected(std::format("blueprint: block {}: no primitive '{}' in the palette", i, entry.primitive));
    }
    if (!entry.cell || !entry.size) {
      return std::unexpected(std::format("blueprint: block {}: no cell or size", i));
    }
    // The JSON parser takes any number that fits the enum's ubyte.
    if (entry.orientation > fbs_station::Orientation::MAX) {
      return std::unexpected(std::format("blueprint: block {}: no orientation {}", i, static_cast<int>(entry.orientation)));
    }
    blocks.push_back({
        .spec = {.type_id = primitive->get().id,
                 .size = {entry.size->x(), entry.size->y(), entry.size->z()},
                 .orientation = static_cast<Orientation>(entry.orientation),
                 .slant = entry.slant},
        .cell = {entry.cell->x(), entry.cell->y(), entry.cell->z()},
        .grid = grid,
    });
  }
  return blocks;
}

std::expected<std::vector<WallGeometry>, std::string> WallsOf(const WallEntries& entries) {
  std::vector<WallGeometry> walls;
  walls.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    const fbs_station::BlueprintWallT& entry = *entries[i];
    if (!entry.node_a || !entry.node_b) {
      return std::unexpected(std::format("blueprint: wall {}: no nodes", i));
    }
    walls.push_back({
        .node_a = {entry.node_a->x(), entry.node_a->y(), entry.node_a->z()},
        .node_b = {entry.node_b->x(), entry.node_b->y(), entry.node_b->z()},
        .stick_a = {.axis = static_cast<z13::station::WallAxis>(entry.axis_a), .length = entry.length_a},
        .stick_b = {.axis = static_cast<z13::station::WallAxis>(entry.axis_b), .length = entry.length_b},
        .thickness = entry.thickness,
        .diagonal = static_cast<z13::station::WallDiagonal>(entry.diagonal),
    });
  }
  return walls;
}

std::vector<std::vector<z13::station::WallOpening>> OpeningsOf(const WallEntries& entries) {
  std::vector<std::vector<z13::station::WallOpening>> openings;
  openings.reserve(entries.size());
  for (const auto& wall : entries) {
    std::vector<z13::station::WallOpening>& of_wall = openings.emplace_back();
    for (const auto& entry : wall->openings) {
      of_wall.push_back({.kind = static_cast<z13::station::OpeningKind>(entry->kind),
                         .offset = entry->offset,
                         .width = entry->width,
                         .sill = entry->sill,
                         .height = entry->height});
    }
  }
  return openings;
}

}  // namespace

std::expected<std::vector<z13::station::Block>, std::string> ParseBlueprint(
    std::string_view json, const Palette& palette) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return BlocksOf(parsed->blocks, palette, z13::station::kMainGrid);
}

std::expected<std::vector<WallGeometry>, std::string> ParseBlueprintWalls(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return WallsOf(parsed->walls);
}

std::expected<std::vector<std::vector<z13::station::WallOpening>>, std::string> ParseBlueprintOpenings(
    std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return OpeningsOf(parsed->walls);
}

std::expected<std::vector<BlueprintGridPart>, std::string> ParseBlueprintGrids(
    std::string_view json, const Palette& palette) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  std::vector<BlueprintGridPart> grids;
  for (size_t i = 0; i < parsed->grids.size(); ++i) {
    const fbs_station::BlueprintGridT& entry = *parsed->grids[i];
    if (entry.id == z13::station::kMainGrid ||
        std::ranges::any_of(grids, [&entry](const BlueprintGridPart& other) { return other.grid.id == entry.id; })) {
      return std::unexpected(std::format("blueprint: grid {}: id {} is the main grid's or repeats", i, entry.id));
    }
    auto blocks = BlocksOf(entry.blocks, palette, entry.id);
    auto walls = WallsOf(entry.walls);
    if (!blocks || !walls) {
      return std::unexpected(std::format("grid {}: {}", entry.id, blocks ? walls.error() : blocks.error()));
    }
    const Eigen::Vector3i origin =
        entry.origin ? Eigen::Vector3i(entry.origin->x(), entry.origin->y(), entry.origin->z()) : Eigen::Vector3i::Zero();
    grids.push_back({.grid = {.id = entry.id,
                              .origin = origin,
                              .yaw_degrees = entry.yaw_degrees,
                              .pitch_degrees = entry.pitch_degrees,
                              .roll_degrees = entry.roll_degrees},
                     .blocks = std::move(*blocks),
                     .walls = std::move(*walls),
                     .openings = OpeningsOf(entry.walls)});
  }
  return grids;
}

std::expected<std::vector<z13::station::Dock>, std::string> ParseBlueprintDocks(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  const auto known = [&parsed](z13::station::GridId id) {
    return id == z13::station::kMainGrid ||
           std::ranges::any_of(parsed->grids, [id](const auto& grid) { return grid->id == id; });
  };
  const auto end = [](z13::station::GridId grid, const fbs_station::Cell* cell) {
    return z13::station::DockEnd {.grid = grid,
                                  .cell = cell ? Eigen::Vector3i(cell->x(), cell->y(), cell->z()) : Eigen::Vector3i::Zero()};
  };
  std::vector<z13::station::Dock> docks;
  for (size_t i = 0; i < parsed->docks.size(); ++i) {
    const fbs_station::BlueprintDockT& entry = *parsed->docks[i];
    if (!known(entry.a_grid) || !known(entry.b_grid)) {
      return std::unexpected(std::format("blueprint: dock {}: grid {} or {} is not in the blueprint", i, entry.a_grid,
                                         entry.b_grid));
    }
    docks.push_back({.a = end(entry.a_grid, entry.a_cell ? &*entry.a_cell : nullptr),
                     .b = end(entry.b_grid, entry.b_cell ? &*entry.b_cell : nullptr)});
  }
  return docks;
}

std::expected<std::vector<BlueprintConduit>, std::string> ParseBlueprintConduits(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  std::vector<BlueprintConduit> conduits;
  for (size_t i = 0; i < parsed->conduits.size(); ++i) {
    const fbs_station::BlueprintConduitT& entry = *parsed->conduits[i];
    const bool known = entry.grid == z13::station::kMainGrid ||
                       std::ranges::any_of(parsed->grids, [&entry](const auto& grid) { return grid->id == entry.grid; });
    if (!known || entry.length < 1) {
      return std::unexpected(std::format("blueprint: conduit {}: grid {} is not in the blueprint or length {} is not positive",
                                         i, entry.grid, entry.length));
    }
    conduits.push_back({.kind = entry.kind,
                        .grid = entry.grid,
                        .cell = entry.cell ? Eigen::Vector3i(entry.cell->x(), entry.cell->y(), entry.cell->z())
                                           : Eigen::Vector3i::Zero(),
                        .axis = static_cast<z13::conduit::ConduitAxis>(entry.axis),
                        .length = entry.length});
  }
  return conduits;
}

std::expected<std::vector<BlueprintLift>, std::string> ParseBlueprintLifts(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  const auto cell = [](const auto& value) {
    return value ? Eigen::Vector3i(value->x(), value->y(), value->z()) : Eigen::Vector3i::Zero().eval();
  };
  std::vector<BlueprintLift> lifts;
  for (size_t i = 0; i < parsed->lifts.size(); ++i) {
    const fbs_station::BlueprintLiftT& entry = *parsed->lifts[i];
    if (entry.trip_ticks == 0) {
      return std::unexpected(std::format("blueprint: lift {}: the trip takes no ticks", i));
    }
    lifts.push_back({.primitive = entry.primitive,
                     .size = cell(entry.size),
                     .lower = cell(entry.lower),
                     .upper = cell(entry.upper),
                     .lower_button = cell(entry.lower_button),
                     .upper_button = cell(entry.upper_button),
                     .trip_ticks = entry.trip_ticks});
  }
  return lifts;
}

namespace {

std::expected<z13::inventory::AccessSet, std::string> AccessSetOf(
    const std::vector<std::string>& names, size_t lock) {
  z13::inventory::AccessSet set {};
  for (const std::string& name : names) {
    const auto access = z13::inventory::ParseAccess(name);
    if (!access) {
      return std::unexpected(std::format("blueprint: lock {}: no access '{}'", lock, name));
    }
    set |= z13::inventory::AccessBit(*access);
  }
  return set;
}

}  // namespace

std::expected<std::vector<z13::inventory::AccessLock>, std::string> ParseBlueprintLocks(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  std::vector<z13::inventory::AccessLock> locks;
  for (size_t i = 0; i < parsed->locks.size(); ++i) {
    const fbs_station::BlueprintLockT& entry = *parsed->locks[i];
    const auto all = AccessSetOf(entry.required_all, i);
    const auto any = AccessSetOf(entry.required_any, i);
    if (!all || !any) {
      return std::unexpected(all ? any.error() : all.error());
    }
    locks.push_back({.grid = entry.grid,
                     .cell = entry.cell ? Eigen::Vector3i(entry.cell->x(), entry.cell->y(), entry.cell->z())
                                        : Eigen::Vector3i::Zero().eval(),
                     .required_all = *all,
                     .required_any = *any});
  }
  return locks;
}

std::expected<std::vector<BlueprintGravityZone>, std::string> ParseBlueprintGravityZones(std::string_view json) {
  const auto source = ParseSource(json);
  if (!source) {
    return std::unexpected(source.error());
  }
  const auto vector = [](const fbs_station::GravityZoneVector* value) -> Eigen::Vector3d {
    if (value == nullptr) {
      return Eigen::Vector3d::Zero();
    }
    return {value->x(), value->y(), value->z()};
  };

  std::vector<BlueprintGravityZone> zones;
  zones.reserve(source->gravity_zones.size());
  for (const auto& entry : source->gravity_zones) {
    const Eigen::Vector3d angles(entry->yaw_degrees, entry->pitch_degrees, entry->roll_degrees);
    BlueprintGravityZone result {.zone = {.id = static_cast<uint32_t>(zones.size()),
                                           .origin = vector(entry->origin.get()),
                                           .angles = angles,
                                           .gravity = vector(entry->gravity.get()),
                                           .height = entry->height,
                                           .transition_width = entry->transition_width}};
    for (const auto& point : entry->footprint) {
      result.footprint.emplace_back(point.x(), point.y());
    }
    const bool valid_footprint = result.footprint.size() >= 3 &&
                                 std::ranges::all_of(result.footprint, [](const auto& point) { return point.allFinite(); });
    const auto& zone = result.zone;
    const bool valid_pose = zone.origin.allFinite() && zone.angles.allFinite() && zone.gravity.allFinite();
    const bool valid_prism = std::isfinite(zone.height) && zone.height > 0.0 &&
                             std::isfinite(zone.transition_width) && zone.transition_width >= 0.0;
    if (!valid_footprint || !valid_pose || !valid_prism) {
      return std::unexpected(std::format("blueprint: invalid gravity zone {}", zone.id));
    }
    zones.push_back(std::move(result));
  }
  return zones;
}

std::expected<bool, std::string> ParseBlueprintDoorsOpen(std::string_view json) {
  const auto parsed = ParseSource(json);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return parsed->doors_open;
}

}  // namespace z13::building::primitives
