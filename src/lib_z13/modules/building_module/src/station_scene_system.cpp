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

#include "station_scene_system.h"
#include "graph_slab_clipping.h"

#include <algorithm>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <flecs.h>

#include <lib_core/state/state_markers.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/utils/asset_source.h>
#include <lib_core/utils/log.h>
#include <lib_core/world/lifecycle.h>

#include <z13/components/gameplay/access.h>
#include <z13/components/station/conduit.h>
#include <z13/components/station/dock.h>
#include <z13/components/gameplay/kinematic_body.h>
#include <z13/components/station/door.h>
#include <z13/components/station/lift.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/station/station_mode.h>
#include <station_graph/graph_assets.h>
#include <station_graph/graph_station_blueprint.h>
#include <primitives/blueprint.h>
#include <primitives/palette.h>
#include <primitives/station_assets.h>
#include <z13_settings/building_tuning.h>

#include "block_entities.h"
#include "blueprint_walls.h"
#include "build_validation.h"

namespace z13::building {

namespace {

using primitives::BlockPalette;
using primitives::SceneBlueprint;
using z13::station::StationMode;
using z13::station::StationSceneChoice;

// The blocks and wall panels of every grid of a blueprint must build, each in its own grid.
Status ValidateGrids(std::span<const z13::building::primitives::BlueprintGridPart> grids, const BlockPalette& palette,
                     const BuildingTuning& tuning) {
  for (const z13::building::primitives::BlueprintGridPart& part : grids) {
    auto panels = BlueprintPanels(part.walls, palette.palette, tuning, part.openings);
    if (!panels) {
      return std::unexpected(std::format("grid {}: {}", part.grid.id, panels.error()));
    }
    for (z13::station::Block& panel : *panels) {
      panel.grid = part.grid.id;
    }
    if (const Status valid = ValidateBlueprint(part.blocks, palette.palette, tuning, *panels); !valid) {
      return std::unexpected(std::format("grid {}: {}", part.grid.id, valid.error()));
    }
  }
  return {};
}

// The conduits' kinds are the conduit module's: without it a blueprint's runs are left out.
Status ResolveConduits(std::span<const z13::building::primitives::BlueprintConduit> runs,
                       const z13::conduit::ConduitKinds& kinds, std::vector<z13::conduit::Conduit>& resolved) {
  for (const z13::building::primitives::BlueprintConduit& run : runs) {
    const auto kind = std::ranges::find(kinds.kinds, run.kind, &z13::conduit::ConduitKind::name);
    if (kind == kinds.kinds.end()) {
      return std::unexpected(std::format("conduit kind '{}' is unknown", run.kind));
    }
    resolved.push_back(
        {.kind = kind->id, .grid = run.grid, .cell = run.cell, .axis = run.axis, .length = run.length});
  }
  return {};
}

// A lift's cabin and the lift on one entity; the cabin starts at the lower stop.
Status ResolveLifts(std::span<const z13::building::primitives::BlueprintLift> lifts,
                    const z13::building::primitives::Palette& palette, std::vector<z13::station::Lift>& resolved,
                    std::vector<z13::kinematic::KinematicBody>& cabins) {
  for (const z13::building::primitives::BlueprintLift& lift : lifts) {
    const auto primitive = palette.Find(lift.primitive);
    if (!primitive) {
      return std::unexpected(std::format("lift cabin primitive '{}' is unknown", lift.primitive));
    }
    const Eigen::Vector3f lower = lift.lower.cast<float>() * z13::station::kCellSize;
    resolved.push_back({.lower = lower,
                        .upper = lift.upper.cast<float>() * z13::station::kCellSize,
                        .lower_button = lift.lower_button,
                        .upper_button = lift.upper_button,
                        .trip_ticks = lift.trip_ticks});
    cabins.push_back({.spec = {.type_id = primitive->get().id, .size = lift.size}, .from = lower, .to = lower});
  }
  return {};
}

std::expected<SceneBlueprint, std::string> ReadBlueprint(std::string_view text, const primitives::Palette& palette) {
  auto blocks = primitives::ParseBlueprint(text, palette);
  if (!blocks) {
    return std::unexpected(blocks.error());
  }
  auto walls = primitives::ParseBlueprintWalls(text);
  if (!walls) {
    return std::unexpected(walls.error());
  }
  auto openings = primitives::ParseBlueprintOpenings(text);
  if (!openings) {
    return std::unexpected(openings.error());
  }
  auto grids = primitives::ParseBlueprintGrids(text, palette);
  if (!grids) {
    return std::unexpected(grids.error());
  }
  auto docks = primitives::ParseBlueprintDocks(text);
  if (!docks) {
    return std::unexpected(docks.error());
  }
  auto conduits = primitives::ParseBlueprintConduits(text);
  if (!conduits) {
    return std::unexpected(conduits.error());
  }
  auto lifts = primitives::ParseBlueprintLifts(text);
  if (!lifts) {
    return std::unexpected(lifts.error());
  }
  auto locks = primitives::ParseBlueprintLocks(text);
  if (!locks) {
    return std::unexpected(locks.error());
  }
  auto gravity = primitives::ParseBlueprintGravityZones(text);
  if (!gravity) {
    return std::unexpected(gravity.error());
  }
  return SceneBlueprint {.main = {.blocks = std::move(*blocks), .walls = std::move(*walls),
                                  .openings = std::move(*openings)},
                         .grids = std::move(*grids), .docks = std::move(*docks), .conduits = std::move(*conduits),
                         .lifts = std::move(*lifts), .locks = std::move(*locks), .gravity = std::move(*gravity),
                         .doors_open = primitives::ParseBlueprintDoorsOpen(text).value_or(false)};
}

void PopulateStationScene(
    flecs::entity e,
    z13::gameplay::PopulateSceneEvent,
    const StationSceneChoice& choice,
    const BlockPalette& palette,
    const BuildingTuning& tuning,
    const z13::Assets& assets) {
  flecs::world world = e.world();
  {
    const z13::ImmediateScope immediate(world);
    world.set<z13::station::StationGraphIdentity>({});
  }
  const auto& scene = choice.scene;
  if (!scene) {
    return;
  }
  const bool graph_scene = *scene == primitives::kGraphBuiltScene;
  const auto file = primitives::StationSceneFile(*scene);
  auto blueprint = assets.source.ReadAsset(file).and_then([&](const std::string& text) {
    return graph_scene ? editor::graph::CompileStationGraph(text, palette.palette, tuning.max_block_cells) : ReadBlueprint(text, palette.palette);
  });
  const auto* kinds = world.try_get<z13::conduit::ConduitKinds>();
  std::vector<z13::conduit::Conduit> conduits;
  std::vector<z13::station::Lift> lifts;
  std::vector<z13::kinematic::KinematicBody> cabins;
  // Placement starts only after all grids and auxiliary entities have been validated.
  const Status valid = blueprint.and_then([&](SceneBlueprint& data) -> Status {
    const auto panels = BlueprintPanels(data.main.walls, palette.palette, tuning, data.main.openings);
    if (!panels) {
      return std::unexpected(panels.error());
    }
    if (graph_scene) {
      ClipGraphSlabs(data.main, *panels, palette.palette);
    }
    if (const Status lifts_ok = ResolveLifts(data.lifts, palette.palette, lifts, cabins); !lifts_ok) {
      return lifts_ok;
    }
    if (kinds != nullptr) {
      if (const Status resolved_ok = ResolveConduits(data.conduits, *kinds, conduits); !resolved_ok) {
        return resolved_ok;
      }
    }
    if (const Status main_valid = ValidateBlueprint(data.main.blocks, palette.palette, tuning, *panels); !main_valid) {
      return main_valid;
    }
    return ValidateGrids(data.grids, palette, tuning);
  });
  if (!valid) {
    log_error("station: no scene '{}': {} ({})", *scene, valid.error(), file.string());
    return;
  }
  // Observers defer commands; SpawnPlayer, right after this event, must see the spawn points.
  const z13::ImmediateScope immediate(world);
  for (size_t i = 0; i < blueprint->main.blocks.size(); ++i) {
    CreateBlock(world, std::format("Station_{}", i), blueprint->main.blocks[i], palette.palette, tuning);
  }
  z13::gameplay::SpawnNamer namer(StampNow(world, z13::gameplay::kSceneSpawner));
  SpawnBlueprintWalls(world, namer, blueprint->main.walls, blueprint->main.openings);
  for (const z13::building::primitives::BlueprintGridPart& part : blueprint->grids) {
    world.entity(std::format("Grid_{}", part.grid.id).c_str())
        .add<z13::flecs_tools::StateEntity>()
        .set(part.grid);
    for (size_t i = 0; i < part.blocks.size(); ++i) {
      CreateBlock(world, std::format("Station_{}_{}", part.grid.id, i), part.blocks[i], palette.palette, tuning);
    }
    SpawnBlueprintWalls(world, namer, part.walls, part.openings, part.grid.id);
  }
  for (size_t i = 0; i < blueprint->docks.size(); ++i) {
    world.entity(std::format("Dock_{}", i).c_str()).add<z13::flecs_tools::StateEntity>().set(blueprint->docks[i]);
  }
  for (size_t i = 0; i < conduits.size(); ++i) {
    world.entity(std::format("BlueprintConduit_{}", i).c_str()).add<z13::flecs_tools::StateEntity>().set(conduits[i]);
  }
  for (size_t i = 0; i < lifts.size(); ++i) {
    world.entity(std::format("BlueprintLift_{}", i).c_str())
        .add<z13::flecs_tools::StateEntity>()
        .set(lifts[i])
        .set(cabins[i]);
  }
  for (size_t i = 0; i < blueprint->locks.size(); ++i) {
    world.entity(std::format("BlueprintLock_{}", i).c_str()).add<z13::flecs_tools::StateEntity>().set(blueprint->locks[i]);
  }
  for (const auto& [zone, footprint] : blueprint->gravity) {
    world.entity(std::format("GravityZone_{}", zone.id).c_str()).add<z13::flecs_tools::StateEntity>().set(zone);
    for (size_t i = 0; i < footprint.size(); ++i) {
      world.entity(std::format("GravityZone_{}_Vertex_{}", zone.id, i).c_str())
          .add<z13::flecs_tools::StateEntity>()
          .set(z13::station::GravityZoneVertex {.zone = zone.id, .index = static_cast<uint32_t>(i), .point = footprint[i]});
    }
  }
  if (graph_scene || assets.source.ReadAsset(z13::editor::graph::GraphFile(*scene))) {
    world.set(z13::station::StationGraphIdentity {.name = *scene});
  }
  if (blueprint->doors_open) {
    world.set(z13::station::DoorsStartOpen {.open = true});
  }
}

void RegisterComponents(flecs::world world) {
  z13::flecs_tools::RegisterComponents<z13::station::GravityZone, z13::station::GravityZoneVertex>(world);
}

void RegisterSystems(flecs::world world) {
  // Without the palette (CheckBlockPalette stops the launch first) this never fires.
  world
      .observer<z13::gameplay::PopulateSceneEvent, const StationSceneChoice, const BlockPalette, const BuildingTuning,
                const z13::Assets>(
          "StationSceneSystem::PopulateStationScene")
      .event<z13::gameplay::PopulateSceneEvent>()
      .with<StationMode>()
      .each(PopulateStationScene);
}

}  // namespace

void StationSceneSystem::Register(flecs::world& world) {
  OnRegisterComponents(world, RegisterComponents);
  OnInitSystems(world, RegisterSystems);
}

}  // namespace z13::building
