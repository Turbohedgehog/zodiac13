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

#include "gravity_system.h"

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Dense>

#include <graph_frames/gravity_field.h>

#include <lib_core/commands/command_registry.h>
#include <lib_core/state/world_state.h>
#include <lib_core/utils/math.h>
#include <lib_core/world/lifecycle.h>

#include <player/gameplay_entities.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/utility/gravity.h>
#include <z13/components/station/dock.h>
#include <z13/components/station/gravity_zone.h>
#include <z13/components/station/grid.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/rooms.h>
#include <z13/components/station/block.h>
#include <z13/components/station/station_mode.h>
#include <z13/components/utility/utilities.h>
#include <rooms/room_cache.h>
#include <z13_settings/physics_tuning.h>

#include "room_gravity.h"

namespace z13::gravity_module {

namespace {

using z13::gravity::Gravity;
using z13::gravity::GravitySources;
using z13::station::DockLink;
using z13::station::DockLinks;
using z13::station::Grid;
using z13::station::RoomRef;
using z13::station::kMainGrid;
using z13::station::kCellSize;
using z13::station::MainGridData;
using z13::station::StationMode;
using z13::station::StationTopologyPhase;
namespace rooms = z13::station::rooms;
using rooms::RoomCache;

struct WorldCoordinates {
  float x {};
  float y {};
  float z {};
};

struct PlayerGravityReading {
  WorldCoordinates position;
  WorldCoordinates acceleration;
  float magnitude {};
};

struct PlayerGravityCommand {
  using Command = z13::Command<PlayerGravityReading,
                               "Reports the local player's world position in meters and applied gravity in m/s².",
                               Tags<kDebugTag>>;
};

WorldCoordinates CoordinatesOf(const Eigen::Vector3f& vector) {
  return {.x = vector.x(), .y = vector.y(), .z = vector.z()};
}

void ReadPlayerGravity(flecs::iter& it, size_t, const PlayerGravityCommand&, ReplyOf<PlayerGravityCommand>& reply) {
  const auto world = it.world();
  const auto* local = world.try_get<gameplay::LocalPlayer>();
  if (local == nullptr || !local->id) {
    reply.Fail("no local player");
    return;
  }
  const auto player = gameplay::FindPlayer(world, *local->id);
  if (!player || !player->has<Eigen::Matrix4f>() || !player->has<Gravity>()) {
    reply.Fail("the local player has no position or gravity");
    return;
  }
  const auto& acceleration = player->get<Gravity>().acceleration;
  reply.Succeed(PlayerGravityReading {
      .position = CoordinatesOf(math::ExtractTranslation<float>(player->get<Eigen::Matrix4f>())),
      .acceleration = CoordinatesOf(acceleration),
      .magnitude = acceleration.norm()});
}

void RegisterComponents(flecs::world world) {
  z13::flecs_tools::RegisterComponents<RoomGravity, GravitySources, PlayerGravityCommand>(world);
}

void RegisterPipeline(flecs::world world) {
  // The generators' charge is set by the consumers of the tick, so a rolled-back tick reads its own.
  world.component<GravityPhase>()
      .add(flecs::Phase)
      .depends_on<StationTopologyPhase>()
      .depends_on<z13::utility::UtilityConsumersPhase>();
}

// The share of the pull a room feels: all of it where the station has no generator, otherwise that of the strongest
// one whose block lies within `radius_cells` of the room's box.
float ShareOf(const rooms::Room& room, const GravitySources& sources, uint32_t radius_cells) {
  if (sources.list.empty()) {
    return 1.f;
  }
  const auto radius = static_cast<int64_t>(radius_cells);
  const Eigen::Vector3i last = room.bounds.End() - Eigen::Vector3i::Ones();
  float share = 0.f;
  for (const z13::gravity::GravitySource& source : sources.list) {
    const Eigen::Vector3i nearest = source.cell.cwiseMax(room.bounds.min).cwiseMin(last);
    if ((nearest - source.cell).cast<int64_t>().squaredNorm() <= radius * radius) {
      share = std::max(share, static_cast<float>(source.level) / static_cast<float>(z13::gravity::kGravityFull));
    }
  }
  return share;
}

Eigen::Vector3f RoomPull(const rooms::RoomGraph& graph, rooms::RoomId room, const GravitySources& sources,
                         const z13::PhysicsTuning& tuning) {
  const auto found = graph.rooms.find(room);
  if (room == rooms::kVacuumRoom || found == graph.rooms.end()) {
    return Eigen::Vector3f::Zero();
  }
  return {0.f, 0.f, -tuning.gravity * ShareOf(found->second, sources, tuning.generator_radius_cells)};
}

// Without rooms (a failed rebuild) RoomGravity is empty and nothing pulls.
void UpdateRoomGravity(flecs::iter& it, size_t, RoomGravity& gravity, const z13::PhysicsTuning& tuning,
                       const GravitySources& sources) {
  const auto main_cache = MainGridData<RoomCache>(it.world());
  const auto graph = main_cache ? main_cache->get().Current() : std::nullopt;
  if (!graph) {
    gravity = {};
    return;
  }
  const RoomCache& cache = main_cache->get();
  const RoomGravitySource source {.switches = cache.Switches(),
                                  .gravity = tuning.gravity,
                                  .generator_radius_cells = tuning.generator_radius_cells,
                                  .sources = sources.list};
  if (gravity.source == source) {
    return;
  }
  const bool same_pull = gravity.source && gravity.source->gravity == source.gravity &&
                         gravity.source->generator_radius_cells == source.generator_radius_cells &&
                         gravity.source->sources == source.sources;
  const auto changes = same_pull ? cache.ChangesSince(gravity.source->switches) : std::nullopt;
  if (changes) {
    std::ranges::for_each(changes->removed, [&gravity](rooms::RoomId room) { gravity.by_room.erase(room); });
    for (const rooms::RoomId room : changes->added) {
      gravity.by_room.emplace(room, RoomPull(graph->get(), room, sources, tuning));
    }
    gravity.source = source;
    return;
  }
  RoomGravity updated {.source = source};
  for (const auto& [id, room] : graph->get().rooms) {
    updated.by_room.emplace(id, RoomPull(graph->get(), id, sources, tuning));
  }
  gravity = std::move(updated);
}

void SetAcceleration(Gravity& gravity, const Eigen::Vector3f& acceleration) {
  if (gravity.acceleration != acceleration) {
    gravity = {.acceleration = acceleration};
  }
}

using GridQuery = flecs::query<const Grid>;
using SourceQuery = flecs::query<const z13::station::Block, const z13::gravity::GravityCharge>;

using ZoneQuery = flecs::query<const z13::station::GravityZone>;
using VertexQuery = flecs::query<const z13::station::GravityZoneVertex>;

std::vector<graph_frames::Frame> FramesOf(const ZoneQuery& zones, const VertexQuery& vertices) {
  std::map<uint32_t, graph_frames::Frame> by_id;
  zones.each([&](const z13::station::GravityZone& zone) {
    graph_frames::Frame frame;
    frame.pose.translation() = zone.origin;
    frame.pose.linear() = z13::station::GridRotation(zone.angles.x(), zone.angles.y(), zone.angles.z());
    frame.height = zone.height;
    frame.transition_width = zone.transition_width;
    frame.gravity = zone.gravity;
    by_id.emplace(zone.id, std::move(frame));
  });
  if (by_id.empty()) {
    return {};
  }

  std::vector<z13::station::GravityZoneVertex> ordered_vertices;
  vertices.each([&](const z13::station::GravityZoneVertex& vertex) { ordered_vertices.push_back(vertex); });
  // Snapshot restore may recreate entities in another order.
  std::ranges::sort(ordered_vertices, [](const auto& a, const auto& b) {
    return std::tie(a.zone, a.index) < std::tie(b.zone, b.index);
  });
  for (const auto& vertex : ordered_vertices) {
    if (const auto frame = by_id.find(vertex.zone); frame != by_id.end()) {
      frame->second.footprint.push_back(vertex.point);
    }
  }

  std::vector<graph_frames::Frame> frames;
  frames.reserve(by_id.size());
  for (auto& [id, frame] : by_id) {
    frames.push_back(std::move(frame));
  }
  return frames;
}

using WorldSource = std::pair<Eigen::Vector3f, z13::gravity::GravityLevel>;

std::vector<WorldSource> WorldSourcesOf(const GridQuery& grids, const SourceQuery& sources) {
  const auto poses = z13::station::PosesOf(grids);
  std::vector<WorldSource> result;
  sources.each([&](const z13::station::Block& block, const z13::gravity::GravityCharge& charge) {
    const Eigen::Vector3f local_position = block.cell.cast<float>() * kCellSize;
    result.emplace_back(z13::station::PoseOfGrid(poses, block.grid) * local_position, charge.level);
  });
  return result;
}

float ShareAt(std::span<const WorldSource> sources, const Eigen::Vector3f& position, uint32_t radius_cells) {
  if (sources.empty()) {
    return 1.f;
  }
  const float radius = static_cast<float>(radius_cells) * kCellSize;
  z13::gravity::GravityLevel level {};
  for (const auto& [source_position, source_level] : sources) {
    if ((source_position - position).squaredNorm() <= radius * radius) {
      level = std::max(level, source_level);
    }
  }
  return static_cast<float>(level) / z13::gravity::kGravityFull;
}


// A grid other than the main one with its rooms, and the pose that takes the world's meters into its own.
struct DistrictRooms {
  z13::station::GridId grid {};
  Eigen::Isometry3f from_world;
  // Its down in the world: the grid's own -Z turned by its pose.
  Eigen::Vector3f down;
  rooms::OptionalRoomGraph graph;
  // The share of the pull its rooms feel: the strongest of the main grid's rooms its docks join, or all of it where
  // none does.
  float share = 1.f;
};

std::vector<DistrictRooms> DistrictsOf(const GridQuery& grids) {
  std::vector<DistrictRooms> districts;
  grids.each([&districts](flecs::entity entity, const Grid& grid) {
    const auto* cache = entity.try_get<RoomCache>();
    if (grid.id == kMainGrid || cache == nullptr || !cache->Current()) {
      return;
    }
    const Eigen::Isometry3f to_world = GridToWorld(grid);
    districts.push_back({.grid = grid.id, .from_world = to_world.inverse(),
                         .down = to_world.linear() * -Eigen::Vector3f::UnitZ(),
                         .graph = cache->Current()});
  });
  return districts;
}

// A district's rooms feel the pull of the main grid's rooms its docks join: where the generators do not reach them,
// nor do they reach the district.
void ShareAcrossDocks(std::vector<DistrictRooms>& districts, const DockLinks& docks, const RoomGravity& main,
                      float gravity) {
  if (gravity <= 0.f) {
    return;
  }
  for (DistrictRooms& district : districts) {
    std::optional<float> share;
    for (const DockLink& link : docks.list) {
      const bool a_here = link.a.grid == district.grid;
      const RoomRef& other = a_here ? link.b : link.a;
      if ((!a_here && link.b.grid != district.grid) || other.grid != kMainGrid) {
        continue;
      }
      const auto pull = main.by_room.find(other.room);
      if (pull != main.by_room.end()) {
        share = std::max(share.value_or(0.f), pull->second.norm() / gravity);
      }
    }
    district.share = share.value_or(1.f);
  }
}

// What a body at `position` (meters) feels from the rooms of the districts: the pull of the first room that has it, or
// that it is inside a block of one.
struct DistrictPull {
  std::optional<Eigen::Vector3f> pull;
  bool inside_block {};
};

DistrictPull FeelDistricts(const std::vector<DistrictRooms>& districts, const Eigen::Vector3f& position, float gravity) {
  DistrictPull felt;
  for (const DistrictRooms& district : districts) {
    const Eigen::Vector3f cell = (district.from_world * position) / kCellSize;
    const std::optional<rooms::RoomId> room = district.graph->get().RoomAt(cell.array().floor().cast<int>());
    if (!room) {
      felt.inside_block = true;
    } else if (*room != rooms::kVacuumRoom) {
      felt.pull = district.down * gravity * district.share;
      return felt;
    }
  }
  return felt;
}

// A body inside a block (a door frame, a wall it's pushed out of) keeps what it had, so
// passing a door doesn't drop gravity for a few ticks. The rooms of the main grid come first, then those of the other
// grids by their poses: a district's gravity is its own down.
void ApplyGravity(flecs::iter& it, const GridQuery& grids, const SourceQuery& sources, const ZoneQuery& zones,
                  const VertexQuery& vertices) {
  const auto& tuning = it.world().get<z13::PhysicsTuning>();
  const auto frames = FramesOf(zones, vertices);
  const auto world_sources = frames.empty() ? std::vector<WorldSource> {} : WorldSourcesOf(grids, sources);
  const auto main_cache = MainGridData<RoomCache>(it.world());
  const auto graph = main_cache ? main_cache->get().Current() : std::nullopt;
  const auto main_grid = MainGridData<Grid>(it.world());
  Eigen::Matrix3f main_rotation = Eigen::Matrix3f::Identity();
  if (main_grid) {
    main_rotation = GridToWorld(main_grid->get()).linear();
  }
  std::vector<DistrictRooms> districts = DistrictsOf(grids);
  bool shared = false;
  while (it.next()) {
    const auto transforms = it.field<const Eigen::Matrix4f>(0);
    const auto bodies = it.field<Gravity>(1);
    const RoomGravity& rooms_gravity = it.field<const RoomGravity>(2)[0];
    const float gravity = tuning.gravity;
    if (!shared) {
      ShareAcrossDocks(districts, it.field<const DockLinks>(4)[0], rooms_gravity, gravity);
      shared = true;
    }
    const bool main_known = graph && rooms_gravity.source;
    for (const size_t i : it) {
      const Eigen::Vector3f position = z13::math::ExtractTranslation<float>(transforms[i]);
      if (!frames.empty()) {
        const auto sample = graph_frames::Sample(frames, position.cast<double>());
        // A zone can explicitly set zero gravity, including where two fields cancel.
        if (std::ranges::any_of(sample.weights, [](double weight) { return weight > 0.; })) {
          const float share = ShareAt(world_sources, position, tuning.generator_radius_cells);
          SetAcceleration(bodies[i], sample.gravity.cast<float>() * share);
          continue;
        }
      }
      std::optional<rooms::RoomId> room;
      if (main_known) {
        room = graph->get().RoomAt((position / kCellSize).array().floor().cast<int>());
      }
      if (room && *room != rooms::kVacuumRoom) {
        if (const auto pull = rooms_gravity.by_room.find(*room); pull != rooms_gravity.by_room.end()) {
          SetAcceleration(bodies[i], main_rotation * pull->second);
        }
        continue;
      }
      const DistrictPull district = FeelDistricts(districts, position, gravity);
      if (district.pull) {
        SetAcceleration(bodies[i], *district.pull);
      } else if (!main_known) {
        SetAcceleration(bodies[i], Eigen::Vector3f::Zero());
      } else if (!district.inside_block && room) {
        SetAcceleration(bodies[i], Eigen::Vector3f::Zero());
      }
    }
  }
}

void RegisterSystems(flecs::world world) {
  CommandSystem<PlayerGravityCommand>(world, "GravitySystem::ReadPlayerGravity", ReadPlayerGravity);
  world.set(RoomGravity {});

  world.set(GravitySources {});

  world.system<RoomGravity, const z13::PhysicsTuning, const GravitySources>("GravitySystem::UpdateRoomGravity")
      .kind<GravityPhase>()
      .with<StationMode>()
      .read<RoomCache>()
      .each(UpdateRoomGravity);

  const GridQuery grids = world.query<const Grid>();
  const SourceQuery sources = world.query<const z13::station::Block, const z13::gravity::GravityCharge>();
  const ZoneQuery zones = world.query<const z13::station::GravityZone>();
  const VertexQuery vertices = world.query<const z13::station::GravityZoneVertex>();
  world.system<const Eigen::Matrix4f, Gravity, const RoomGravity, const z13::PhysicsTuning, const DockLinks>(
           "GravitySystem::ApplyGravity")
      .kind<GravityPhase>()
      .with<StationMode>()
      .read<RoomCache>()
      .read<Grid>()
      .read<z13::station::Block>()
      .read<z13::gravity::GravityCharge>()
      .read<z13::station::GravityZone>()
      .read<z13::station::GravityZoneVertex>()
      .run([grids, sources, zones, vertices](flecs::iter& it) { ApplyGravity(it, grids, sources, zones, vertices); });
}

}  // namespace

void GravitySystem::Register(flecs::world& world) {
  OnRegisterComponents(world, RegisterComponents);

  OnInitPhases(world, RegisterPipeline);

  OnInitSystems(world, RegisterSystems);
}

}  // namespace z13::gravity_module
