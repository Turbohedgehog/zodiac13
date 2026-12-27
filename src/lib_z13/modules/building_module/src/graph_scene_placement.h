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

#pragma once

#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>
#include <graph_frames/frame.h>
#include <primitives/blueprint.h>
#include <station_graph/graph_scene_edit.h>
#include <z13_settings/physics_tuning.h>

namespace z13::building {

struct GraphPlayerPlacement {
  flecs::entity player;
  Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
};

struct LiveProfileChange {
  std::span<const flecs::entity> removed;
  std::span<const station::Block> added;
  std::span<const Eigen::AlignedBox3f> affected;
  std::span<const primitives::BlueprintGravityZone> gravity;
};

std::expected<std::vector<GraphPlayerPlacement>, std::string> PlanLiveProfilePlacements(
    flecs::world world, const editor::graph::GraphSceneEdit& edit, const LiveProfileChange& change,
    const primitives::Palette& palette, const PhysicsTuning& tuning);

std::expected<std::vector<GraphPlayerPlacement>, std::string> PlanGraphPlayerPlacements(
    flecs::world world, const editor::graph::GraphSceneEdit& edit,
    const primitives::BlueprintGridPart& blueprint, std::span<const station::Block> panels,
    const primitives::Palette& palette, const PhysicsTuning& tuning, const std::optional<graph_frames::Frame>& frame);

}  // namespace z13::building
