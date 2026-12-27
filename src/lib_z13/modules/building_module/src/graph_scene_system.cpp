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
#include <string_view>
#include <utility>
#include <vector>

#include <graph_frames/gravity_field.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/world/lifecycle.h>
#include <primitives/palette.h>
#include <primitives/wall_bend.h>
#include <station_graph/graph_geometry.h>
#include <station_graph/graph_json.h>
#include <station_graph/graph_preview.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gameplay/net.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/station/block_changes.h>
#include <z13/components/station/graph_replacement.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/spawn_point.h>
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
  if (const Status valid = ValidateBlueprint(scene->main.blocks, palette, building, *panels); !valid) {
    return valid;
  }
  return ValidateBlueprintGrids(scene->grids, palette, building);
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
          edit.result = edit.validate_only ? ValidateGraphCandidate(edit, palette.palette, building)
                                           : ApplyGraph(world, edit, palette.palette, building, physics);
        });
  });
}

}  // namespace z13::building
