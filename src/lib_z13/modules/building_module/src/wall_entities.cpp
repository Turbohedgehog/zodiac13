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

#include "wall_entities.h"

#include <algorithm>
#include <format>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <utility>

#include <lib_core/state/state_markers.h>

#include <z13/components/station/state_changes.h>

namespace z13::building {

namespace {

using z13::station::WallId;
using z13::station::WallNode;
using z13::station::WallSegment;

std::optional<flecs::entity> Find(flecs::world world, const std::string& name) {
  const flecs::entity entity = world.lookup(name.c_str());
  return entity ? std::optional(entity) : std::nullopt;
}

std::string NodeName(WallId id) {
  return std::format("WallNode_{}", id);
}

std::string SegmentName(WallId id) {
  return std::format("WallSegment_{}", id);
}

std::string OpeningName(WallId id) {
  return std::format("WallOpening_{}", id);
}

bool UsesNode(flecs::world world, WallId node_id, WallId except_segment) {
  bool used = false;
  world.query<const WallSegment>().each([&](const WallSegment& segment) {
    used = used || (segment.id != except_segment && (segment.node_a == node_id || segment.node_b == node_id));
  });
  return used;
}

flecs::entity MakeNode(flecs::world world, WallId id, const Eigen::Vector3i& cell, z13::station::GridId grid) {
  const flecs::entity node = world.entity(NodeName(id).c_str())
                                 .add<z13::flecs_tools::StateEntity>()
                                 .set(WallNode {.id = id, .grid = grid, .cell = cell});
  z13::gameplay::RecordStateChange(node, z13::gameplay::StateChangeKind::kSet);
  return node;
}

}  // namespace

flecs::entity SpawnWallNode(
    flecs::world world, z13::gameplay::SpawnNamer& namer, const Eigen::Vector3i& cell, z13::station::GridId grid) {
  return MakeNode(world, namer.NextId(), cell, grid);
}

flecs::entity SpawnWallSegment(flecs::world world, z13::gameplay::SpawnNamer& namer, const WallSegment& segment) {
  WallSegment made = segment;
  made.id = namer.NextId();
  const flecs::entity entity =
      world.entity(SegmentName(made.id).c_str()).add<z13::flecs_tools::StateEntity>().set(made);
  z13::gameplay::RecordStateChange(entity, z13::gameplay::StateChangeKind::kSet);
  return entity;
}

WallId WallNodeAt(
    flecs::world world, z13::gameplay::SpawnNamer& namer, const Eigen::Vector3i& cell, z13::station::GridId grid) {
  std::optional<WallId> found;
  world.query<const WallNode>().each([&](const WallNode& node) {
    if (!found && node.grid == grid && node.cell == cell) {
      found = node.id;
    }
  });
  if (found) {
    return *found;
  }
  const WallId id = namer.NextId();
  MakeNode(world, id, cell, grid);
  return id;
}

flecs::entity SpawnWall(
    flecs::world world, z13::gameplay::SpawnNamer& namer, const z13::building::primitives::WallGeometry& wall,
    z13::station::GridId grid) {
  const WallId node_a = WallNodeAt(world, namer, wall.node_a, grid);
  const WallId node_b = WallNodeAt(world, namer, wall.node_b, grid);
  return SpawnWallSegment(world, namer,
                          WallSegment {.node_a = node_a, .node_b = node_b, .stick_a = wall.stick_a,
                                       .stick_b = wall.stick_b, .thickness = wall.thickness,
                                       .diagonal = wall.diagonal});
}

void SetWallGeometry(flecs::entity entity, z13::gameplay::SpawnNamer& namer,
                     const z13::building::primitives::WallGeometry& wall) {
  const auto world = entity.world();
  const WallSegment old = entity.get<WallSegment>();
  const auto grid = WallSegmentGrid(world, old.id);
  const WallId node_a = WallNodeAt(world, namer, wall.node_a, grid);
  const WallId node_b = WallNodeAt(world, namer, wall.node_b, grid);
  entity.set(WallSegment {.id = old.id, .node_a = node_a, .node_b = node_b,
                          .stick_a = wall.stick_a, .stick_b = wall.stick_b,
                          .thickness = wall.thickness, .diagonal = wall.diagonal});
  z13::gameplay::RecordStateChange(entity, z13::gameplay::StateChangeKind::kSet);
  for (const WallId id : {old.node_a, old.node_b}) {
    if (id == node_a || id == node_b || UsesNode(world, id, old.id)) {
      continue;
    }
    if (const auto node = FindWallNode(world, id)) {
      const auto& value = node->get<WallNode>();
      z13::gameplay::RecordStateChange(*node, z13::gameplay::StateChangeKind::kRemoved, value.cell, value.grid);
      node->destruct();
    }
  }
}

JointWall JointWallOf(
    const WallSegment& segment, const Eigen::Vector3i& cell_a, const Eigen::Vector3i& cell_b,
    std::vector<z13::station::WallOpening> openings) {
  return {.id = segment.id,
          .node_a = segment.node_a,
          .node_b = segment.node_b,
          .geometry = {.node_a = cell_a,
                       .node_b = cell_b,
                       .stick_a = segment.stick_a,
                       .stick_b = segment.stick_b,
                       .thickness = segment.thickness,
                       .diagonal = segment.diagonal},
          .openings = std::move(openings)};
}

flecs::entity SpawnWallOpening(
    flecs::world world, z13::gameplay::SpawnNamer& namer, const z13::station::WallOpening& opening) {
  z13::station::WallOpening made = opening;
  made.id = namer.NextId();
  const flecs::entity entity =
      world.entity(OpeningName(made.id).c_str()).add<z13::flecs_tools::StateEntity>().set(made);
  z13::gameplay::RecordStateChange(entity, z13::gameplay::StateChangeKind::kSet);
  return entity;
}

std::set<WallId> SegmentsWithOpenings(flecs::world world) {
  std::set<WallId> segments;
  world.query<const z13::station::WallOpening>().each(
      [&segments](const z13::station::WallOpening& opening) { segments.insert(opening.segment_id); });
  return segments;
}

std::optional<flecs::entity> FindWallNode(flecs::world world, WallId id) {
  return Find(world, NodeName(id));
}

std::optional<flecs::entity> FindWallSegment(flecs::world world, WallId id) {
  return Find(world, SegmentName(id));
}

std::optional<flecs::entity> FindWallOpening(flecs::world world, WallId id) {
  return Find(world, OpeningName(id));
}

std::optional<Eigen::Vector3i> WallSegmentCell(flecs::world world, WallId segment_id) {
  const auto segment = FindWallSegment(world, segment_id);
  const auto node = segment ? FindWallNode(world, segment->get<WallSegment>().node_a) : std::nullopt;
  return node ? std::optional(node->get<WallNode>().cell) : std::nullopt;
}

z13::station::GridId WallSegmentGrid(flecs::world world, WallId segment_id) {
  const auto segment = FindWallSegment(world, segment_id);
  const auto node = segment ? FindWallNode(world, segment->get<WallSegment>().node_a) : std::nullopt;
  return node ? node->get<WallNode>().grid : z13::station::kMainGrid;
}

std::vector<JointWall> JointWallsOf(flecs::world world) {
  std::map<WallId, Eigen::Vector3i> cells;
  world.query<const WallNode>().each([&cells](const WallNode& node) { cells.emplace(node.id, node.cell); });
  std::map<WallId, std::vector<z13::station::WallOpening>> openings;
  world.query<const z13::station::WallOpening>().each(
      [&openings](const z13::station::WallOpening& opening) { openings[opening.segment_id].push_back(opening); });
  std::vector<JointWall> walls;
  world.query<const WallSegment>().each([&](const WallSegment& segment) {
    const auto a = cells.find(segment.node_a);
    const auto b = cells.find(segment.node_b);
    if (a != cells.end() && b != cells.end()) {
      walls.push_back(JointWallOf(segment, a->second, b->second, openings[segment.id]));
    }
  });
  std::ranges::sort(walls, {}, &JointWall::id);
  for (JointWall& wall : walls) {
    std::ranges::sort(wall.openings, {}, &z13::station::WallOpening::id);
  }
  return walls;
}

std::vector<JointWall> JointWallsWith(flecs::world world, const z13::building::primitives::WallGeometry& wall) {
  std::vector<JointWall> walls = JointWallsOf(world);
  using StandingNode = std::pair<Eigen::Vector3i, WallId>;
  std::vector<StandingNode> nodes;
  world.query<const WallNode>().each([&nodes](const WallNode& node) { nodes.emplace_back(node.cell, node.id); });
  WallId next_node = std::accumulate(
      nodes.begin(), nodes.end(), WallId {},
      [](WallId highest, const StandingNode& node) { return std::max(highest, node.second); });
  const auto node_at = [&](const Eigen::Vector3i& cell) {
    const auto standing = std::ranges::find(nodes, cell, &StandingNode::first);
    if (standing != nodes.end()) {
      return standing->second;
    }
    nodes.emplace_back(cell, ++next_node);
    return next_node;
  };
  const WallId node_a = node_at(wall.node_a);
  const WallId node_b = node_at(wall.node_b);
  const WallId id = walls.empty() ? 1 : walls.back().id + 1;
  walls.push_back({.id = id, .node_a = node_a, .node_b = node_b, .geometry = wall});
  return walls;
}

void DestroyWallSegment(flecs::world world, WallId segment_id) {
  const auto segment = FindWallSegment(world, segment_id);
  if (!segment) {
    return;
  }
  const WallSegment gone = segment->get<WallSegment>();
  std::vector<flecs::entity> openings;
  world.query<const z13::station::WallOpening>().each(
      [&](flecs::entity entity, const z13::station::WallOpening& opening) {
        if (opening.segment_id == segment_id) {
          openings.push_back(entity);
        }
      });
  const std::optional<Eigen::Vector3i> segment_cell = WallSegmentCell(world, segment_id);
  const z13::station::GridId segment_grid = WallSegmentGrid(world, segment_id);
  for (const flecs::entity opening : openings) {
    z13::gameplay::RecordStateChange(opening, z13::gameplay::StateChangeKind::kRemoved, segment_cell, segment_grid);
    opening.destruct();
  }
  z13::gameplay::RecordStateChange(*segment, z13::gameplay::StateChangeKind::kRemoved, segment_cell, segment_grid);
  segment->destruct();
  for (const WallId node_id : {gone.node_a, gone.node_b}) {
    if (const auto node = FindWallNode(world, node_id); node && !UsesNode(world, node_id, gone.id)) {
      z13::gameplay::RecordStateChange(*node, z13::gameplay::StateChangeKind::kRemoved, node->get<WallNode>().cell, node->get<WallNode>().grid);
      node->destruct();
    }
  }
}

}  // namespace z13::building
