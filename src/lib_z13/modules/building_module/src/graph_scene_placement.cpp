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

#include "graph_scene_placement.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <utility>

#include <graph_frames/gravity_field.h>
#include <lib_core/utils/math.h>
#include <primitives/geometry.h>
#include <primitives/palette.h>
#include <primitives/placement.h>
#include <primitives_generated.h>
#include <station_graph/graph_geometry.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/door.h>
#include <z13/components/utility/gravity.h>
#include <rooms/room_cache.h>

namespace z13::building {
namespace {

namespace graph = editor::graph;
using station::kCellSize;

struct PlayerPosition {
  flecs::entity entity;
  uint32_t id {};
  float radius {};
  Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
};

struct ReservedPosition {
  Eigen::Vector3f head = Eigen::Vector3f::Zero();
  float radius {};
};

struct PlacementSpace {
  std::vector<Eigen::AlignedBox3f> obstacles;
  std::vector<ReservedPosition> reserved;
  Eigen::Isometry3f pose = Eigen::Isometry3f::Identity();
  std::optional<graph_frames::Frame> frame;
};

bool Fits(const PlacementSpace& space, const Eigen::Vector3f& head, float radius) {
  if (space.frame) {
    constexpr double kFloorAlignmentTolerance = 1e-5;
    const auto sample = graph_frames::Sample(std::span(&*space.frame, 1), (space.pose * head).cast<double>());
    const auto up = graph_frames::Up(sample);
    if (sample.weights.front() > 0. &&
        (!up || up->dot(space.frame->pose.linear().col(2)) < 1. - kFloorAlignmentTolerance)) {
      return false;
    }
  }
  for (const auto& box : space.obstacles) {
    const Eigen::Vector3f nearest = head.cwiseMax(box.min()).cwiseMin(box.max());
    if ((head - nearest).squaredNorm() < radius * radius) {
      return false;
    }
  }
  return std::ranges::none_of(space.reserved, [&](const ReservedPosition& other) {
    const float distance = radius + other.radius;
    return (head - other.head).squaredNorm() < distance * distance;
  });
}

std::optional<Eigen::Vector3f> NearestInRoom(const graph::Node& room, int height, const Eigen::Vector3f& head,
                                           float radius, bool same_floor, const PhysicsTuning& tuning,
                                           const PlacementSpace& space) {
  const Eigen::Vector2i first = room.box.origin.head<2>().array() + 1;
  const Eigen::Vector2i end = (room.box.origin.head<2>() + room.box.size).array() - 1;
  const Eigen::Vector2f low = (first.cast<float>() * kCellSize).array() + radius;
  const Eigen::Vector2f high = (end.cast<float>() * kCellSize).array() - radius;
  if ((low.array() > high.array()).any()) {
    return std::nullopt;
  }
  const float floor = (room.box.origin.z() + 1) * kCellSize;
  const float standing = floor + tuning.eye_height;
  const float top = floor + height * kCellSize;
  const Eigen::Vector2f nearest = head.head<2>().cwiseMax(low).cwiseMin(high);
  if (same_floor && nearest == head.head<2>() && floor + radius <= head.z() && head.z() <= top - radius &&
      Fits(space, head, radius)) {
    return head;
  }
  if (standing + radius > top) {
    return std::nullopt;
  }
  const Eigen::Vector3f preferred(nearest.x(), nearest.y(), standing);
  if (Fits(space, preferred, radius)) {
    return preferred;
  }
  std::optional<Eigen::Vector3f> best;
  constexpr float kCellCenter = .5f;
  for (int y = first.y(); y < end.y(); ++y) {
    for (int x = first.x(); x < end.x(); ++x) {
      const Eigen::Vector2f center = (Eigen::Vector2f(x, y).array() + kCellCenter) * kCellSize;
      const Eigen::Vector2f xy = center.cwiseMax(low).cwiseMin(high);
      const Eigen::Vector3f candidate(xy.x(), xy.y(), standing);
      if ((!best || (candidate - head).squaredNorm() < (*best - head).squaredNorm()) &&
          Fits(space, candidate, radius)) {
        best = candidate;
      }
    }
  }
  return best;
}

std::optional<std::string> RoomAt(const graph::Graph& graph, const graph::PropertySchema& schema,
                                  const Eigen::Vector3f& head) {
  const Eigen::Vector3f cell = head / kCellSize;
  for (const auto& room : graph.nodes) {
    const auto bounds = graph::CellsOfRoom(room, schema);
    if ((cell.array() >= bounds.min.cast<float>().array()).all() &&
        (cell.array() < (bounds.min + bounds.extent).cast<float>().array()).all()) {
      return room.id;
    }
  }
  return std::nullopt;
}

std::set<std::string> ConnectedRooms(const graph::Graph& graph, const graph::PropertySchema& schema,
                                      const std::optional<std::string>& start) {
  if (!start) {
    return {};
  }
  std::set<std::string> visited {*start};
  std::vector<std::string> pending {*start};
  while (!pending.empty()) {
    const std::string room = std::move(pending.back());
    pending.pop_back();
    for (const auto& edge : graph.edges) {
      if (edge.from != room && edge.to != room) {
        continue;
      }
      const auto kind = graph::OpeningKindOf(schema, edge);
      if (!kind || *kind == station::OpeningKind::kWindow) {
        continue;
      }
      const auto& other = edge.from == room ? edge.to : edge.from;
      if (visited.insert(other).second) {
        pending.push_back(other);
      }
    }
  }
  return visited;
}

std::optional<Eigen::Vector3f> PlacePlayer(const graph::GraphSceneEdit& edit, const Eigen::Vector3f& head,
                                           float radius, const PhysicsTuning& tuning,
                                           const PlacementSpace& space) {
  const auto& previous = edit.previous ? *edit.previous : edit.graph;
  const auto current = RoomAt(previous, edit.schema, head);
  if (current) {
    if (const auto room = graph::FindNode(edit.graph, *current)) {
      const auto& node = edit.graph.nodes[*room];
      const auto& old_node = previous.nodes[*graph::FindNode(previous, *current)];
      const bool same_floor = node.box.origin.z() == old_node.box.origin.z();
      if (const auto position = NearestInRoom(node, graph::HeightOf(node, edit.schema), head, radius,
                                               same_floor, tuning, space)) {
        return position;
      }
    }
  }

  const auto& topology = current && graph::FindNode(edit.graph, *current) ? edit.graph : previous;
  const auto connected = ConnectedRooms(topology, edit.schema, current);
  std::optional<Eigen::Vector3f> nearest;
  for (const auto& room : edit.graph.nodes) {
    if (current && !connected.contains(room.id)) {
      continue;
    }
    const auto candidate = NearestInRoom(room, graph::HeightOf(room, edit.schema), head, radius, false, tuning, space);
    if (candidate && (!nearest || (*candidate - head).squaredNorm() < (*nearest - head).squaredNorm())) {
      nearest = candidate;
    }
  }
  return nearest;
}

constexpr float kStandingSkin = 1e-3f;

struct PlacementSolid {
  Eigen::AlignedBox3f bounds;
  std::vector<Eigen::Hyperplane<float, 3>> planes;
};

struct PlacementHit {
  float fraction {};
  Eigen::Vector3f normal = Eigen::Vector3f::Zero();
};

std::optional<PlacementHit> TraceSolid(const PlacementSolid& solid, const Eigen::Vector3f& start,
                                       const Eigen::Vector3f& motion, float radius) {
  PlacementHit entry;
  float exit = 1.f;
  for (const auto& plane : solid.planes) {
    const float offset = plane.signedDistance(start) - radius;
    const float slope = plane.normal().dot(motion);
    if (std::abs(slope) <= math::kEpsilon) {
      if (offset > 0.f) {
        return std::nullopt;
      }
      continue;
    }
    const float fraction = -offset / slope;
    if (slope < 0.f && fraction > entry.fraction) {
      entry = {fraction, plane.normal()};
    } else if (slope > 0.f) {
      exit = std::min(exit, fraction);
    }
    if (entry.fraction > exit) {
      return std::nullopt;
    }
  }
  return entry;
}

void AddPlacementSolids(std::vector<PlacementSolid>& output, const station::Block& block,
                        const station::GridPoses& poses, const primitives::Palette& palette, bool door_blocks) {
  const Eigen::Isometry3f pose =
      station::PoseOfGrid(poses, block.grid) * primitives::WorldPose(primitives::PoseOf(block), kCellSize);
  for (auto solid : primitives::BlockSolids(std::cref(palette), primitives::ShapeKeyOf(block.spec))) {
    if (solid.role == primitives::PartRole::kDoorLeaf && !door_blocks) {
      continue;
    }
    PlacementSolid hull;
    for (auto& vertex : solid.vertices) {
      vertex = pose * (vertex * kCellSize);
      hull.bounds.extend(vertex);
    }
    for (const auto& face : solid.faces) {
      if (face.size() < 3) {
        continue;
      }
      const auto& origin = solid.vertices[face.front()];
      Eigen::Vector3f normal = Eigen::Vector3f::Zero();
      for (std::size_t i = 1; i + 1 < face.size(); ++i) {
        normal += (solid.vertices[face[i]] - origin).cross(solid.vertices[face[i + 1]] - origin);
      }
      if (normal.norm() > math::kEpsilon) {
        hull.planes.emplace_back(normal.normalized(), origin);
      }
    }
    if (!hull.planes.empty()) {
      output.push_back(std::move(hull));
    }
  }
}

struct LivePlacementSpace {
  Eigen::Isometry3f pose;
  std::vector<PlacementSolid> solids;
  std::vector<graph_frames::Frame> frames;
  std::vector<ReservedPosition> reserved;
  const station::rooms::RoomCache* room_cache {};
  bool ordinary_gravity {};
};

std::optional<Eigen::Vector3f> LiveUp(const LivePlacementSpace& space, const Eigen::Vector3f& position) {
  const auto sample = graph_frames::Sample(space.frames, position.cast<double>());
  if (std::ranges::any_of(sample.weights, [](double weight) { return weight > 0.; })) {
    if (const auto up = graph_frames::Up(sample)) {
      return Eigen::Vector3f(up->cast<float>());
    }
    return std::nullopt;
  }
  if (space.ordinary_gravity && space.room_cache) {
    if (const auto rooms = space.room_cache->Current()) {
      const Eigen::Vector3i cell = (position / kCellSize).array().floor().cast<int>();
      const auto room = rooms->get().RoomAt(cell);
      if (room && *room != station::rooms::kVacuumRoom) {
        return Eigen::Vector3f(space.pose.linear().col(2));
      }
    }
  }
  return std::nullopt;
}

std::optional<Eigen::Vector3f> SupportedHead(const LivePlacementSpace& space,
                                             std::span<const PlacementSolid* const> solids, const Eigen::Vector3f& seed,
                                             float reach, float radius, const PhysicsTuning& tuning) {
  const auto up = LiveUp(space, seed);
  if (!up) {
    return std::nullopt;
  }
  const Eigen::Vector3f down = -*up * reach;
  const Eigen::Vector3f end = seed + down;
  const Eigen::AlignedBox3f ray(seed.cwiseMin(end), seed.cwiseMax(end));
  std::optional<PlacementHit> floor;
  for (const auto* solid : solids) {
    if (!solid->bounds.intersects(ray)) {
      continue;
    }
    const auto hit = TraceSolid(*solid, seed, down, 0.f);
    if (!hit) {
      continue;
    }
    if (!floor || std::pair {hit->fraction, hit->normal.dot(*up)} <
                      std::pair {floor->fraction, floor->normal.dot(*up)}) {
      floor = hit;
    }
  }
  constexpr float kMinSupportAlignment = 0.5f;
  if (!floor) {
    return std::nullopt;
  }
  const float alignment = floor->normal.dot(*up);
  if (alignment < kMinSupportAlignment) {
    return std::nullopt;
  }
  const float foothold = (radius + kStandingSkin) / alignment;
  const Eigen::Vector3f lower = seed + down * floor->fraction + *up * foothold;
  const Eigen::Vector3f head = lower + *up * (tuning.eye_height - radius);
  const auto head_up = LiveUp(space, head);
  if (!head_up || !head_up->isApprox(*up, kStandingSkin)) {
    return std::nullopt;
  }
  const Eigen::Vector3f padding = Eigen::Vector3f::Constant(radius);
  const Eigen::AlignedBox3f body(head.cwiseMin(lower) - padding, head.cwiseMax(lower) + padding);
  const bool blocked = std::ranges::any_of(solids, [&](const PlacementSolid* solid) {
    return solid->bounds.intersects(body) && TraceSolid(*solid, lower, head - lower, radius).has_value();
  });
  const bool reserved = std::ranges::any_of(space.reserved, [&](const ReservedPosition& other) {
    const float clearance = tuning.eye_height + radius + other.radius;
    return (head - other.head).squaredNorm() < clearance * clearance;
  });
  return blocked || reserved ? std::nullopt : std::optional(head);
}

std::optional<Eigen::Vector3f> LivePositionInRoom(const graph::Node& room, const graph::PropertySchema& schema,
                                                 const Eigen::Vector3f& head,
                                                 float radius, const PhysicsTuning& tuning,
                                                 const LivePlacementSpace& space) {
  const auto bounds = graph::CellsOfRoom(room, schema);
  const Eigen::Vector3i first = bounds.min + Eigen::Vector3i::Ones();
  const Eigen::Vector3i last = bounds.min + bounds.extent - Eigen::Vector3i::Ones();
  const Eigen::Vector3f low = first.cast<float>() * kCellSize;
  const Eigen::Vector3f high = last.cast<float>() * kCellSize;
  const float reach = (high - low).norm();
  const auto inverse = space.pose.inverse();
  const Eigen::Vector3f middle = (low + high) / 2.f;
  const Eigen::Vector3f center = space.pose * middle;
  const Eigen::Vector3f extent = space.pose.linear().cwiseAbs() * ((high - low) / 2.f) +
                                 Eigen::Vector3f::Constant(tuning.eye_height + radius);
  const Eigen::AlignedBox3f nearby(center - extent, center + extent);
  std::vector<const PlacementSolid*> solids;
  for (const auto& solid : space.solids) {
    if (solid.bounds.intersects(nearby)) {
      solids.push_back(&solid);
    }
  }
  const auto place = [&](const Eigen::Vector3f& seed) -> std::optional<Eigen::Vector3f> {
    const auto candidate = SupportedHead(space, solids, seed, reach, radius, tuning);
    if (candidate) {
      const Eigen::Vector3f local = inverse * *candidate;
      if ((local.array() >= low.array()).all() && (local.array() <= high.array()).all()) {
        return candidate;
      }
    }
    return std::nullopt;
  };
  std::optional<Eigen::Vector3f> best;
  const auto try_seed = [&](const Eigen::Vector3f& seed) {
    if (const auto candidate = place(space.pose * seed);
        candidate && (!best || (*candidate - head).squaredNorm() < (*best - head).squaredNorm())) {
      best = candidate;
    }
  };
  const Eigen::Vector3f local_head = inverse * head;
  try_seed(local_head.cwiseMax(low).cwiseMin(high));
  if (best && (*best - head).norm() <= kStandingSkin) {
    return best;
  }
  // Sample both midplanes: the route's floor can become a side wall as gravity turns.
  constexpr float kCellCenter = 0.5f;
  for (int x = first.x(); x < last.x(); ++x) {
    const float along = (x + kCellCenter) * kCellSize;
    for (int y = first.y(); y < last.y(); ++y) {
      try_seed({along, (y + kCellCenter) * kCellSize, middle.z()});
    }
    for (int z = first.z(); z < last.z(); ++z) {
      try_seed({along, middle.y(), (z + kCellCenter) * kCellSize});
    }
  }
  return best;
}

}  // namespace

std::expected<std::vector<GraphPlayerPlacement>, std::string> PlanLiveProfilePlacements(
    flecs::world world, const graph::GraphSceneEdit& edit, const LiveProfileChange& change,
    const primitives::Palette& palette, const PhysicsTuning& tuning) {
  const auto grid = station::MainGridEntity(world);
  if (!grid.is_valid() || !std::isfinite(tuning.eye_height) || tuning.eye_height <= 0.f) {
    return std::unexpected("live profile placement needs a main grid and positive eye height");
  }
  LivePlacementSpace space {.pose = station::GridToWorld(grid.get<station::Grid>()),
                            .room_cache = grid.try_get<station::rooms::RoomCache>()};
  const auto* sources = world.try_get<gravity::GravitySources>();
  space.ordinary_gravity = sources && sources->list.empty() && tuning.gravity > 0.f;
  std::vector<PlayerPosition> affected;
  std::optional<uint32_t> invalid;
  world.query<const gameplay::Player, const gameplay::PlayerCollider*, const Eigen::Matrix4f*>()
      .each([&](flecs::entity entity, const gameplay::Player& player, const gameplay::PlayerCollider* collider,
                const Eigen::Matrix4f* transform) {
        const bool valid_radius = collider && std::isfinite(collider->radius) &&
                                  collider->radius > 0.f;
        const bool valid_collider = valid_radius && collider->radius < tuning.eye_height;
        const bool valid_transform = transform && transform->allFinite();
        if (!valid_collider || !valid_transform) {
          invalid = std::min(invalid.value_or(player.id), player.id);
          return;
        }
        const Eigen::Vector3f head = math::ExtractTranslation(*transform);
        const float reach = tuning.eye_height + collider->radius;
        const Eigen::Vector3f extent = Eigen::Vector3f::Constant(reach + kCellSize);
        const Eigen::AlignedBox3f bounds(head - extent, head + extent);
        if (std::ranges::any_of(change.affected, [&](const auto& box) { return box.intersects(bounds); })) {
          affected.push_back({entity, player.id, collider->radius, *transform});
        } else {
          space.reserved.push_back({head, reach});
        }
      });
  if (invalid) {
    return std::unexpected(std::format("invalid collider or position for player {}", *invalid));
  }
  if (affected.empty()) {
    return std::vector<GraphPlayerPlacement> {};
  }
  if (!sources || !sources->list.empty()) {
    return std::unexpected("cannot plan a safe player position with generator-dependent gravity");
  }
  for (const auto& zone : change.gravity) {
    auto frame = graph_frames::FrameOfZone(zone.zone);
    frame.footprint = zone.footprint;
    space.frames.push_back(std::move(frame));
  }
  const auto poses = station::PosesOf(world.query<const station::Grid>());
  world.query<const station::Block>().each([&](flecs::entity entity, const station::Block& block) {
    if (std::ranges::find(change.removed, entity) == change.removed.end()) {
      const auto* door = entity.try_get<station::DoorState>();
      AddPlacementSolids(space.solids, block, poses, palette, door && door->leaf_blocks);
    }
  });
  for (const auto& block : change.added) {
    AddPlacementSolids(space.solids, block, poses, palette, false);
  }
  std::ranges::sort(affected, {}, &PlayerPosition::id);
  std::vector<GraphPlayerPlacement> result;
  for (const auto& player : affected) {
    const Eigen::Vector3f head = math::ExtractTranslation(player.transform);
    const auto current = RoomAt(edit.graph, edit.schema, space.pose.inverse() * head);
    std::optional<Eigen::Vector3f> position;
    if (current) {
      const auto index = graph::FindNode(edit.graph, *current);
      position = LivePositionInRoom(edit.graph.nodes[*index], edit.schema, head, player.radius, tuning, space);
      if (!position) {
        for (const auto& edge : edit.graph.edges) {
          if (edge.from != *current && edge.to != *current) {
            continue;
          }
          if (graph::OpeningKindOf(edit.schema, edge) != station::OpeningKind::kPassage) {
            continue;
          }
          const auto& other = edge.from == *current ? edge.to : edge.from;
          const auto neighbor = graph::FindNode(edit.graph, other);
          if (neighbor) {
            const auto candidate = LivePositionInRoom(edit.graph.nodes[*neighbor], edit.schema, head, player.radius,
                                                      tuning, space);
            if (candidate && (!position || (*candidate - head).squaredNorm() < (*position - head).squaredNorm())) {
              position = candidate;
            }
          }
        }
      }
    }
    if (!position) {
      return std::unexpected(std::format("no safe floor position for player {}", player.id));
    }
    space.reserved.push_back({*position, tuning.eye_height + player.radius});
    if (!position->isApprox(head, math::kEpsilon)) {
      Eigen::Matrix4f transform = player.transform;
      math::SetTranslation(*position, transform);
      result.push_back({player.entity, transform});
    }
  }
  return result;
}

std::expected<std::vector<GraphPlayerPlacement>, std::string> PlanGraphPlayerPlacements(
    flecs::world world, const graph::GraphSceneEdit& edit, const primitives::BlueprintGridPart& blueprint,
    std::span<const station::Block> panels, const primitives::Palette& palette, const PhysicsTuning& tuning,
    const std::optional<graph_frames::Frame>& frame) {
  const auto old_grid = station::MainGridData<station::Grid>(world);
  const auto old_pose = station::GridToWorld(old_grid->get());
  const bool same_pose = old_grid->get() == blueprint.grid;
  PlacementSpace space {.pose = station::GridToWorld(blueprint.grid), .frame = frame};
  const auto add_solid = [&](const station::Block& block) {
    const auto primitive = palette.Find(block.spec.type_id);
    if (primitive && primitive->get().Has(primitives::PrimitiveFlags::Solid)) {
      const auto cells = primitives::OccupiedCells(block);
      space.obstacles.emplace_back(cells.min.cast<float>() * kCellSize, cells.End().cast<float>() * kCellSize);
    }
  };
  std::ranges::for_each(blueprint.blocks, add_solid);
  std::ranges::for_each(panels, add_solid);

  std::vector<PlayerPosition> players;
  world.query<const gameplay::Player, const gameplay::PlayerCollider, const Eigen::Matrix4f>()
      .each([&](flecs::entity entity, const gameplay::Player& player, const gameplay::PlayerCollider& collider,
                const Eigen::Matrix4f& transform) {
        players.push_back({entity, player.id, collider.radius, transform});
      });
  std::ranges::sort(players, {}, &PlayerPosition::id);

  std::vector<GraphPlayerPlacement> placements;
  for (const auto& player : players) {
    const Eigen::Vector3f world_head = math::ExtractTranslation(player.transform);
    const Eigen::Vector3f old_head = old_pose.inverse() * world_head;
    if (!world_head.allFinite() || !std::isfinite(player.radius) || player.radius <= 0.f ||
        player.radius >= tuning.eye_height) {
      return std::unexpected(std::format("invalid collider or position for player {}", player.id));
    }
    const auto position = PlacePlayer(edit, old_head, player.radius, tuning, space);
    if (!position) {
      return std::unexpected(std::format("no safe floor position for player {}", player.id));
    }
    space.reserved.push_back({*position, player.radius});
    if (same_pose && (*position - old_head).cwiseAbs().maxCoeff() <= math::kEpsilon) {
      continue;
    }
    Eigen::Matrix4f transform = (space.pose * old_pose.inverse()).matrix() * player.transform;
    const Eigen::Vector3f new_head = space.pose * *position;
    math::SetTranslation(new_head, transform);
    placements.push_back({player.entity, transform});
  }
  return placements;
}

}  // namespace z13::building
