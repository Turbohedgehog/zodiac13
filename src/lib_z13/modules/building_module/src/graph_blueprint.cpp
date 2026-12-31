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

#include "graph_blueprint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>

#include <lib_core/utils/math.h>
#include <lib_core/utils/status.h>
#include <primitives/palette.h>
#include <primitives/wall_opening.h>

#include "graph_route_blueprint.h"
#include "station_graph/graph_diagnosis.h"
#include "station_graph/graph_editor.h"
#include "station_graph/graph_geometry.h"
#include "station_graph/graph_room_features.h"

namespace z13::editor::graph {
namespace {

using building::primitives::BlueprintGridPart;
using building::primitives::WallGeometry;
using station::OpeningKind;
using station::WallOpening;

using Cell = std::pair<int, int>;
using Slabs = std::map<int, std::set<Cell>>;

constexpr double kProfileFaceTolerance = 1e-6;

struct SideLocation {
  std::size_t room {};
  std::size_t side {};
};

struct Side {
  WallGeometry wall;
  int along;
  std::optional<SideLocation> owner;
  bool shared {};
  bool replaced_by_profile {};
  std::vector<WallOpening> openings;
};

Span Inner(const RoomBox& box, int axis) {
  const Span span = Along(box, axis);
  return {span.low + 1, span.high - 1};
}

Side MakeSide(const Node& room, int axis, bool upper, int height) {
  const int across = 1 - axis;
  const Span run = Inner(room.box, axis);
  const Span seam = Inner(room.box, across);
  Eigen::Vector3i a = room.box.origin;
  a[axis] = run.low;
  a[across] = upper ? seam.high : seam.low;
  ++a.z();
  Eigen::Vector3i b = a;
  b[axis] = run.high;
  return {.wall = {.node_a = a, .node_b = b, .stick_a = {.length = height}, .stick_b = {.length = height},
                   .thickness = upper ? 1 : -1},
          .along = axis};
}

struct ProfiledRoom {
  Route route;
  std::vector<std::size_t> side_faces;
  std::vector<int> covered_side_planes;
  std::vector<Side> additional_sides;
};

struct SideHeight {
  int low {};
  int high {};
};

struct TrimCandidate {
  std::size_t side_index {};
  SideHeight original_height;
  SideHeight target_height;
};

constexpr int kStraightProfileTransitionCells = 2;

std::optional<SideHeight> ProfileSideHeight(std::span<const ProfileCoordinates> outline,
                                            const Eigen::Vector2d& size, const Eigen::Vector2d& center, int side_y) {
  constexpr double kGridTolerance = 1e-6;
  constexpr double kHalfProfile = 0.5;
  if (!size.allFinite() || (size.array() <= 0).any()) {
    return std::nullopt;
  }
  const double side_coordinate = (side_y * station::kCellSize - center.x()) / size.x();
  if (std::abs(std::abs(side_coordinate) - kHalfProfile) > kGridTolerance) {
    return std::nullopt;
  }
  const auto height = [&](double normalized) -> std::optional<int> {
    const double cells = (center.y() + normalized * size.y()) / station::kCellSize;
    const double rounded = std::round(cells);
    const bool representable = rounded >= std::numeric_limits<int>::min() && rounded <= std::numeric_limits<int>::max();
    if (!representable || std::abs(cells - rounded) > kGridTolerance) {
      return std::nullopt;
    }
    return static_cast<int>(rounded);
  };
  std::optional<SideHeight> result;
  for (std::size_t i = 0; i < outline.size(); ++i) {
    const auto& first = outline[i];
    const auto& second = outline[(i + 1) % outline.size()];
    const bool in_plane = std::abs(first[0] - side_coordinate) <= kGridTolerance &&
                          std::abs(second[0] - side_coordinate) <= kGridTolerance;
    if (!in_plane) {
      continue;
    }
    const auto first_z = height(first[1]);
    const auto second_z = height(second[1]);
    if (result || !first_z || !second_z) {
      return std::nullopt;
    }
    if (*first_z == *second_z) {
      return std::nullopt;
    }
    result = SideHeight {.low = std::min(*first_z, *second_z), .high = std::max(*first_z, *second_z)};
  }
  return result;
}

bool Contains(Span outer, Span inner) {
  return outer.low <= inner.low && outer.high >= inner.high;
}

std::expected<std::array<Side, 4>, std::string> RoomSides(const Node& room, int height) {
  std::array sides {MakeSide(room, 0, false, height), MakeSide(room, 0, true, height),
                    MakeSide(room, 1, false, height), MakeSide(room, 1, true, height)};
  for (std::size_t i = 0; i < sides.size(); ++i) {
    auto openings = RoomFeatureOpenings(room, 1 - sides[i].along, i % 2 != 0, height);
    if (!openings) {
      return std::unexpected(openings.error());
    }
    sides[i].openings = std::move(*openings);
  }
  return sides;
}

std::expected<ProfiledRoom, std::string> MakeProfiledRoom(const Node& room, const Route& source,
                                                         std::array<Side, 4>& sides,
                                                         int height) {
  const auto error = [&](std::string_view detail) {
    return std::unexpected(std::format("profile in room '{}': {}", room.id, detail));
  };
  const Span run = Inner(room.box, 0);
  const Span width = Inner(room.box, 1);
  const int floor = room.box.origin.z() + 1;
  const int ceiling = floor + height;
  constexpr double kGridTolerance = 1e-6;
  const double cell = station::kCellSize;
  const Eigen::Vector2d size {source.profile_width / cell, source.profile_height / cell};
  if (!size.allFinite() || std::abs(size.x() - width.Length()) > kGridTolerance ||
      std::abs(size.y() - height) > kGridTolerance) {
    return error("the profile must match the room's inner width and height");
  }
  if (source.nodes.size() < 2 || source.links.size() != source.nodes.size() - 1) {
    return error("the profile needs an open chain");
  }
  const Eigen::Vector3d origin = room.box.origin.cast<double>() * cell;
  const Eigen::Vector2d center {(width.low + static_cast<double>(width.high)) / 2,
                               (floor + static_cast<double>(ceiling)) / 2};
  Route route = source;
  for (std::size_t i = 0; i < route.nodes.size(); ++i) {
    auto& node = route.nodes[i];
    const RoutePose pose = PoseOf(node);
    const Eigen::Vector3d cells = (origin + pose.position) / cell;
    if (!cells.allFinite() || (cells.tail<2>() - center).cwiseAbs().maxCoeff() > kGridTolerance ||
        !pose.orientation.isApprox(Eigen::Matrix3d::Identity(), kGridTolerance)) {
      return error("the profile needs aligned, centered sections");
    }
    if (i == 0 && std::abs(cells.x() - run.low) > kGridTolerance) {
      return error("the first section must meet the near end wall");
    }
    if (i + 1 == route.nodes.size() && std::abs(cells.x() - run.high) > kGridTolerance) {
      return error("the last section must meet the far end wall");
    }
    if (i > 0) {
      const auto& prior = source.nodes[i - 1];
      const auto& link = route.links[i - 1];
      if (node.position[0] <= prior.position[0] || link.from != prior.id || link.to != node.id) {
        return error("the profile needs consecutive sections along the room");
      }
    }
    Eigen::Map<Eigen::Vector3d>(node.position.data()) = origin + pose.position;
  }
  std::vector<Eigen::Vector2i> corners;
  corners.reserve(route.profile->size());
  for (const auto& point : *route.profile) {
    const Eigen::Vector2d corner = center + size.cwiseProduct(Eigen::Map<const Eigen::Vector2d>(point.data()));
    const Eigen::Vector2d rounded = corner.array().round();
    if ((corner - rounded).cwiseAbs().maxCoeff() > kGridTolerance) {
      return error("the profile corners must meet grid cells");
    }
    corners.push_back(rounded.cast<int>());
  }
  const auto has_flat_ceiling = [&](std::size_t i) {
    const auto& a = corners[i];
    const auto& b = corners[(i + 1) % corners.size()];
    return a.y() == ceiling && b.y() == ceiling &&
           std::min(a.x(), b.x()) <= width.low + (width.Length() - 1) / 2 &&
           std::max(a.x(), b.x()) > width.low + (width.Length() - 1) / 2;
  };
  bool flat_ceiling = false;
  int winding = 0;
  for (std::size_t i = 0; i < corners.size(); ++i) {
    const auto& first = corners[i];
    const auto& middle = corners[(i + 1) % corners.size()];
    const auto& last = corners[(i + 2) % corners.size()];
    const Eigen::Vector3i a {middle.x() - first.x(), middle.y() - first.y(), 0};
    const Eigen::Vector3i b {last.x() - middle.x(), last.y() - middle.y(), 0};
    const int cross = a.cross(b).z();
    const int turn = (cross > 0) - (cross < 0);
    if (turn == 0 || (winding != 0 && winding != turn)) {
      return error("a profile fitted to a room must be strictly convex");
    }
    winding = turn;
    flat_ceiling = flat_ceiling || has_flat_ceiling(i);
  }
  std::array<std::optional<std::size_t>, 2> faces;
  std::optional<Span> floor_span;
  for (std::size_t i = 0; i < corners.size(); ++i) {
    const auto& a = corners[i];
    const auto& b = corners[(i + 1) % corners.size()];
    if (a.y() == floor && b.y() == floor) {
      if (floor_span) {
        return error("the profile needs one flat floor");
      }
      floor_span = Span {std::min(a.x(), b.x()), std::max(a.x(), b.x())};
    }
    for (std::size_t side = 0; side < faces.size(); ++side) {
      const int y = side == 0 ? width.low : width.high;
      if (a.x() != y || b.x() != y) {
        continue;
      }
      if (faces[side]) {
        return error("each outer side needs one vertical face");
      }
      faces[side] = i;
    }
  }
  const bool has_legacy_faces = floor_span && flat_ceiling && faces[0] && faces[1];
  if (!has_legacy_faces) {
    return error("the profile needs a flat floor and ceiling and two vertical sides");
  }
  ProfiledRoom result {.route = std::move(route)};
  for (std::size_t side = 0; side < faces.size(); ++side) {
    auto& wall = sides[side];
    if (faces[side]) {
      const auto face = *faces[side];
      const auto& a = corners[face];
      const auto& b = corners[(face + 1) % corners.size()];
      const int low = std::min(a.y(), b.y());
      const int high = std::max(a.y(), b.y());
      for (auto& opening : wall.openings) {
        opening.sill -= low - floor;
        if (opening.sill < 0 || opening.sill + opening.height >= high - low) {
          return error("the window does not fit the profile face");
        }
      }
      wall.wall.node_a.z() = wall.wall.node_b.z() = low;
      wall.wall.stick_a.length = wall.wall.stick_b.length = high - low;
      result.side_faces.push_back(face);
    }
  }
  return result;
}

ProfiledRoom MakePrototypeRoom(const Node& room, Route route) {
  const Eigen::Vector3d origin = room.box.origin.cast<double>() * station::kCellSize;
  for (auto& node : route.nodes) {
    Eigen::Map<Eigen::Vector3d>(node.position.data()) += origin;
  }
  const Span width = Inner(room.box, 1);
  return {.route = std::move(route), .covered_side_planes = {width.low, width.high}};
}

bool KeepsRetainedSideFaces(const ProfiledRoom& room) {
  if (!room.route.profile_sections || room.side_faces.empty()) {
    return true;
  }
  const auto& base = *room.route.profile;
  const Eigen::Vector2d base_size {room.route.profile_width, room.route.profile_height};
  for (const auto& section : *room.route.profile_sections) {
    if (section.profile.size() != base.size()) {
      return false;
    }
    const Eigen::Vector2d section_size {section.width, section.height};
    for (const std::size_t face : room.side_faces) {
      const std::size_t next = (face + 1) % base.size();
      const Eigen::Vector2d first_base = Eigen::Vector2d {base[face][0], base[face][1]}.cwiseProduct(base_size);
      const Eigen::Vector2d second_base = Eigen::Vector2d {base[next][0], base[next][1]}.cwiseProduct(base_size);
      const Eigen::Vector2d first_section =
          Eigen::Vector2d {section.profile[face][0], section.profile[face][1]}.cwiseProduct(section_size);
      const Eigen::Vector2d second_section =
          Eigen::Vector2d {section.profile[next][0], section.profile[next][1]}.cwiseProduct(section_size);
      if (!first_base.isApprox(first_section, kProfileFaceTolerance) ||
          !second_base.isApprox(second_section, kProfileFaceTolerance)) {
        return false;
      }
    }
  }
  return true;
}

double ProfileCornerSetback(const Route& base, const Route& profile) {
  const Eigen::Vector2d base_size {base.profile_width, base.profile_height};
  const Eigen::Vector2d profile_size {profile.profile_width, profile.profile_height};
  double setback_squared = 0.;
  for (const auto& corner : *base.profile) {
    const Eigen::Vector2d point = Eigen::Map<const Eigen::Vector2d>(corner.data()).cwiseProduct(base_size);
    double nearest_squared = std::numeric_limits<double>::infinity();
    const auto& outline = *profile.profile;
    for (std::size_t i = 0; i < outline.size(); ++i) {
      const Eigen::Vector2d first = Eigen::Map<const Eigen::Vector2d>(outline[i].data()).cwiseProduct(profile_size);
      const auto& end = outline[(i + 1) % outline.size()];
      const Eigen::Vector2d edge = Eigen::Map<const Eigen::Vector2d>(end.data()).cwiseProduct(profile_size) - first;
      const double length_squared = edge.squaredNorm();
      const double along = length_squared > 0. ? std::clamp((point - first).dot(edge) / length_squared, 0., 1.) : 0.;
      nearest_squared = std::min(nearest_squared, (point - first - along * edge).squaredNorm());
    }
    setback_squared = std::max(setback_squared, nearest_squared);
  }
  return std::sqrt(setback_squared);
}

Status AddStraightRoomEndTransitions(const Node& room, const PropertySchema& schema, ProfiledRoom& profile) {
  const auto& original = profile.route;
  if (original.nodes.size() != 2 || original.links.size() != 1 || !original.profile) {
    return std::unexpected("a straight room profile needs one end-to-end link");
  }
  if (original.profile->size() < 3) {
    return std::unexpected("a straight room profile needs at least three vertices");
  }
  const double cell = station::kCellSize;
  const auto& start = original.nodes.front();
  const auto& end = original.nodes.back();
  Node rectangular_room = room;
  if (rectangular_room.features) {
    rectangular_room.features->straight_profile.reset();
    rectangular_room.features->straight_profile_size.reset();
  }
  const Route rectangular_route = StraightRoomRoute(rectangular_room, schema);
  const int available = (Inner(room.box, 0).Length() - 1) / 2;
  // Give the transverse corner movement axial room so the transition does not form a sharp seam.
  const double setback_cells = ProfileCornerSetback(rectangular_route, original) / cell;
  const double transition = std::max<double>(kStraightProfileTransitionCells, std::ceil(setback_cells));
  const int transition_cells = static_cast<int>(std::min<double>(available, transition));
  if (transition_cells < 1) {
    return std::unexpected("the room is too short for an end profile transition");
  }

  const auto& edited_outline = *original.profile;
  const double edited_width = original.profile_width;
  const double edited_height = original.profile_height;
  const std::string near_id = room.id + "-near-profile";
  const std::string far_id = room.id + "-far-profile";
  Route route = original;
  RouteNode near = start;
  near.id = near_id;
  near.position[0] += transition_cells * cell;
  RouteNode far = end;
  far.id = far_id;
  far.position[0] -= transition_cells * cell;
  route.nodes = {start, near, far, end};
  route.links.clear();
  for (std::size_t i = 1; i < route.nodes.size(); ++i) {
    route.links.push_back({.from = route.nodes[i - 1].id, .to = route.nodes[i].id});
  }

  const auto& rectangle = *rectangular_route.profile;
  route.profile = edited_outline.size() == rectangle.size() ? AlignProfile(rectangle, edited_outline) : rectangle;
  route.profile_width = rectangular_route.profile_width;
  route.profile_height = rectangular_route.profile_height;
  route.profile_sections = std::vector {RouteProfileSection {
      .links = route.links, .width = edited_width, .height = edited_height, .profile = edited_outline}};
  profile.route = std::move(route);
  return {};
}

void TrimStraightWindowSides(const Node& room, ProfiledRoom& profile, std::array<Side, 4>& sides) {
  Route& route = profile.route;
  const auto has_transition_slices = [](const Route& candidate) {
    return candidate.nodes.size() == 4 && candidate.profile_sections && candidate.profile_sections->size() == 1;
  };
  if (!route.profile || !has_transition_slices(route)) {
    return;
  }
  const auto& section = route.profile_sections->front();
  if (section.links != route.links) {
    return;
  }
  const Eigen::Vector2d center = PoseOf(route.nodes.front()).position.tail<2>();
  const Eigen::Vector2d original_size {route.profile_width, route.profile_height};
  const Eigen::Vector2d edited_size {section.width, section.height};
  std::vector<TrimCandidate> candidates;
  int near_transition = kStraightProfileTransitionCells;
  int far_transition = kStraightProfileTransitionCells;
  const int run_length = Inner(room.box, 0).Length();
  for (std::size_t side_index = 0; side_index < sides.size(); ++side_index) {
    const Side& side = sides[side_index];
    const bool private_longitudinal_side = side.along == 0 && !side.shared && !side.owner;
    if (!private_longitudinal_side || side.openings.empty()) {
      continue;
    }
    const int side_y = side.wall.node_a.y();
    const auto original_height = ProfileSideHeight(*route.profile, original_size, center, side_y);
    const auto target_height = ProfileSideHeight(section.profile, edited_size, center, side_y);
    const auto preserves_wall_base = [&] {
      return target_height->low == original_height->low && target_height->high <= original_height->high;
    };
    if (!original_height || !target_height || !preserves_wall_base()) {
      return;
    }
    if (target_height->high == original_height->high) {
      continue;
    }
    for (const auto& opening : side.openings) {
      const int near_margin = opening.offset - building::primitives::kMinSideSteps;
      const int far_margin = run_length - opening.offset - opening.width - building::primitives::kMinSideSteps;
      const int sill = side.wall.node_a.z() + opening.sill;
      const bool fits_vertically = target_height->low + building::primitives::kMinSideSteps <= sill &&
                                   sill + opening.height + building::primitives::kMinLintelCells <= target_height->high;
      if (near_margin < 1 || far_margin < 1 || !fits_vertically) {
        return;
      }
      near_transition = std::min(near_transition, near_margin);
      far_transition = std::min(far_transition, far_margin);
    }
    candidates.push_back({.side_index = side_index, .original_height = *original_height,
                          .target_height = *target_height});
  }
  const bool has_transition_room = near_transition >= 1 && far_transition >= 1 &&
                                   near_transition + far_transition < run_length;
  if (candidates.empty() || !has_transition_room) {
    return;
  }

  const int run_start = sides[candidates.front().side_index].wall.node_a.x();
  const int run_end = sides[candidates.front().side_index].wall.node_b.x();
  const int near_x = run_start + near_transition;
  const int far_x = run_end - far_transition;
  route.nodes[1].position[0] = near_x * station::kCellSize;
  route.nodes[2].position[0] = far_x * station::kCellSize;
  for (const auto& candidate : candidates) {
    Side& side = sides[candidate.side_index];
    const auto original_height = candidate.original_height;
    const auto target_height = candidate.target_height;
    const auto segment = [&](int start_x, int end_x, SideHeight start_height, SideHeight end_height,
                             std::vector<WallOpening> openings) {
      Side result = side;
      result.wall.node_a.x() = start_x;
      result.wall.node_b.x() = end_x;
      result.wall.node_a.z() = start_height.low;
      result.wall.node_b.z() = end_height.low;
      result.wall.stick_a.length = start_height.high - start_height.low;
      result.wall.stick_b.length = end_height.high - end_height.low;
      result.openings = std::move(openings);
      return result;
    };
    std::vector<WallOpening> center_openings = side.openings;
    for (auto& opening : center_openings) {
      opening.offset = run_start + opening.offset - near_x;
      opening.sill += side.wall.node_a.z() - target_height.low;
    }
    profile.additional_sides.push_back(segment(run_start, near_x, original_height, target_height, {}));
    profile.additional_sides.push_back(segment(far_x, run_end, target_height, original_height, {}));
    side = segment(near_x, far_x, target_height, target_height, std::move(center_openings));
  }
}

void AddBlock(BlueprintGridPart& result, uint32_t type, Eigen::Vector3i cell, Eigen::Vector3i size) {
  result.blocks.push_back({.spec = {.type_id = type, .size = size}, .cell = cell});
}

Status AddLamps(BlueprintGridPart& result, const Node& room, int height, int count,
                const building::primitives::Primitive& lamp) {
  const int along = room.box.size.x() >= room.box.size.y() ? 0 : 1;
  const Span run = Inner(room.box, along);
  const Span across = Inner(room.box, 1 - along);
  const Eigen::Vector3i size = lamp.min_size;
  if (count <= 0 || count * size[along] > run.Length() || size[1 - along] > across.Length() || size.z() > height) {
    return std::unexpected(std::format("room '{}' has no space for {} lamps", room.id, count));
  }
  Eigen::Vector3i cell = room.box.origin;
  cell[1 - along] = across.low + across.Length() / 2 - size[1 - along] / 2;
  cell.z() += height + 1 - size.z();
  for (int i = 0; i < count; ++i) {
    cell[along] = run.low + ((2 * i + 1) * run.Length()) / (2 * count) - size[along] / 2;
    AddBlock(result, lamp.id, cell, size);
  }
  return {};
}

Status AddWall(BlueprintGridPart& result, Side& side) {
  constexpr int kMaxWallRun = 32;
  const int start = side.wall.node_a[side.along];
  const int length = side.wall.node_b[side.along] - start;
  std::ranges::sort(side.openings, {}, &WallOpening::offset);
  for (int first = 0; first < length;) {
    int last = std::min(first + kMaxWallRun, length);
    for (const auto& opening : side.openings) {
      if (opening.offset - 1 < last && last < opening.offset + opening.width + 1) {
        last = opening.offset - 1;
      }
    }
    if (last <= first) {
      return std::unexpected("an opening is too wide for a wall segment");
    }
    auto piece = side.wall;
    piece.node_a[side.along] = start + first;
    piece.node_b[side.along] = start + last;
    std::vector<WallOpening> openings;
    for (auto opening : side.openings) {
      if (first <= opening.offset && opening.offset + opening.width <= last) {
        opening.offset -= first;
        openings.push_back(opening);
      }
    }
    result.walls.push_back(piece);
    result.openings.push_back(std::move(openings));
    first = last;
  }
  return {};
}

Status StitchJunctions(BlueprintGridPart& part) {
  struct Junction {
    Eigen::Vector3i start;
    Eigen::Vector3i end;
    std::set<int> cuts;
  };
  std::vector<Junction> junctions;
  for (const auto& wall : part.walls) {
    junctions.push_back({.start = wall.node_a, .end = wall.node_b});
  }
  for (std::size_t i = 0; i < part.walls.size(); ++i) {
    const auto& wall = part.walls[i];
    const int axis = wall.node_a.x() == wall.node_b.x() ? 1 : 0;
    const int across = 1 - axis;
    auto& junction = junctions[i];
    for (const bool end : {false, true}) {
      const Eigen::Vector3i& node = end ? wall.node_b : wall.node_a;
      const int step = end ? 1 : -1;
      const auto touches = [&](const WallGeometry& candidate) {
        return &candidate != &wall && (candidate.node_a == node || candidate.node_b == node);
      };
      if (std::ranges::any_of(part.walls, touches)) {
        continue;
      }
      for (std::size_t j = 0; j < part.walls.size(); ++j) {
        const auto& through = part.walls[j];
        if (through.node_a.z() != node.z() || through.node_a[axis] != node[axis] + step ||
            through.node_b[axis] != through.node_a[axis] || through.thickness != -step ||
            node[across] <= through.node_a[across] || node[across] >= through.node_b[across]) {
          continue;
        }
        (end ? junction.end : junction.start)[axis] = through.node_a[axis];
        junctions[j].cuts.insert(node[across]);
        break;
      }
    }
  }
  decltype(part.walls) walls;
  decltype(part.openings) openings;
  for (std::size_t i = 0; i < part.walls.size(); ++i) {
    const auto& original = part.walls[i];
    const auto& junction = junctions[i];
    const int axis = original.node_a.x() == original.node_b.x() ? 1 : 0;
    const auto append = [&](int low, int high) -> Status {
      auto wall = original;
      wall.node_a[axis] = low;
      wall.node_b[axis] = high;
      std::vector<WallOpening> piece;
      for (auto opening : part.openings[i]) {
        const int start = original.node_a[axis] + opening.offset;
        if (start < low || start >= high) {
          continue;
        }
        if (start == low || start + opening.width >= high) {
          return std::unexpected("a wall junction overlaps an opening");
        }
        opening.offset = start - low;
        piece.push_back(opening);
      }
      walls.push_back(wall);
      openings.push_back(std::move(piece));
      return {};
    };
    int low = junction.start[axis];
    for (const int cut : junction.cuts) {
      if (const auto added = append(low, cut); !added) {
        return added;
      }
      low = cut;
    }
    if (const auto added = append(low, junction.end[axis]); !added) {
      return added;
    }
  }
  part.walls = std::move(walls);
  part.openings = std::move(openings);
  return {};
}

void AddSlabs(BlueprintGridPart& result, Slabs slabs, const building::primitives::Primitive& floor, int max_block_cells) {
  for (auto& [z, cells] : slabs) {
    while (!cells.empty()) {
      const auto [y, x] = *cells.begin();
      int width = 1;
      while (width < std::min(floor.max_size.x(), max_block_cells) && cells.contains({y, x + width})) {
        ++width;
      }
      int depth = 1;
      for (; depth < std::min(floor.max_size.y(), max_block_cells); ++depth) {
        bool full = true;
        for (int dx = 0; dx < width; ++dx) {
          full = full && cells.contains({y + depth, x + dx});
        }
        if (!full) {
          break;
        }
      }
      for (int dy = 0; dy < depth; ++dy) {
        for (int dx = 0; dx < width; ++dx) {
          cells.erase({y + dy, x + dx});
        }
      }
      AddBlock(result, floor.id, {x, y, z}, {width, depth, 1});
    }
  }
}

struct RoomLayout {
  std::vector<std::array<Side, 4>> walls;
  std::vector<std::optional<ProfiledRoom>> profiles;
};

std::expected<RoomLayout, std::string> ResolveRoomLayout(const Graph& graph, const PropertySchema& schema,
                                                        int max_size_cells) {
  RoomLayout layout;
  auto& [walls, profiles] = layout;
  for (const Node& node : graph.nodes) {
    if (node.box.size.minCoeff() < kMinRoomCells || node.box.size.maxCoeff() > max_size_cells ||
        node.box.origin.maxCoeff() > std::numeric_limits<int>::max() - max_size_cells - 42) {
      return std::unexpected(std::format("room '{}' has unsupported bounds", node.id));
    }
    if (auto checked = CheckProperties(schema.node, node.properties); !checked) {
      return std::unexpected(checked.error());
    }
    const int height = HeightOf(node, schema);
    auto sides = RoomSides(node, height);
    if (!sides) {
      return std::unexpected(sides.error());
    }
    const bool routed = HasProfileRoute(node);
    const bool straight = node.features && node.features->straight_profile;
    if (routed) {
      auto fitted_sides = *sides;
      const auto& route = *node.features->gravity_route;
      auto fitted = MakeProfiledRoom(node, route, fitted_sides, height);
      if (fitted) {
        if (!KeepsRetainedSideFaces(*fitted)) {
          fitted->side_faces.clear();
          fitted->covered_side_planes = {fitted_sides[0].wall.node_a.y(), fitted_sides[1].wall.node_a.y()};
        }
        profiles.emplace_back(std::move(*fitted));
        *sides = std::move(fitted_sides);
      } else {
        profiles.emplace_back(MakePrototypeRoom(node, route));
      }
    } else if (straight) {
      auto profile = MakePrototypeRoom(node, StraightRoomRoute(node, schema));
      if (auto added = AddStraightRoomEndTransitions(node, schema, profile); !added) {
        return std::unexpected(std::format("profile in room '{}': {}", node.id, added.error()));
      }
      profiles.emplace_back(std::move(profile));
    } else {
      profiles.emplace_back();
    }
    walls.push_back(std::move(*sides));
  }
  if (auto problems = Problems(graph, schema); !problems.empty()) {
    return std::unexpected(problems.front().message);
  }

  std::map<std::pair<std::size_t, std::size_t>, Side*> shared_sides;
  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    for (std::size_t j = i + 1; j < graph.nodes.size(); ++j) {
      const Node& a = graph.nodes[i];
      const Node& b = graph.nodes[j];
      const auto shared = SharedWall(a, b, schema);
      if (!shared) {
        continue;
      }
      const int axis = Overlap(Along(a.box, 0), Along(b.box, 0))->Length() == 1 ? 1 : 0;
      const bool a_lower = a.box.origin[1 - axis] < b.box.origin[1 - axis];
      const auto first_side = static_cast<std::size_t>(2 * axis + a_lower);
      const auto second_side = static_cast<std::size_t>(2 * axis + !a_lower);
      SideLocation owner {i, first_side};
      Side* first = &walls[i][first_side];
      Side* second = &walls[j][second_side];
      if (axis == 0) {
        for (Side* side : {first, second}) {
          const auto& node = side == first ? a : b;
          const int floor = node.box.origin.z() + 1;
          const int sill_shift = side->wall.node_a.z() - floor;
          for (auto& opening : side->openings) {
            opening.sill += sill_shift;
          }
          side->wall.node_a.z() = side->wall.node_b.z() = floor;
          side->wall.stick_a.length = side->wall.stick_b.length = HeightOf(node, schema);
        }
      }
      const Span first_run = Inner(a.box, axis);
      const Span second_run = Inner(b.box, axis);
      if (!Contains(first_run, second_run) && !Contains(second_run, first_run)) {
        return std::unexpected(std::format("rooms '{}' and '{}' share only part of both sides", a.id, b.id));
      }
      if (!Contains(first_run, second_run) ||
          (first_run.Length() == second_run.Length() && first->wall.stick_a.length < second->wall.stick_a.length)) {
        std::swap(first, second);
        owner = {j, second_side};
      }
      first->wall.stick_a.length = std::max(first->wall.stick_a.length, second->wall.stick_a.length);
      first->wall.stick_b.length = first->wall.stick_a.length;
      first->shared = second->shared = true;
      second->owner = owner;
      shared_sides.emplace(std::pair{i, j}, first);
    }
  }

  for (const Edge& edge : graph.edges) {
    const auto from = FindNode(graph, edge.from);
    const auto to = FindNode(graph, edge.to);
    if (!from || !to) {
      return std::unexpected(std::format("passage '{}' has unknown room", edge.id));
    }
    const auto owner = shared_sides.find(std::minmax(*from, *to));
    if (owner == shared_sides.end() || owner->second->owner) {
      return std::unexpected(std::format("passage '{}' has no shared wall", edge.id));
    }
    if (auto checked = CheckProperties(schema.edge, edge.properties); !checked) {
      return std::unexpected(checked.error());
    }
    Side& side = *owner->second;
    const auto values = WithDefaults(schema.edge, edge.properties);
    const auto kind = OpeningKindOf(schema, edge);
    if (!kind) {
      return std::unexpected(std::format("unknown opening kind for '{}'", edge.id));
    }
    const Span stretch = *Overlap(Inner(graph.nodes[*from].box, side.along), Inner(graph.nodes[*to].box, side.along));
    const int width = std::get<int>(values.at("width"));
    constexpr int kSideMargin = building::primitives::kMinSideSteps;
    if (width + 2 * kSideMargin > stretch.Length()) {
      return std::unexpected(std::format("opening '{}' is {} cells wide and needs {} cells of shared wall", edge.id,
                                         width, width + 2 * kSideMargin));
    }
    const int offset = stretch.low + (stretch.Length() - width) / 2 - side.wall.node_a[side.along];
    const bool window = *kind == OpeningKind::kWindow;
    const WallOpening opening {.kind = *kind, .offset = offset, .width = width,
                               .sill = window ? 4 : 0, .height = window ? 5 : 10};
    for (const auto& other : side.openings) {
      if (Overlap({opening.offset - kSideMargin, opening.offset + opening.width + kSideMargin},
                  {other.offset - kSideMargin, other.offset + other.width + kSideMargin})) {
        return std::unexpected(std::format("passage '{}' overlaps another opening", edge.id));
      }
    }
    side.openings.push_back(opening);
  }

  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    auto& profile = profiles[i];
    if (!profile || HasProfileRoute(graph.nodes[i])) {
      continue;
    }
    TrimStraightWindowSides(graph.nodes[i], *profile, walls[i]);
    for (auto& side : walls[i]) {
      if (side.along == 0 && !side.shared && side.openings.empty()) {
        side.replaced_by_profile = true;
        std::erase(profile->covered_side_planes, side.wall.node_a.y());
      }
    }
  }

  return layout;
}

}  // namespace

std::expected<ProfileRoomSurfaces, std::string> BuildProfileRoomPreview(
    const ProfileRoomContext& context, const building::primitives::Palette& palette) {
  const auto index = FindNode(context.graph, context.room_id);
  if (!index) {
    return std::unexpected("the profile room is no longer in the graph");
  }
  auto layout = ResolveRoomLayout(context.graph, context.schema, palette.max_size_cells);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  auto& profile = layout->profiles[*index];
  ProfileRoomSurfaces result;
  BlueprintGridPart panels;
  const auto& room = context.graph.nodes[*index];
  auto route = profile ? profile->route : StraightRoomRoute(room, context.schema);
  const std::array<std::size_t, 3> rectangular_walls {3, 1, 2};
  const bool ceiling = std::get<bool>(WithDefaults(context.schema.node, room.properties).at("ceiling"));
  const auto sides = profile ? std::span<const std::size_t>(profile->side_faces)
                             : std::span<const std::size_t>(rectangular_walls).first(ceiling ? 2 : 3);
  if (!profile) {
    const Eigen::Vector3d origin = room.box.origin.cast<double>() * station::kCellSize;
    for (auto& node : route.nodes) {
      Eigen::Map<Eigen::Vector3d>(node.position.data()) += origin;
    }
  }
  const auto covered = profile ? std::span<const int>(profile->covered_side_planes) : std::span<const int> {};
  if (auto added = AppendProfileWalls(route, palette, panels, ProfileWallOptions {
          .window_faces = sides, .inner_faces = &result.walls, .covered_side_planes = covered,
          .keep_x_extent = !HasProfileRoute(room), .prototype = profile.has_value(),
          .straight_room_transitions = profile.has_value() && !HasProfileRoute(room)}); !added) {
    return std::unexpected(added.error());
  }
  std::optional<Span> run;
  if (context.run) {
    const auto& nodes = route.nodes;
    const auto first = std::ranges::find(nodes, (*context.run)[0], &RouteNode::id);
    const auto last = std::ranges::find(nodes, (*context.run)[1], &RouteNode::id);
    if (first == nodes.end() || last == nodes.end() || first >= last) {
      return std::unexpected("invalid selected profile preview boundaries");
    }
    run = Span {static_cast<int>(std::lround(first->position[0] / station::kCellSize)),
                static_cast<int>(std::lround(last->position[0] / station::kCellSize))};
    std::erase_if(result.walls, [&](const auto& face) {
      return std::ranges::any_of(face, [&](const auto& point) { return point.x() < run->low || point.x() > run->high; });
    });
  }
  BlueprintGridPart wall_segments;
  for (auto& side : layout->walls[*index]) {
    if (side.replaced_by_profile) {
      continue;
    }
    Side& actual = side.owner ? layout->walls[side.owner->room][side.owner->side] : side;
    if (auto added = AddWall(wall_segments, actual); !added) {
      return std::unexpected(added.error());
    }
  }
  if (profile) {
    for (auto& side : profile->additional_sides) {
      if (auto added = AddWall(wall_segments, side); !added) {
        return std::unexpected(added.error());
      }
    }
  }
  const auto append_surface = [&](const WallGeometry& wall, const station::Block& block) {
    Eigen::Vector3i top_a = wall.node_a;
    Eigen::Vector3i top_b = wall.node_b;
    top_a.z() += wall.stick_a.length;
    top_b.z() += wall.stick_b.length;
    std::array quad {wall.node_a, wall.node_b, top_b, top_a};
    if (run) {
      const int first = quad[0].x();
      const int last = quad[1].x();
      const bool outside = first == last ? (first < run->low || first > run->high)
                                         : (last <= run->low || first >= run->high);
      if (outside) {
        return;
      }
      for (auto& point : quad) {
        point.x() = std::clamp(point.x(), run->low, run->high);
      }
    }
    auto& faces = block.spec.type_id == station::kGlassPanelPrimitiveId ? result.windows : result.walls;
    faces.push_back({quad[0], quad[1], quad[2]});
    faces.push_back({quad[0], quad[2], quad[3]});
  };
  for (std::size_t i = 0; i < wall_segments.walls.size(); ++i) {
    if (auto added = building::primitives::OpeningPanels(wall_segments.walls[i], {}, wall_segments.openings[i],
                                                        palette, append_surface); !added) {
      return std::unexpected(added.error());
    }
  }
  return result;
}

std::expected<BlueprintGridPart, std::string> BuildGraphBlueprint(
    const Graph& graph, const PropertySchema& schema, const building::primitives::Palette& palette, int max_block_cells,
    GeneratedSlabRange* slabs) {
  if (max_block_cells < 1) {
    return std::unexpected("the block cell limit must be positive");
  }
  const auto grid = GraphGrid(graph);
  if (!grid) {
    return std::unexpected(grid.error());
  }

  const auto floor = palette.Find("Floor");
  const auto lamp = palette.Find("Lamp");
  const auto spawn = palette.Find("SpawnPoint");
  if (!floor || !lamp || !spawn) {
    return std::unexpected("the station palette needs Floor, Lamp and SpawnPoint");
  }

  auto layout = ResolveRoomLayout(graph, schema, palette.max_size_cells);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  auto& [walls, profiles] = *layout;

  BlueprintGridPart result {.grid = *grid};
  Slabs floors;
  Slabs ceilings;
  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    const auto& node = graph.nodes[i];
    const auto& profile = profiles[i];
    const Span run = Inner(node.box, 0);
    const int z = node.box.origin.z();
    const int height = HeightOf(node, schema);
    const auto values = WithDefaults(schema.node, node.properties);
    const Span xs = Along(node.box, 0);
    const Span ys = Along(node.box, 1);
    for (int y = ys.low; y < ys.high; ++y) {
      for (int x = xs.low; x < xs.high; ++x) {
        if (profile && run.low <= x && x < run.high) {
          continue;
        }
        floors[z].emplace(y, x);
        if (std::get<bool>(values.at("ceiling"))) {
          ceilings[z + height + 1].emplace(y, x);
        }
      }
    }
    if (std::get<bool>(values.at("lamp"))) {
      const auto lamps = AddLamps(result, node, height, std::get<int>(values.at("lamp_count")), lamp->get());
      if (!lamps) {
        return std::unexpected(lamps.error());
      }
    }
    if (std::get<bool>(values.at("spawn"))) {
      const Eigen::Vector2i center = node.box.origin.head<2>() + node.box.size / 2;
      Eigen::Vector3i cell {center.x() - 2, center.y() - 2, z + 1};
      constexpr int kSpawnWidth = 4;
      AddBlock(result, spawn->get().id, cell, {kSpawnWidth, kSpawnWidth, 1});
    }
  }

  for (auto& room : walls) {
    for (Side& side : room) {
      if (side.owner || side.replaced_by_profile) {
        continue;
      }
      if (const auto added = AddWall(result, side); !added) {
        return std::unexpected(added.error());
      }
    }
  }
  for (auto& profile : profiles) {
    if (!profile) {
      continue;
    }
    for (Side& side : profile->additional_sides) {
      if (const auto added = AddWall(result, side); !added) {
        return std::unexpected(added.error());
      }
    }
  }
  if (!graph.routes.empty()) {
    if (const auto stitched = StitchJunctions(result); !stitched) {
      return std::unexpected(stitched.error());
    }
  }
  const auto slab_begin = result.blocks.size();
  AddSlabs(result, std::move(floors), floor->get(), max_block_cells);
  AddSlabs(result, std::move(ceilings), floor->get(), max_block_cells);
  if (slabs) {
    *slabs = {.begin = slab_begin, .end = result.blocks.size()};
  }
  for (std::size_t i = 0; i < profiles.size(); ++i) {
    const auto& profile = profiles[i];
    if (!profile) {
      continue;
    }
    if (auto added = AppendProfileWalls(profile->route, palette, result, ProfileWallOptions {
            .window_faces = profile->side_faces, .covered_side_planes = profile->covered_side_planes,
            .keep_x_extent = !HasProfileRoute(graph.nodes[i]), .prototype = true,
            .straight_room_transitions = !HasProfileRoute(graph.nodes[i])}); !added) {
      return std::unexpected(added.error());
    }
  }
  return result;
}

}  // namespace z13::editor::graph
