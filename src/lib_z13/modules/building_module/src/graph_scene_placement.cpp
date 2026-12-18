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

#include <graph_frames/gravity_field.h>
#include <lib_core/utils/math.h>
#include <primitives/palette.h>
#include <primitives/placement.h>
#include <primitives_generated.h>
#include <station_graph/graph_geometry.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/station/grid_pose.h>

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
      const auto values = graph::WithDefaults(schema.edge, edge.properties);
      if (std::get<std::string>(values.at("kind")) == "Window") {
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

}  // namespace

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
