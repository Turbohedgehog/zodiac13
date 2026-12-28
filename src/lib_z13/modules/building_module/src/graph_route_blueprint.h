/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *     http://apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <lib_core/utils/status.h>
#include <primitives/blueprint.h>
#include <primitives/triangle_panel.h>
#include <station_graph/route_nodes.h>

namespace z13::editor::graph {

// A rectangle in the two grid axes perpendicular to the route's axis.
struct RouteClip {
  Eigen::Vector2i origin = Eigen::Vector2i::Zero();
  Eigen::Vector2i size = Eigen::Vector2i::Zero();
};

struct ProfileWallOptions {
  std::span<const std::size_t> window_faces;
  std::vector<building::primitives::Triangle>* inner_faces {};
  std::span<const int> covered_side_planes;
  bool keep_x_extent {};
  bool prototype {};
  bool straight_room_transitions {};
};

double ProfileAreaTwice(std::span<const ProfileCoordinates> profile);
std::vector<ProfileCoordinates> AlignProfile(std::span<const ProfileCoordinates> profile,
                                             std::span<const ProfileCoordinates> reference);

// Profile routes use local X along the route, Y across it, and Z up.
z13::Status AppendProfileWalls(const Route& route, const building::primitives::Palette& palette,
                               building::primitives::BlueprintGridPart& part,
                               std::span<const std::size_t> window_faces = {},
                               std::vector<building::primitives::Triangle>* inner_faces = nullptr);
z13::Status AppendProfileWalls(const Route& route, const building::primitives::Palette& palette,
                               building::primitives::BlueprintGridPart& part, ProfileWallOptions options);

// The ring builder supports uniformly sampled planar closed routes.
std::optional<Eigen::Vector3d> RouteCenter(const Route& route);
std::expected<void, std::string> AppendRouteShell(
    const Route& route, std::span<const RouteClip> clips, const building::primitives::Palette& palette,
    building::primitives::SceneBlueprint& scene, station::GridId grid);

}  // namespace z13::editor::graph
