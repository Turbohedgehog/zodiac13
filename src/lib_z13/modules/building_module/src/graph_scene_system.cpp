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

#include "graph_scene_system.h"
#include "graph_slab_clipping.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <graph_frames/gravity_field.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/world/lifecycle.h>
#include <primitives/palette.h>
#include <primitives/placement.h>
#include <primitives/station_assets.h>
#include <primitives/wall_bend.h>
#include <rooms/room_builder.h>
#include <rooms/room_cache.h>
#include <rooms/room_update.h>
#include <station_graph/graph_geometry.h>
#include <station_graph/graph_json.h>
#include <station_graph/graph_preview.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gameplay/net.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/station/block_changes.h>
#include <z13/components/station/conduit.h>
#include <z13/components/station/graph_replacement.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/spawn_point.h>
#include <z13/components/station/state_changes.h>
#include <z13/components/station/station_mode.h>
#include <z13_settings/building_tuning.h>

#include "block_entities.h"
#include "graph_route_blueprint.h"
#include "graph_station_blueprint.h"
#include "blueprint_walls.h"
#include "build_validation.h"
#include "graph_blueprint.h"
#include "graph_route_docks.h"
#include "graph_room_inserts.h"
#include "graph_scene_placement.h"
#include "wall_entities.h"

namespace z13::building {
namespace {

namespace graph = editor::graph;

template <class T>
void DestroyEntities(flecs::world world) {
  std::vector<flecs::entity> found;
  world.query<const T>().each([&](flecs::entity entity, const T&) { found.push_back(entity); });
  for (const auto& entity : found) {
    entity.destruct();
  }
}

void ReplaceGeometry(flecs::world world, flecs::entity grid, const primitives::BlueprintGridPart& blueprint,
                     const primitives::Palette& palette, const BuildingTuning& tuning,
                     const std::optional<graph_frames::Frame>& frame) {
  std::vector<std::pair<flecs::entity, station::Block>> blocks;
  world.query<const station::Block>().each([&](flecs::entity entity, const station::Block& block) {
    blocks.emplace_back(entity, block);
  });
  for (const auto& [entity, block] : blocks) {
    station::DestroyBlock(entity, block);
  }
  DestroyEntities<station::WallOpening>(world);
  DestroyEntities<station::WallSegment>(world);
  DestroyEntities<station::WallNode>(world);
  DestroyEntities<station::GravityZoneVertex>(world);
  DestroyEntities<station::GravityZone>(world);
  DestroyEntities<station::SpawnPoint>(world);

  grid.set(blueprint.grid);
  const Eigen::Isometry3f pose = station::GridToWorld(blueprint.grid);
  for (size_t i = 0; i < blueprint.blocks.size(); ++i) {
    const auto entity = CreateBlock(world, std::format("Station_{}", i), blueprint.blocks[i], palette, tuning);
    if (const auto* spawn = entity.try_get<station::SpawnPoint>()) {
      entity.set(station::SpawnPoint {.transform = pose.matrix() * spawn->transform});
    }
  }
  gameplay::SpawnNamer namer(StampNow(world, gameplay::kSceneSpawner));
  SpawnBlueprintWalls(world, namer, blueprint.walls, blueprint.openings);
  if (frame) {
    constexpr uint32_t kGraphGravityZone = 1;
    constexpr std::string_view kGraphGravityName = "GraphGravity";
    world.entity(kGraphGravityName.data())
        .add<flecs_tools::StateEntity>()
        .set(station::GravityZone {.id = kGraphGravityZone,
                                  .origin = frame->pose.translation(),
                                  .angles = {blueprint.grid.yaw_degrees, blueprint.grid.pitch_degrees,
                                             blueprint.grid.roll_degrees},
                                  .gravity = frame->gravity,
                                  .height = frame->height,
                                  .transition_width = frame->transition_width});
    for (uint32_t i = 0; i < frame->footprint.size(); ++i) {
      world.entity(std::format("{}_{}", kGraphGravityName, i).c_str())
          .add<flecs_tools::StateEntity>()
          .set(station::GravityZoneVertex {.zone = kGraphGravityZone, .index = i, .point = frame->footprint[i]});
    }
  }
}

std::expected<std::optional<graph_frames::Frame>, std::string> GravityFrame(
    const graph::Graph& graph, const station::Grid& grid) {
  if (graph.frames.empty()) {
    return std::nullopt;
  }
  const auto& source = graph.frames.front();
  graph_frames::Frame frame {.gravity = Eigen::Map<const Eigen::Vector3d>(source.gravity.data())};
  frame.pose.translation() = grid.origin.cast<double>() * station::kCellSize;
  frame.pose.linear() = station::GridRotation<double>(grid.yaw_degrees, grid.pitch_degrees, grid.roll_degrees);
  frame.height = source.height;
  frame.transition_width = source.transition_width;
  for (const auto& point : source.footprint) {
    frame.footprint.emplace_back(point.front(), point.back());
  }
  if (frame.footprint.size() < 3 || !std::isfinite(frame.height) || frame.height <= 0. ||
      !std::isfinite(frame.transition_width) || frame.transition_width < 0. || !frame.gravity.allFinite() ||
      std::ranges::any_of(frame.footprint, [](const auto& point) { return !point.allFinite(); })) {
    return std::unexpected("invalid gravity frame");
  }
  return frame;
}

Status ApplyGraph(flecs::world world, const graph::GraphSceneEdit& edit, const primitives::Palette& palette,
                  const BuildingTuning& building, const PhysicsTuning& physics) {
  if (world.has<net::ClientRole>() || world.has<net::ServerRole>()) {
    return std::unexpected("station graph changes require an offline game");
  }
  const auto grid = station::MainGridEntity(world);
  if (!world.has<gameplay::Gameplay>() || !world.has<station::StationMode>() || !grid.is_valid()) {
    return std::unexpected("start an offline station scene before applying a graph");
  }
  bool has_blocker = false;
  world.query_builder<>().with<station::BlocksGraphReplacement>().build().each([&](flecs::entity component) {
    has_blocker = has_blocker || world.count(component) != 0;
  });
  if (world.count<station::Grid>() != 1 || has_blocker) {
    return std::unexpected("the graph requires a single-grid scene without entities blocking layout replacement");
  }
  if (!std::isfinite(physics.eye_height) || physics.eye_height <= 0.f) {
    return std::unexpected("the player needs a positive eye height");
  }
  if (!edit.graph.routes.empty() || std::ranges::any_of(edit.graph.nodes, [](const graph::Node& room) {
        return room.features && room.features->gravity_route.has_value();
      })) {
    return std::unexpected("applying routes requires multi-zone graph placement");
  }
  graph::GeneratedSlabRange slabs;
  auto blueprint = graph::BuildGraphBlueprint(edit.graph, edit.schema, palette, building.max_block_cells, &slabs);
  if (!blueprint) {
    return std::unexpected(blueprint.error());
  }
  for (const auto& room : edit.graph.nodes) {
    if (auto inserted = graph::AppendWallInsertBlocks(room, palette, blueprint->grid.id, blueprint->blocks); !inserted) {
      return std::unexpected(inserted.error());
    }
    if (auto panels = graph::AppendRoomPanels(room, graph::HeightOf(room, edit.schema), palette, *blueprint); !panels) {
      return std::unexpected(panels.error());
    }
  }
  if (const auto refused = BlueprintJointRefusals(blueprint->walls, building); !refused.empty()) {
    return std::unexpected(refused.front());
  }
  const auto panels = BlueprintPanels(blueprint->walls, palette, building, blueprint->openings);
  if (!panels) {
    return std::unexpected(panels.error());
  }
  ClipGraphSlabs(*blueprint, slabs, *panels, palette);
  if (const auto valid = ValidateBlueprint(blueprint->blocks, palette, building, *panels); !valid) {
    return valid;
  }
  const auto frame = GravityFrame(edit.graph, blueprint->grid);
  if (!frame) {
    return std::unexpected(frame.error());
  }
  const auto placements = PlanGraphPlayerPlacements(world, edit, *blueprint, *panels, palette, physics, *frame);
  if (!placements) {
    return std::unexpected(placements.error());
  }

  ReplaceGeometry(world, grid, *blueprint, palette, building, *frame);
  for (const auto& [player, transform] : *placements) {
    player.set(transform);
    player.set(gameplay::PlayerMotion {});
  }
  return {};
}

Status ValidateGraphCandidate(const graph::GraphSceneEdit& edit, const primitives::Palette& palette,
                              const BuildingTuning& building) {
  if (const Status valid = graph::ValidateGraph(edit.graph, edit.schema); !valid) {
    return valid;
  }
  graph::GeneratedSlabRange slabs;
  auto scene = graph::CompileStationGraph(edit.graph, edit.schema, palette, building.max_block_cells, &slabs);
  if (!scene) {
    return std::unexpected(scene.error());
  }
  const auto panels = BlueprintPanels(scene->main.walls, palette, building, scene->main.openings);
  if (!panels) {
    return std::unexpected(panels.error());
  }
  ClipGraphSlabs(scene->main, slabs, *panels, palette);
  if (!edit.prototype_profile) {
    if (const Status valid = ValidateBlueprint(scene->main.blocks, palette, building, *panels); !valid) {
      return valid;
    }
  }
  return ValidateBlueprintGrids(scene->grids, palette, building);
}

bool OnlyProfileShapesChanged(const graph::Graph& original, const graph::Graph& candidate) {
  if (original.nodes.size() != candidate.nodes.size()) {
    return false;
  }
  auto expected = original;
  for (std::size_t i = 0; i < expected.nodes.size(); ++i) {
    auto& before = expected.nodes[i].features;
    const auto& after = candidate.nodes[i].features;
    const bool had_route = before && before->gravity_route;
    const bool has_route = after && after->gravity_route;
    if (had_route && has_route) {
      before->gravity_route->profile = after->gravity_route->profile;
      before->gravity_route->profile_width = after->gravity_route->profile_width;
      before->gravity_route->profile_height = after->gravity_route->profile_height;
      before->gravity_route->profile_sections = after->gravity_route->profile_sections;
      auto& old_nodes = before->gravity_route->nodes;
      const auto& new_nodes = after->gravity_route->nodes;
      if (old_nodes.size() != new_nodes.size()) {
        return false;
      }
      for (std::size_t j = 0; j < old_nodes.size(); ++j) {
        old_nodes[j].gravity = new_nodes[j].gravity;
      }
    }
    const auto straight = after ? after->straight_profile : std::nullopt;
    if (!before && straight) {
      before.emplace();
    }
    if (before) {
      before->straight_profile = straight;
      before->straight_profile_size = after ? after->straight_profile_size : std::nullopt;
      if (!after && *before == graph::RoomFeatures {}) {
        before.reset();
      }
    }
  }
  return expected == candidate;
}

std::vector<station::Block> ChangedPanels(std::span<const station::Block> before,
                                          std::span<const station::Block> after) {
  const auto [first, other] = std::ranges::mismatch(before, after);
  std::vector<bool> matched(static_cast<std::size_t>(after.end() - other));
  std::vector<station::Block> changed;
  const auto indices = std::views::iota(std::size_t {}, matched.size());
  for (auto block = first; block != before.end(); ++block) {
    const auto match = std::ranges::find_if(indices, [&](std::size_t i) { return !matched[i] && other[i] == *block; });
    if (match == indices.end()) {
      changed.push_back(*block);
    } else {
      matched[*match] = true;
    }
  }
  return changed;
}

struct ProfileWiringChange {
  std::vector<flecs::entity> removed;
  std::vector<conduit::Conduit> added;
};

std::expected<ProfileWiringChange, std::string> PlanProfileWiring(
    flecs::world world, const primitives::SceneBlueprint& before, const primitives::SceneBlueprint& after) {
  const auto* kinds = world.try_get<conduit::ConduitKinds>();
  if (!kinds) {
    return ProfileWiringChange {};
  }
  const auto resolve = [&](const primitives::SceneBlueprint& scene) {
    std::vector<conduit::Conduit> runs;
    for (const auto& run : scene.conduits) {
      if (run.grid != scene.main.grid.id) {
        continue;
      }
      const auto kind = std::ranges::find(kinds->kinds, run.kind, &conduit::ConduitKind::name);
      if (kind != kinds->kinds.end()) {
        runs.push_back({.kind = kind->id, .grid = run.grid, .cell = run.cell, .axis = run.axis, .length = run.length});
      }
    }
    return runs;
  };
  const auto old = resolve(before);
  const auto next = resolve(after);
  ProfileWiringChange change;
  std::vector<conduit::Conduit> removed;
  for (const auto& run : old) {
    if (!std::ranges::contains(next, run)) {
      removed.push_back(run);
    }
  }
  for (const auto& run : next) {
    if (!std::ranges::contains(old, run)) {
      change.added.push_back(run);
    }
  }
  change.removed.resize(removed.size());
  bool conflict = false;
  const auto overlaps = [](const conduit::Conduit& a, const conduit::Conduit& b) {
    if (a.kind != b.kind || a.grid != b.grid || a.axis != b.axis) {
      return false;
    }
    const int axis = static_cast<int>(a.axis);
    const Eigen::Vector3i delta = a.cell - b.cell;
    return delta[(axis + 1) % 3] == 0 && delta[(axis + 2) % 3] == 0 &&
           delta[axis] < b.length && -delta[axis] < a.length;
  };
  world.query<const conduit::Conduit>().each([&](flecs::entity entity, const conduit::Conduit& run) {
    const auto old_run = std::ranges::find(removed, run);
    if (old_run != removed.end()) {
      auto& slot = change.removed[static_cast<std::size_t>(old_run - removed.begin())];
      conflict |= slot.is_valid();
      slot = entity;
    } else {
      conflict |= std::ranges::any_of(change.added, [&](const auto& added) { return overlaps(run, added); });
    }
  });
  if (conflict || std::ranges::any_of(change.removed, [](auto entity) { return !entity.is_valid(); })) {
    return std::unexpected("the open scene wiring no longer matches the room profile");
  }
  return change;
}

Eigen::AlignedBox3f WorldBounds(const station::Block& block, const Eigen::Isometry3f& pose) {
  const auto cells = primitives::OccupiedCells(block);
  const Eigen::Vector3f half = cells.extent.cast<float>() * (station::kCellSize / 2.f);
  const Eigen::Vector3f center = pose * (cells.min.cast<float>() * station::kCellSize + half);
  const Eigen::Vector3f extent = pose.linear().cwiseAbs() * half;
  return {center - extent, center + extent};
}

Status CheckProfileSealing(flecs::world world, const LiveProfileChange& change, const primitives::Palette& palette) {
  namespace rooms = station::rooms;
  rooms::RoomSourceEdits edits;
  for (const auto entity : change.removed) {
    if (entity.is_valid()) {
      rooms::AddBlockSources(entity.get<station::Block>(), palette, edits.removed);
    }
  }
  for (const auto& block : change.added) {
    rooms::AddBlockSources(block, palette, edits.added);
  }
  if (edits.removed.sealed.empty() && edits.added.sealed.empty()) {
    return {};
  }

  const auto cache = station::MainGridData<rooms::RoomCache>(world);
  const auto current = cache ? cache->get().Current() : rooms::OptionalRoomGraph {};
  if (!current) {
    return std::unexpected("cannot check the profile while the station rooms are unavailable");
  }
  const auto& cached = current->get();
  auto after = rooms::UpdateRooms(cached, edits, cached.next_id, cached.settings);
  std::optional<rooms::RoomGraph> live;
  if (!after) {
    // The room cache can lag behind live geometry when Apply or Undo runs.
    rooms::RoomSources retained;
    const auto grid = station::MainGridEntity(world).get<station::Grid>().id;
    world.query<const station::Block>().each([&](flecs::entity entity, const station::Block& block) {
      if (block.grid == grid && !std::ranges::any_of(change.removed, [&](auto removed) {
            return removed.id() == entity.id();
          })) {
        rooms::AddBlockSources(block, palette, retained);
      }
    });
    const auto with_retained = [&retained](rooms::RoomSources sources) {
      sources.sealed.insert(sources.sealed.end(), retained.sealed.begin(), retained.sealed.end());
      sources.portals.insert(sources.portals.end(), retained.portals.begin(), retained.portals.end());
      return sources;
    };
    auto rebuilt = rooms::BuildRooms(with_retained(std::move(edits.removed)), cached.next_id, cached.settings);
    if (!rebuilt) {
      return std::unexpected(std::format("cannot check the current room shell: {}", rebuilt.error()));
    }
    live.emplace(std::move(*rebuilt));
    after = rooms::UpdateRooms(*live, with_retained(std::move(edits.added)), live->next_id, live->settings);
    if (!after) {
      return std::unexpected(std::format("cannot check whether the profile seals: {}", after.error()));
    }
  }
  const auto& before = live ? *live : cached;

  for (const auto id : before.ByAnchor()) {
    const auto& room = before.rooms.at(id);
    const auto at_anchor = after->RoomAt(room.anchor);
    if (at_anchor && *at_anchor != rooms::kVacuumRoom) {
      continue;
    }
    // A moved floor may cover the old anchor. Look for a common interior volume.
    const auto leaves = after->space.LeavesIn(room.bounds);
    const bool retained = std::ranges::any_of(leaves, [&](const auto& leaf) {
      if (after->RoomOf(leaf) == rooms::kVacuumRoom) {
        return false;
      }
      const auto previous = before.space.LeavesIn(after->space.Leaf(leaf).Intersection(room.bounds));
      return std::ranges::any_of(previous, [&](const auto& old_leaf) { return before.RoomOf(old_leaf) == id; });
    });
    if (!retained) {
      return std::unexpected(std::format("the profile would open the room at ({}, {}, {}) to vacuum",
                                         room.anchor.x(), room.anchor.y(), room.anchor.z()));
    }
  }

  const auto opens_to_vacuum = [](const rooms::Portal& portal) {
    return portal.a == rooms::kVacuumRoom || portal.b == rooms::kVacuumRoom;
  };
  for (const auto& portal : after->portals | std::views::filter(opens_to_vacuum)) {
    const bool was_internal = std::ranges::any_of(before.portals, [&](const auto& old) {
      return !opens_to_vacuum(old) && old.axis == portal.axis && old.opening.Overlaps(portal.opening);
    });
    if (was_internal) {
      const auto& cell = portal.opening.min;
      return std::unexpected(std::format("the profile would open the passage at ({}, {}, {}) to vacuum",
                                         cell.x(), cell.y(), cell.z()));
    }
  }
  return {};
}

struct ProfileWallReplacement {
  std::size_t target {};
  flecs::entity segment;
  std::vector<std::pair<flecs::entity, station::WallOpening>> openings;
};

bool IsStraightLongitudinalWall(const primitives::WallGeometry& wall) {
  const Eigen::Vector3i extent = wall.node_b - wall.node_a;
  return extent.x() > 0 && extent.tail<2>().isZero() &&
         wall.stick_a.axis == station::WallAxis::kZ && wall.stick_b.axis == station::WallAxis::kZ;
}

station::WallOpening RebaseOpening(station::WallOpening opening, const Eigen::Vector3i& offset) {
  opening.offset += offset.x();
  opening.sill += offset.z();
  return opening;
}

bool HasSameOpenings(std::span<const station::WallOpening> existing,
                     std::span<const station::WallOpening> expected, const Eigen::Vector3i& offset) {
  const auto without_ids = [](station::WallOpening opening) {
    opening.id = {};
    opening.segment_id = {};
    return opening;
  };
  const auto rebase = [&](const station::WallOpening& opening) {
    return without_ids(RebaseOpening(opening, offset));
  };
  return std::ranges::is_permutation(existing, expected, std::ranges::equal_to {}, rebase, without_ids);
}

using ProfileGravityUpdates = std::vector<std::pair<flecs::entity, Eigen::Vector3d>>;

std::expected<ProfileGravityUpdates, std::string> PlanProfileGravity(
    flecs::world world, std::span<const primitives::BlueprintGravityZone> before,
    std::span<const primitives::BlueprintGravityZone> after) {
  if (before.size() != after.size()) {
    return std::unexpected("the profile edit changes the number of gravity zones");
  }
  ProfileGravityUpdates gravity_updates;
  for (std::size_t i = 0; i < before.size(); ++i) {
    const auto& old_zone = before[i].zone;
    const auto& new_zone = after[i].zone;
    if (old_zone.gravity == new_zone.gravity) {
      continue;
    }
    const auto entity = world.lookup(std::format("GravityZone_{}", old_zone.id).c_str());
    const auto* live_zone = entity.is_valid() ? entity.try_get<station::GravityZone>() : nullptr;
    if (!live_zone || live_zone->gravity != old_zone.gravity) {
      return std::unexpected("the open scene gravity zone no longer matches the graph");
    }
    gravity_updates.emplace_back(entity, new_zone.gravity);
  }
  return gravity_updates;
}

struct ProfileWallChanges {
  std::vector<station::WallId> removed;
  std::vector<ProfileWallReplacement> replaced;
};

std::expected<ProfileWallChanges, std::string> PlanProfileWalls(
    flecs::world world, const primitives::BlueprintGridPart& before, const primitives::BlueprintGridPart& after) {
  ProfileWallChanges changes;
  std::optional<std::vector<JointWall>> live_walls;
  for (std::size_t i = 0; i < before.walls.size(); ++i) {
    const auto& geometry = before.walls[i];
    if (std::ranges::contains(after.walls, geometry)) {
      continue;
    }
    if (!live_walls) {
      live_walls = JointWallsOf(world);
    }
    const auto wall = std::ranges::find_if(*live_walls, [&](const JointWall& candidate) {
      return candidate.geometry == geometry && WallSegmentGrid(world, candidate.id) == station::kMainGrid;
    });
    if (wall == live_walls->end() || !HasSameOpenings(wall->openings, before.openings[i], Eigen::Vector3i::Zero())) {
      return std::unexpected("the side wall in the scene no longer matches the room profile");
    }
    if (wall->openings.empty()) {
      changes.removed.push_back(wall->id);
      continue;
    }
    std::optional<ProfileWallReplacement> replacement;
    for (std::size_t j = 0; j < after.walls.size(); ++j) {
      const auto& target = after.walls[j];
      if (!IsStraightLongitudinalWall(geometry) || !IsStraightLongitudinalWall(target)) {
        continue;
      }
      const Eigen::Vector3i offset = geometry.node_a - target.node_a;
      if (offset.y() != 0 || target.thickness != geometry.thickness ||
          !HasSameOpenings(wall->openings, after.openings[j], offset)) {
        continue;
      }
      const auto segment = FindWallSegment(world, wall->id);
      if (replacement || !segment || std::ranges::contains(changes.replaced, j, &ProfileWallReplacement::target)) {
        return std::unexpected("the room profile has an ambiguous opening wall replacement");
      }
      replacement = ProfileWallReplacement {.target = j, .segment = *segment};
      for (const auto& opening : wall->openings) {
        const auto entity = FindWallOpening(world, opening.id);
        if (!entity) {
          return std::unexpected("the wall opening is missing from the scene");
        }
        replacement->openings.emplace_back(*entity, RebaseOpening(opening, offset));
      }
    }
    if (!replacement) {
      return std::unexpected("the room profile would move an existing wall opening");
    }
    changes.replaced.push_back(std::move(*replacement));
  }
  return changes;
}

struct ProfilePanelChanges {
  std::vector<station::Block> removed;
  std::vector<station::Block> added;
  std::vector<flecs::entity> matching;
  std::vector<Eigen::AlignedBox3f> affected;
  std::size_t removed_blocks {};
  std::size_t added_blocks {};
};

ProfilePanelChanges PlanProfilePanels(flecs::world world, const primitives::BlueprintGridPart& before,
                                      const primitives::BlueprintGridPart& after,
                                      std::span<const station::Block> old_panels,
                                      std::span<const station::Block> new_panels) {
  const auto pose = station::GridToWorld(after.grid);
  auto removed = ChangedPanels(before.blocks, after.blocks);
  auto added = ChangedPanels(after.blocks, before.blocks);
  const auto removed_blocks = removed.size();
  const auto added_blocks = added.size();
  const auto removed_panels = ChangedPanels(old_panels, new_panels);
  const auto added_panels = ChangedPanels(new_panels, old_panels);
  removed.insert(removed.end(), removed_panels.begin(), removed_panels.end());
  added.insert(added.end(), added_panels.begin(), added_panels.end());

  std::vector<Eigen::AlignedBox3f> affected;
  for (const auto blocks : {std::span(removed), std::span(added)}) {
    for (const auto& block : blocks) {
      affected.push_back(WorldBounds(block, pose));
    }
  }
  std::vector<flecs::entity> matching(removed.size());
  world.query<const station::Block>().each([&](flecs::entity entity, const station::Block& block) {
    const bool wall_panel = entity.has<station::WallPanelOf>();
    for (std::size_t i = 0; i < removed.size(); ++i) {
      if (wall_panel == (i >= removed_blocks) && !matching[i].is_valid() && removed[i] == block) {
        matching[i] = entity;
        break;
      }
    }
  });
  return {.removed = std::move(removed), .added = std::move(added), .matching = std::move(matching),
          .affected = std::move(affected), .removed_blocks = removed_blocks, .added_blocks = added_blocks};
}

void ApplyProfileWalls(flecs::world world, gameplay::SpawnNamer& namer, const gameplay::SpawnStamp& stamp,
                       const primitives::BlueprintGridPart& before, const primitives::BlueprintGridPart& after,
                       const ProfileWallChanges& changes) {
  if (std::ranges::any_of(after.walls, [&](const auto& wall) {
        return !std::ranges::contains(before.walls, wall);
      })) {
    // Undo and Redo can both spawn walls in the same simulation tick.
    station::WallId last_id {};
    world.query<const station::WallNode>().each([&](const station::WallNode& node) {
      last_id = std::max(last_id, node.id);
    });
    world.query<const station::WallSegment>().each([&](const station::WallSegment& wall) {
      last_id = std::max(last_id, wall.id);
    });
    const auto first_id = gameplay::SpawnId(stamp, 0);
    if (last_id >= first_id && last_id - first_id <= gameplay::kSpawnIndexMask) {
      for (auto index = last_id - first_id + 1; index > 0; --index) {
        namer.NextId();
      }
    }
  }
  for (const auto& replacement : changes.replaced) {
    SetWallGeometry(replacement.segment, namer, after.walls[replacement.target]);
    for (const auto& [entity, opening] : replacement.openings) {
      entity.set(opening);
      gameplay::RecordStateChange(entity, gameplay::StateChangeKind::kSet);
    }
  }
  for (const auto id : changes.removed) {
    DestroyWallSegment(world, id);
  }
  for (std::size_t i = 0; i < after.walls.size(); ++i) {
    const auto& wall = after.walls[i];
    if (!std::ranges::contains(before.walls, wall) &&
        !std::ranges::contains(changes.replaced, i, &ProfileWallReplacement::target)) {
      SpawnWall(world, namer, wall);
    }
  }
}

void AddProfilePanels(flecs::world world, gameplay::SpawnNamer& namer, const ProfilePanelChanges& changes,
                      const primitives::Palette& palette, const BuildingTuning& building) {
  for (const auto& block : std::span(changes.added).first(changes.added_blocks)) {
    auto name = namer.NextName("ProfilePanel");
    while (world.lookup(name.c_str()).is_valid()) {
      name = namer.NextName("ProfilePanel");
    }
    CreateBlock(world, name, block, palette, building);
  }
}

struct ProfileLayout {
  primitives::SceneBlueprint scene;
  std::vector<station::Block> wall_panels;
};

std::expected<ProfileLayout, std::string> CompileProfileLayout(
    const graph::Graph& source, const graph::PropertySchema& schema,
    const primitives::Palette& palette, const BuildingTuning& building) {
  graph::GeneratedSlabRange slabs;
  auto scene = graph::CompileStationGraph(source, schema, palette, building.max_block_cells, &slabs);
  if (!scene) {
    return std::unexpected(scene.error());
  }
  auto& part = scene->main;
  auto panels = BlueprintPanels(part.walls, palette, building, part.openings);
  if (!panels) {
    return std::unexpected(panels.error());
  }
  ClipGraphSlabs(part, slabs, *panels, palette);
  return ProfileLayout {.scene = std::move(*scene), .wall_panels = std::move(*panels)};
}

void ApplyProfileWiring(flecs::world world, gameplay::SpawnNamer& namer, const ProfileWiringChange& wiring) {
  for (const auto entity : wiring.removed) {
    entity.destruct();
  }
  for (const auto& run : wiring.added) {
    auto name = namer.NextName("ProfileCable");
    while (world.lookup(name.c_str()).is_valid()) {
      name = namer.NextName("ProfileCable");
    }
    world.entity(name.c_str()).add<flecs_tools::StateEntity>().set(run);
  }
}

Status ApplyLiveProfile(flecs::world world, const graph::GraphSceneEdit& edit, const primitives::BlockPalette& palette,
                        const BuildingTuning& building, const PhysicsTuning& physics) {
  const auto* scene = world.try_get<station::StationGraphIdentity>();
  const auto grid = station::MainGridData<station::Grid>(world);
  const bool matching_scene = scene && scene->name == *edit.live_profile_scene &&
                              scene->name == primitives::kGraphBuiltScene;
  const bool active_station = grid && world.has<gameplay::Gameplay>() && world.has<station::StationMode>();
  const bool online = world.has<net::ClientRole>() || world.has<net::ServerRole>();
  if (!matching_scene || !active_station || online) {
    return std::unexpected("live profile edits require a matching offline station scene");
  }
  if (!edit.previous || !OnlyProfileShapesChanged(*edit.previous, edit.graph)) {
    return std::unexpected("close the scene before changing more than the route profile shape");
  }
  auto old_layout = CompileProfileLayout(*edit.previous, edit.schema, palette.palette, building);
  auto new_layout = CompileProfileLayout(edit.graph, edit.schema, palette.palette, building);
  if (!old_layout || !new_layout) {
    return std::unexpected(old_layout ? new_layout.error() : old_layout.error());
  }
  const auto& before = old_layout->scene;
  const auto& after = new_layout->scene;
  if (grid->get() != after.main.grid || before.main.grid != after.main.grid) {
    return std::unexpected("the open scene has a different main grid");
  }
  auto gravity_updates = PlanProfileGravity(world, before.gravity, after.gravity);
  if (!gravity_updates) {
    return std::unexpected(gravity_updates.error());
  }
  const auto walls = PlanProfileWalls(world, before.main, after.main);
  if (!walls) {
    return std::unexpected(walls.error());
  }
  const auto panels = PlanProfilePanels(world, before.main, after.main, old_layout->wall_panels, new_layout->wall_panels);
  const LiveProfileChange change {.removed = panels.matching, .added = panels.added,
                                  .affected = panels.affected, .gravity = after.gravity};
  if (auto sealing = CheckProfileSealing(world, change, palette.palette); !sealing) {
    return sealing;
  }
  const auto placements = PlanLiveProfilePlacements(world, edit, change, palette.palette, physics);
  const auto wiring = PlanProfileWiring(world, before, after);
  for (std::size_t i = 0; i < panels.removed_blocks; ++i) {
    if (panels.matching[i].is_valid()) {
      station::DestroyBlock(panels.matching[i], panels.removed[i]);
    }
  }
  const auto stamp = StampNow(world, gameplay::kSceneSpawner);
  gameplay::SpawnNamer namer(stamp);
  ApplyProfileWalls(world, namer, stamp, before.main, after.main, *walls);
  AddProfilePanels(world, namer, panels, palette.palette, building);
  if (wiring) {
    ApplyProfileWiring(world, namer, *wiring);
  }
  for (auto& [entity, gravity] : *gravity_updates) {
    entity.get_mut<station::GravityZone>().gravity = gravity;
    entity.modified<station::GravityZone>();
  }
  if (placements) {
    for (const auto& [player, transform] : *placements) {
      player.set(transform);
      player.set(gameplay::PlayerMotion {});
    }
  }
  return {};
}

void AppendGravityPreview(const graph::Node& room, int height, std::vector<graph::GraphPreview::Segment>& arrows) {
  std::vector<primitives::BlueprintGravityZone> zones;
  if (!graph::AppendRoomGravity(room, height, zones) || zones.empty()) {
    return;
  }
  std::vector<graph_frames::Frame> frames;
  frames.reserve(zones.size());
  for (auto& zone : zones) {
    auto frame = graph_frames::FrameOfZone(zone.zone);
    frame.footprint = std::move(zone.footprint);
    frames.push_back(std::move(frame));
  }

  constexpr double kArrowMetersPerAcceleration = 0.08;
  constexpr float kArrowheadLength = 0.25f;
  constexpr float kArrowheadWidth = 0.13f;
  for (std::size_t i = 1; i < frames.size(); ++i) {
    const Eigen::Vector3d point = (frames[i - 1].gravity_sample_position + frames[i].gravity_sample_position) / 2;
    const auto field = graph_frames::Sample(frames, point);
    if (!graph_frames::Up(field)) {
      continue;
    }
    const Eigen::Vector3f start = point.cast<float>() / station::kCellSize;
    const Eigen::Vector3f shaft =
        (field.gravity * (kArrowMetersPerAcceleration / station::kCellSize)).cast<float>();
    const Eigen::Vector3f tip = start + shaft;
    const Eigen::Vector3f back = tip - kArrowheadLength * shaft;
    const Eigen::Vector3f side = (kArrowheadWidth * shaft.norm()) * shaft.unitOrthogonal();
    arrows.push_back({start, tip});
    arrows.push_back({tip, back + side});
    arrows.push_back({tip, back - side});
  }
}

void BuildPreview(graph::GraphPreview& preview, const primitives::Palette& palette, int max_block_cells) {
  const auto schema = graph::StationPropertySchema();
  if (!schema) {
    return;
  }
  for (const auto& room : preview.graph.nodes) {
    AppendGravityPreview(room, graph::HeightOf(room, *schema), preview.gravity_arrows);
  }
  if (preview.graph.routes.empty()) {
    return;
  }
  auto main = graph::BuildGraphBlueprint(preview.graph, *schema, palette, max_block_cells);
  if (!main) {
    return;
  }
  primitives::SceneBlueprint scene {.main = std::move(*main)};
  if (auto routes = graph::AppendRouteDocks(preview.graph, scene, palette); !routes) {
    return;
  }
  for (const auto& part : scene.grids) {
    auto pose = station::GridToWorld(part.grid);
    pose.translation() = part.grid.origin.cast<float>();
    for (const auto& wall : part.walls) {
      const Eigen::Vector3f a = wall.node_a.cast<float>();
      const Eigen::Vector3f b = wall.node_b.cast<float>();
      preview.segments.push_back({pose * a, pose * b});
      const Eigen::Vector3f tip_a = a + primitives::StickOffset(wall.stick_a).cast<float>();
      const Eigen::Vector3f tip_b = b + primitives::StickOffset(wall.stick_b).cast<float>();
      preview.segments.push_back({pose * tip_a, pose * tip_b});
    }
  }
}

}  // namespace

void RegisterGraphSceneSystem(flecs::world& world) {
  OnRegisterComponents(world, [](flecs::world& w) {
    flecs_tools::RegisterComponent<graph::GraphSceneEdit>(w);
    flecs_tools::RegisterComponent<graph::GraphPreview>(w);
    flecs_tools::RegisterComponent<graph::ProfilePreview>(w);
    flecs_tools::RegisterComponent<station::BlocksGraphReplacement>(w);
  });
  OnInitSystems(world, [](flecs::world& w) {
    w.observer<graph::GraphPreview, const primitives::BlockPalette, const BuildingTuning>("GraphSceneSystem::Preview")
        .event<graph::GraphPreview>()
        .each([](graph::GraphPreview& preview, const primitives::BlockPalette& palette, const BuildingTuning& building) {
          BuildPreview(preview, palette.palette, building.max_block_cells);
        });
    w.observer<graph::ProfilePreview, const primitives::BlockPalette>("GraphSceneSystem::ProfilePreview")
        .event<graph::ProfilePreview>()
        .each([](graph::ProfilePreview& preview, const primitives::BlockPalette& palette) {
          if (preview.room) {
            auto fitted = graph::BuildProfileRoomPreview(*preview.room, palette.palette);
            if (fitted) {
              preview.faces = std::move(fitted->walls);
              preview.windows = std::move(fitted->windows);
              return;
            }
            preview.fit_error = std::move(fitted.error());
          }
          primitives::BlueprintGridPart part;
          std::vector<graph::ProfileFace> faces;
          if (auto built = graph::AppendProfileWalls(preview.route, palette.palette, part, {}, &faces); !built) {
            preview.faces = std::unexpected(built.error());
            return;
          }
          preview.faces = std::move(faces);
        });
    w.observer<graph::GraphSceneEdit, const primitives::BlockPalette, const BuildingTuning, const PhysicsTuning>(
         "GraphSceneSystem::Apply")
        .event<graph::GraphSceneEdit>()
        .each([](flecs::entity entity, graph::GraphSceneEdit& edit, const primitives::BlockPalette& palette,
                 const BuildingTuning& building, const PhysicsTuning& physics) {
          auto world = entity.world();
          const z13::ImmediateScope immediate(world);
          if (edit.validate_only) {
            edit.result = ValidateGraphCandidate(edit, palette.palette, building);
          } else if (edit.live_profile_scene) {
            edit.result = ApplyLiveProfile(world, edit, palette, building, physics);
          } else {
            edit.result = ApplyGraph(world, edit, palette.palette, building, physics);
          }
        });
  });
}

}  // namespace z13::building
