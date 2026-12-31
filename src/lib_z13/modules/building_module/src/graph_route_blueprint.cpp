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

#include "graph_route_blueprint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <Eigen/Geometry>
#include <Eigen/LU>
#include <primitives/panel_prism.h>
#include <primitives/palette.h>
#include <primitives/wall_panel.h>
#include <station_graph/graph_json.h>
#include <z13/components/station/grid.h>

namespace z13::editor::graph {
namespace {

using building::primitives::PrismCorner;
using building::primitives::PrismFrame;
using Point = Eigen::Vector2i;
using Polygon = std::vector<Point>;

struct ProfileSlice {
  Eigen::Vector3d center {Eigen::Vector3d::Zero()};
  std::vector<Eigen::Vector3i> vertices;
  std::vector<double> perimeter;
};

struct ProfileEnvelope {
  int minimum_y {std::numeric_limits<int>::max()};
  int maximum_y {std::numeric_limits<int>::min()};
  int minimum_z {std::numeric_limits<int>::max()};
  int maximum_z {std::numeric_limits<int>::min()};

  void Extend(const Eigen::Vector3i& point) {
    minimum_y = std::min(minimum_y, point.y());
    maximum_y = std::max(maximum_y, point.y());
    minimum_z = std::min(minimum_z, point.z());
    maximum_z = std::max(maximum_z, point.z());
  }
};

using ProfileTriangle = building::primitives::Triangle;

constexpr double kTolerance = 1e-6;
constexpr double kRouteLinkCrossingTolerance = 1e-6;
constexpr double kSurfaceDistanceTolerance = 1e-6;  // Grid cells.
constexpr int kEndTransitionOverlapCells = 1;
constexpr int kShellCells = 2;
constexpr int kPlateCells = 1;
constexpr std::size_t kMinClosedRouteNodes = 3;
constexpr double kPoseTolerance = 1e-5;

bool MatchesRoutePose(const RoutePose& pose, const Eigen::Vector3d& center, const Eigen::Vector3d& radial,
                      const Eigen::Vector3d& axis, double radius) {
  return (pose.position - center - radius * radial).norm() <= kPoseTolerance &&
         (pose.orientation.col(0) - radial).norm() <= kPoseTolerance &&
         (pose.orientation.col(2) - axis).norm() <= kPoseTolerance;
}

bool HasValidRouteProfile(const Route& route, std::size_t samples) {
  return std::isfinite(route.profile_width) && std::isfinite(route.profile_height) &&
         route.profile_height > 0 && route.lamp_count >= 0 && static_cast<std::size_t>(route.lamp_count) <= samples;
}

std::optional<std::vector<double>> PerimeterParameters(std::span<const ProfileCoordinates> profile, const Eigen::Vector2d& size) {
  std::vector<double> parameters(profile.size() + 1);
  for (std::size_t i = 0; i < profile.size(); ++i) {
    const Eigen::Map<const Eigen::Vector2d> first(profile[i].data());
    const Eigen::Map<const Eigen::Vector2d> second(profile[(i + 1) % profile.size()].data());
    const Eigen::Vector2d edge = (second - first).cwiseProduct(size);
    parameters[i + 1] = parameters[i] + edge.stableNorm();
  }
  const double length = parameters.back();
  if (!std::isfinite(length)) {
    return std::nullopt;
  }
  if (length > 0.0) {
    for (double& parameter : parameters) {
      parameter /= length;
    }
  }
  return parameters;
}

std::vector<ProfileTriangle> StitchSlices(const ProfileSlice& first, const ProfileSlice& second) {
  std::vector<ProfileTriangle> triangles;
  triangles.reserve(first.vertices.size() + second.vertices.size());
  std::size_t first_vertex = 1;
  std::size_t second_vertex = 1;
  while (first_vertex < first.perimeter.size() || second_vertex < second.perimeter.size()) {
    const double first_next = first_vertex < first.perimeter.size()
                                  ? first.perimeter[first_vertex]
                                  : std::numeric_limits<double>::infinity();
    const double second_next = second_vertex < second.perimeter.size()
                                   ? second.perimeter[second_vertex]
                                   : std::numeric_limits<double>::infinity();
    const Eigen::Vector3i prior_first = first.vertices[(first_vertex - 1) % first.vertices.size()];
    const Eigen::Vector3i prior_second = second.vertices[(second_vertex - 1) % second.vertices.size()];
    if (first_next + kTolerance < second_next) {
      const Eigen::Vector3i next_first = first.vertices[first_vertex % first.vertices.size()];
      triangles.push_back({prior_first, next_first, prior_second});
      ++first_vertex;
    } else if (second_next + kTolerance < first_next) {
      const Eigen::Vector3i next_second = second.vertices[second_vertex % second.vertices.size()];
      triangles.push_back({prior_first, next_second, prior_second});
      ++second_vertex;
    } else {
      const Eigen::Vector3i next_first = first.vertices[first_vertex % first.vertices.size()];
      const Eigen::Vector3i next_second = second.vertices[second_vertex % second.vertices.size()];
      triangles.push_back({prior_first, next_first, next_second});
      triangles.push_back({prior_first, next_second, prior_second});
      ++first_vertex;
      ++second_vertex;
    }
  }
  return triangles;
}

std::expected<station::Block, std::string> ProfilePanelBlock(
    const ProfileTriangle& face, int axis, int direction, int thickness,
    const building::primitives::Palette& palette, const std::optional<ProfileEnvelope>& envelope,
    bool overlap_inward) {
  const int plan_x_axis = axis == 0 ? 1 : 0;
  const int plan_z_axis = axis == 2 ? 1 : 2;
  const auto clamp_to_envelope = [&](int value) {
    if (!envelope) {
      return value;
    }
    const int minimum = axis == 1 ? envelope->minimum_y : envelope->minimum_z;
    const int maximum = axis == 1 ? envelope->maximum_y : envelope->maximum_z;
    return std::clamp(value, minimum, maximum);
  };
  overlap_inward |= !envelope;
  for (const auto& point : face) {
    const int end = point[axis] + direction * thickness;
    overlap_inward |= clamp_to_envelope(end) != end;
  }

  std::array<PrismCorner, building::primitives::kTriangleCorners> corners;
  for (std::size_t i = 0; i < face.size(); ++i) {
    const auto& point = face[i];
    // Inward overlap seals seams between panels thickened along different axes.
    const int near = overlap_inward ? clamp_to_envelope(point[axis] - direction) : point[axis];
    const int far = clamp_to_envelope(point[axis] + direction * thickness);
    corners[i] = {.plan = {point[plan_x_axis], point[plan_z_axis]}, .from = near, .to = far};
  }
  const PrismFrame frame {.x_axis = plan_x_axis, .y_axis = axis, .z_axis = plan_z_axis};
  return building::primitives::PrismBlock(frame, corners, palette);
}

bool CrossesAtInterior(const Eigen::Vector3d& a, const Eigen::Vector3d& b, const Eigen::Vector3d& c,
                       const Eigen::Vector3d& d) {
  const Eigen::Vector3d first = b - a;
  const Eigen::Vector3d second = d - c;
  const Eigen::Vector3d normal = first.cross(second);
  const double normal_squared = normal.squaredNorm();
  if (normal_squared <= kRouteLinkCrossingTolerance * kRouteLinkCrossingTolerance ||
      std::abs((c - a).dot(normal)) > kRouteLinkCrossingTolerance * std::sqrt(normal_squared)) {
    return false;
  }
  const double first_fraction = (c - a).cross(second).dot(normal) / normal_squared;
  const double second_fraction = (c - a).cross(first).dot(normal) / normal_squared;
  return first_fraction > kRouteLinkCrossingTolerance && first_fraction < 1.0 - kRouteLinkCrossingTolerance &&
         second_fraction > kRouteLinkCrossingTolerance && second_fraction < 1.0 - kRouteLinkCrossingTolerance;
}

Eigen::AlignedBox<int, 3> SurfaceBounds(const building::primitives::Triangle& triangle) {
  Eigen::AlignedBox<int, 3> bounds;
  for (const auto& vertex : triangle) {
    bounds.extend(vertex);
  }
  return bounds;
}

using Surface = std::array<Eigen::Vector3d, 3>;

bool OverlapsOnEdgeAxes(const Surface& first, const Surface& second, const Eigen::Vector3d& normal) {
  for (std::size_t edge = 0; edge < first.size(); ++edge) {
    const auto& origin = first[edge];
    const Eigen::Vector3d axis = normal.cross(first[(edge + 1) % first.size()] - origin);
    const auto project = [&](const Eigen::Vector3d& vertex) { return axis.dot(vertex - origin); };
    const auto [first_min, first_max] = std::ranges::minmax(first, {}, project);
    const auto [second_min, second_max] = std::ranges::minmax(second, {}, project);
    const double overlap = std::min(project(first_max), project(second_max)) -
                           std::max(project(first_min), project(second_min));
    if (overlap <= kSurfaceDistanceTolerance * axis.norm()) {
      return false;
    }
  }
  return true;
}

using LineInterval = Eigen::AlignedBox<double, 1>;

LineInterval SurfaceSection(const Surface& surface, const Eigen::Vector3d& plane_origin,
                            const Eigen::Vector3d& plane_normal, const Eigen::Vector3d& line) {
  std::array<double, 3> distances;
  std::ranges::transform(surface, distances.begin(), [&](const auto& vertex) {
    const double distance = plane_normal.dot(vertex - plane_origin);
    return std::abs(distance) <= kSurfaceDistanceTolerance ? 0.0 : distance;
  });

  LineInterval section;
  for (std::size_t i = 0; i < surface.size(); ++i) {
    const std::size_t next = (i + 1) % surface.size();
    const double start = distances[i];
    const double end = distances[next];
    if (start == 0.0) {
      section.extend(LineInterval::VectorType {line.dot(surface[i] - plane_origin)});
    }
    if (start * end < 0.0) {
      const double fraction = start / (start - end);
      const Eigen::Vector3d point = surface[i] + fraction * (surface[next] - surface[i]);
      section.extend(LineInterval::VectorType {line.dot(point - plane_origin)});
    }
  }
  return section;
}

bool CrossesSurface(const building::primitives::Triangle& first, const building::primitives::Triangle& second) {
  const auto convert = [](const building::primitives::Triangle& triangle) -> Surface {
    return {triangle[0].cast<double>(), triangle[1].cast<double>(), triangle[2].cast<double>()};
  };
  const auto a = convert(first);
  const auto b = convert(second);
  const Eigen::Vector3d a_normal = (a[1] - a[0]).cross(a[2] - a[0]);
  const Eigen::Vector3d b_normal = (b[1] - b[0]).cross(b[2] - b[0]);
  const double a_length = a_normal.norm();
  const double b_length = b_normal.norm();
  if (a_length <= kSurfaceDistanceTolerance || b_length <= kSurfaceDistanceTolerance) {
    return false;
  }
  const Eigen::Vector3d a_unit = a_normal / a_length;
  const Eigen::Vector3d b_unit = b_normal / b_length;
  if (std::ranges::all_of(b, [&](const auto& vertex) {
        return std::abs(a_unit.dot(vertex - a[0])) <= kSurfaceDistanceTolerance;
      })) {
    // The separating axis theorem requires positive overlap on all edge normals.
    return OverlapsOnEdgeAxes(a, b, a_normal) && OverlapsOnEdgeAxes(b, a, a_normal);
  }
  const Eigen::Vector3d direction = a_unit.cross(b_unit);
  const double direction_length = direction.norm();
  if (direction_length <= std::numeric_limits<double>::epsilon()) {
    return false;
  }
  const auto shared_vertices = std::ranges::count_if(first, [&](const auto& vertex) {
    return std::ranges::any_of(second, [&](const auto& other) { return (vertex - other).isZero(); });
  });
  if (shared_vertices >= 2) {
    return false;  // Noncoplanar triangles with a common edge meet only at that seam.
  }

  const Eigen::Vector3d line = direction / direction_length;
  const auto a_section = SurfaceSection(a, b[0], b_unit, line);
  const auto b_section = SurfaceSection(b, a[0], a_unit, line);
  if (a_section.isEmpty() || b_section.isEmpty()) {
    return false;
  }
  const double shift = line.dot(a[0] - b[0]);
  const double overlap = std::min(a_section.max().x(), b_section.max().x() + shift) -
                         std::max(a_section.min().x(), b_section.min().x() + shift);
  return overlap > kSurfaceDistanceTolerance;
}

bool FitsShellGrid(double inner_cells, double width_cells, int max_width_cells, double furthest_cell) {
  return inner_cells > kShellCells && width_cells >= 2 * kPlateCells + 1 && width_cells <= max_width_cells &&
         furthest_cell <= std::numeric_limits<int>::max() / 2;
}

int Cross(const Point& a, const Point& b, const Point& c) {
  const auto ab = (b - a).cast<int64_t>().eval();
  const auto bc = (c - b).cast<int64_t>().eval();
  const int64_t cross = ab.x() * bc.y() - ab.y() * bc.x();
  return (cross > 0) - (cross < 0);
}

Polygon Clip(const Polygon& polygon, int axis, int line, int sign) {
  Polygon result;
  for (size_t i = 0; i < polygon.size(); ++i) {
    const Point& a = polygon[i];
    const Point& b = polygon[(i + 1) % polygon.size()];
    const double da = sign * (double(a[axis]) - line);
    const double db = sign * (double(b[axis]) - line);
    if (da >= 0) {
      result.push_back(a);
    }
    if (da * db < 0) {
      Point p = a;
      p[axis] = line;
      p[1 - axis] = static_cast<int>(std::nearbyint(a[1 - axis] + (double(b[1 - axis]) - a[1 - axis]) * da / (da - db)));
      result.push_back(p);
    }
  }
  return result;
}

std::vector<Polygon> Subtract(Polygon polygon, const RouteClip& clip) {
  const Point high = clip.origin + clip.size;
  Point lower = polygon.front();
  Point upper = polygon.front();
  for (const Point& point : polygon) {
    lower = lower.cwiseMin(point);
    upper = upper.cwiseMax(point);
  }
  if ((upper.array() <= clip.origin.array()).any() || (lower.array() >= high.array()).any()) {
    return {std::move(polygon)};
  }
  std::vector<Polygon> result;
  for (const auto [axis, line, sign] : std::array<std::array<int, 3>, 4>{{
           {0, clip.origin.x(), -1}, {0, high.x(), 1}, {1, clip.origin.y(), -1}, {1, high.y(), 1}}}) {
    auto outside = Clip(polygon, axis, line, sign);
    if (outside.size() >= 3) {
      result.push_back(std::move(outside));
    }
    polygon = Clip(polygon, axis, line, -sign);
    if (polygon.empty()) {
      break;
    }
  }
  return result;
}

Polygon Corners(const Polygon& polygon) {
  Polygon result;
  for (size_t i = 0; i < polygon.size(); ++i) {
    if (Cross(polygon[(i + polygon.size() - 1) % polygon.size()], polygon[i],
              polygon[(i + 1) % polygon.size()]) != 0) {
      result.push_back(polygon[i]);
    }
  }
  return result;
}

std::expected<void, std::string> AddPlate(
    building::primitives::BlueprintGridPart& part, const Polygon& polygon, const PrismFrame& frame, int axial,
    const building::primitives::Palette& palette) {
  const Polygon corners = Corners(polygon);
  if (corners.size() < 3) {
    return {};
  }
  auto add = [&](std::span<const Point> points) -> std::expected<void, std::string> {
    std::vector<PrismCorner> prism;
    for (const auto& point : points) {
      prism.push_back({.plan = point, .from = axial, .to = axial + kPlateCells});
    }
    auto block = building::primitives::PrismBlock(frame, prism, palette);
    if (!block) {
      return std::unexpected(block.error());
    }
    part.blocks.push_back(*block);
    return {};
  };
  if (corners.size() <= 4) {
    return add(corners);
  }
  for (size_t i = 1; i + 1 < corners.size(); ++i) {
    const std::array<Point, 3> triangle {corners[0], corners[i], corners[i + 1]};
    if (auto status = add(triangle); !status) {
      return status;
    }
  }
  return {};
}

Eigen::Vector3d Angles(const Eigen::Matrix3d& rotation) {
  constexpr double kDegrees = 180.0 / std::numbers::pi;
  const double horizontal = std::hypot(rotation(0, 0), rotation(1, 0));
  const bool vertical = horizontal < kTolerance;
  return kDegrees * Eigen::Vector3d {
      std::atan2(vertical ? -rotation(0, 1) : rotation(1, 0), vertical ? rotation(1, 1) : rotation(0, 0)),
      std::atan2(rotation(2, 0), horizontal),
      vertical ? 0.0 : std::atan2(rotation(2, 1), rotation(2, 2))};
}

}  // namespace

std::vector<ProfileCoordinates> AlignProfile(std::span<const ProfileCoordinates> profile,
                                         std::span<const ProfileCoordinates> reference) {
  std::vector<ProfileCoordinates> aligned(profile.begin(), profile.end());
  if (ProfileAreaTwice(aligned) * ProfileAreaTwice(reference) < 0.0) {
    std::ranges::reverse(aligned);
  }
  const Eigen::Map<const Eigen::Vector2d> start(reference.front().data());
  const auto closest = std::ranges::min_element(aligned, {}, [&](const ProfileCoordinates& point) {
    return (Eigen::Map<const Eigen::Vector2d>(point.data()) - start).squaredNorm();
  });
  std::rotate(aligned.begin(), closest, aligned.end());
  return aligned;
}

double ProfileAreaTwice(std::span<const ProfileCoordinates> profile) {
  double area = 0.0;
  for (std::size_t i = 0; i < profile.size(); ++i) {
    Eigen::Matrix2d edge;
    edge.col(0) = Eigen::Map<const Eigen::Vector2d>(profile[i].data());
    edge.col(1) = Eigen::Map<const Eigen::Vector2d>(profile[(i + 1) % profile.size()].data());
    area += edge.determinant();
  }
  return area;
}

z13::Status AppendProfileWalls(const Route& route, const building::primitives::Palette& palette,
                               building::primitives::BlueprintGridPart& part,
                               std::span<const std::size_t> window_faces, std::vector<building::primitives::Triangle>* inner_faces) {
  return AppendProfileWalls(route, palette, part, ProfileWallOptions {.window_faces = window_faces,
                                                                      .inner_faces = inner_faces});
}

z13::Status AppendProfileWalls(const Route& route, const building::primitives::Palette& palette,
                               building::primitives::BlueprintGridPart& part, ProfileWallOptions options) {
  using building::primitives::Triangle;
  std::optional<Route> expanded_route;
  const Route* build_route = &route;
  const auto has_full_profile_section = [](const Route& candidate) {
    return candidate.profile_sections &&
           std::ranges::contains(*candidate.profile_sections, candidate.links, &RouteProfileSection::links);
  };
  if (route.nodes.size() == 2 && route.links.size() == 1 && has_full_profile_section(route)) {
    expanded_route = route;
    Route& expanded = *expanded_route;
    const auto start = std::ranges::find(route.nodes, route.links.front().from, &RouteNode::id);
    const auto end = std::ranges::find(route.nodes, route.links.front().to, &RouteNode::id);
    if (start == route.nodes.end() || end == route.nodes.end()) {
      return std::unexpected("a profile section needs a continuous path through the route");
    }
    RouteNode middle;
    middle.id = std::format("{}-profile-midpoint", route.id);
    while (std::ranges::any_of(expanded.nodes, [&](const RouteNode& node) { return node.id == middle.id; })) {
      middle.id.push_back('_');
    }
    const Eigen::Vector3d middle_position =
        (Eigen::Map<const Eigen::Vector3d>(start->position.data()) +
         Eigen::Map<const Eigen::Vector3d>(end->position.data())) * 0.5;
    middle.position = {middle_position.x(), middle_position.y(), middle_position.z()};
    const Eigen::Quaterniond start_rotation(start->rotation[0], start->rotation[1], start->rotation[2], start->rotation[3]);
    const Eigen::Quaterniond end_rotation(end->rotation[0], end->rotation[1], end->rotation[2], end->rotation[3]);
    const Eigen::Quaterniond middle_rotation = start_rotation.normalized().slerp(0.5, end_rotation.normalized());
    middle.rotation = {middle_rotation.w(), middle_rotation.x(), middle_rotation.y(), middle_rotation.z()};
    expanded.nodes.push_back(std::move(middle));
    expanded.links = {{.from = start->id, .to = expanded.nodes.back().id},
                      {.from = expanded.nodes.back().id, .to = end->id}};
    for (auto& section : *expanded.profile_sections) {
      if (section.links == route.links) {
        section.links = expanded.links;
      }
    }
    build_route = &expanded;
  }
  const Route& build = *build_route;
  if (!build.profile || build.profile->size() < 3 || build.links.empty()) {
    return std::unexpected("a profile wall needs a polygon and at least one route link");
  }
  const auto& profile = *build.profile;
  if (!options.prototype && !IsNormalizedRouteProfile(profile)) {
    return std::unexpected("invalid route profile outline");
  }
  const Eigen::Vector2d dimensions {build.profile_width, build.profile_height};
  if (!dimensions.allFinite() || (dimensions.array() <= 0.0).any()) {
    return std::unexpected("invalid profile dimensions");
  }
  const double area_twice = ProfileAreaTwice(profile);
  if (!std::isfinite(area_twice) || (!options.prototype && std::abs(area_twice) <= kTolerance)) {
    return std::unexpected("invalid profile area");
  }

  std::unordered_map<std::string_view, const RouteProfileSection*> section_at_node;
  std::size_t vertex_count = profile.size();
  bool needs_perimeter_stitch = false;
  if (build.profile_sections) {
    std::set<std::pair<std::string_view, std::string_view>> section_links;
    for (const auto& section : *build.profile_sections) {
      if (section.links.empty() || (!options.prototype && section.links.size() < 2)) {
        return std::unexpected("a profile section needs at least two links for transitions");
      }
      const Eigen::Vector2d size {section.width, section.height};
      const bool valid_dimensions = size.allFinite() && (size.array() > 0.0).all();
      const bool corresponding_outline = section.profile.size() == profile.size() &&
                                         IsNormalizedRouteProfile(section.profile) &&
                                         ProfileAreaTwice(section.profile) * area_twice > 0.0;
      if (!valid_dimensions || (!options.prototype && !corresponding_outline) || section.profile.size() < 3) {
        return std::unexpected("a profile section needs valid dimensions and matching vertices and winding");
      }
      const auto selection = SelectRoute(build, section.links.front().from, section.links.size(), section.links);
      if (!selection.error.empty() || selection.route.links != section.links) {
        return std::unexpected("a profile section needs a continuous path through the route");
      }
      for (const auto& link : section.links) {
        if (!section_links.emplace(link.from, link.to).second) {
          return std::unexpected("route profile sections share a link");
        }
      }
      vertex_count = std::max(vertex_count, section.profile.size());
      needs_perimeter_stitch |= profile.size() != section.profile.size() ||
                                ProfileAreaTwice(section.profile) * area_twice < 0.0;
      if (section.links.size() == 1) {
        const auto& only_link = section.links.front();
        const bool starts_at_route_end = !std::ranges::contains(build.links, only_link.from, &RouteLink::to);
        const bool ends_at_route_end = !std::ranges::contains(build.links, only_link.to, &RouteLink::from);
        if (!starts_at_route_end) {
          section_at_node.try_emplace(only_link.from, &section);
        }
        if (!ends_at_route_end) {
          section_at_node.try_emplace(only_link.to, &section);
        }
      }
      // Leave the boundary slices on the base profile, so adjacent links meet on the same vertices.
      for (std::size_t i = 1; i < section.links.size(); ++i) {
        const auto& id = section.links[i].from;
        const auto count = std::ranges::count_if(build.links, [&](const auto& link) {
          return link.from == id || link.to == id;
        });
        if (!options.prototype && (count != 2 || section_at_node.contains(id))) {
          return std::unexpected("route profile sections need unbranched interior nodes");
        }
        section_at_node.insert_or_assign(id, &section);
      }
    }
  }
  const bool stitch_perimeters = needs_perimeter_stitch && options.prototype && options.window_faces.empty();
  std::unordered_map<std::string_view, ProfileSlice> slices;
  for (std::size_t i = 0; i < build.nodes.size(); ++i) {
    const auto& node = build.nodes[i];
    const RoutePose pose = PoseOf(node);
    ProfileSlice slice {.center = pose.position};
    const auto section = section_at_node.find(node.id);
    std::span<const ProfileCoordinates> outline = section == section_at_node.end() ? profile : section->second->profile;
    const Eigen::Vector2d size = section == section_at_node.end()
                                    ? dimensions
                                    : Eigen::Vector2d {section->second->width, section->second->height};
    const auto aligned = stitch_perimeters ? AlignProfile(outline, profile) : std::vector<ProfileCoordinates> {};
    const auto points = stitch_perimeters ? std::span<const ProfileCoordinates>(aligned) : outline;
    slice.vertices.reserve(stitch_perimeters ? points.size() : vertex_count);
    if (stitch_perimeters) {
      auto perimeter = PerimeterParameters(points, size);
      if (!perimeter) {
        return std::unexpected(std::format("profile at '{}' has an invalid perimeter", node.id));
      }
      slice.perimeter = std::move(*perimeter);
    }
    const std::size_t samples = stitch_perimeters ? points.size() : vertex_count;
    for (std::size_t j = 0; j < samples; ++j) {
      const auto& point = stitch_perimeters ? points[j] : outline[j * outline.size() / vertex_count];
      const Eigen::Vector3d offset {0.0, point[0] * size.x(), point[1] * size.y()};
      const Eigen::Vector3d cells = (pose.position + pose.orientation * offset) / station::kCellSize;
      constexpr double kMaxPanelCoordinate = std::numeric_limits<int>::max() / 4;
      if (!cells.allFinite() || cells.cwiseAbs().maxCoeff() > kMaxPanelCoordinate) {
        return std::unexpected(std::format("profile at '{}' lies outside the grid", node.id));
      }
      slice.vertices.push_back(cells.array().round().cast<int>().matrix());
    }
    if (!slices.emplace(node.id, std::move(slice)).second) {
      return std::unexpected(std::format("duplicate profile node '{}'", node.id));
    }
  }
  if (expanded_route) {
    const auto start = slices.find(build.links.front().from);
    const auto middle = slices.find(build.links.front().to);
    const auto end = slices.find(build.links.back().to);
    if (start == slices.end() || middle == slices.end() || end == slices.end()) {
      return std::unexpected("a single-link profile needs two distinct route transitions");
    }
    const Eigen::Array3d start_cells = (start->second.center / station::kCellSize).array().round();
    const Eigen::Array3d middle_cells = (middle->second.center / station::kCellSize).array().round();
    const Eigen::Array3d end_cells = (end->second.center / station::kCellSize).array().round();
    if ((start_cells == middle_cells).all() || (middle_cells == end_cells).all()) {
      return std::unexpected("the route link is too short for two distinct profile transitions on the grid");
    }
    const Eigen::Vector3d x_axis = Eigen::Vector3d::UnitX();
    const bool aligned_with_x = std::ranges::all_of(build.nodes, [&](const RouteNode& node) {
      return std::abs(std::abs(PoseOf(node).orientation.col(0).dot(x_axis)) - 1.0) <= kPoseTolerance;
    });
    options.keep_x_extent |= aligned_with_x;
  }

  std::optional<ProfileEnvelope> envelope;
  if (options.straight_room_transitions) {
    envelope.emplace();
    for (const auto& entry : slices) {
      for (const auto& point : entry.second.vertices) {
        envelope->Extend(point);
      }
    }
    --envelope->minimum_y;
    ++envelope->maximum_y;
    --envelope->minimum_z;
    ++envelope->maximum_z;
  }

  std::vector<station::Block> panels;
  std::vector<Triangle> triangles;
  std::vector<Eigen::AlignedBox<int, 3>> surface_bounds;
  for (std::size_t link_index = 0; link_index < build.links.size(); ++link_index) {
    const auto& link = build.links[link_index];
    const auto from = slices.find(link.from);
    const auto to = slices.find(link.to);
    if (from == slices.end() || to == slices.end() || from == to) {
      return std::unexpected(std::format("invalid profile link '{}' to '{}'", link.from, link.to));
    }
    const auto& a = from->second.vertices;
    const auto& b = to->second.vertices;
    const bool edited_section = section_at_node.contains(link.from) || section_at_node.contains(link.to);
    for (std::size_t other_index = 0; !options.prototype && other_index < link_index; ++other_index) {
      const auto& other = build.links[other_index];
      if (link.from == other.from || link.from == other.to || link.to == other.from || link.to == other.to) {
        continue;
      }
      if (CrossesAtInterior(from->second.center, to->second.center, slices.at(other.from).center,
                            slices.at(other.to).center)) {
        return std::unexpected(std::format("profile links '{}' to '{}' and '{}' to '{}' cross",
                                           link.from, link.to, other.from, other.to));
      }
    }
    std::vector<Triangle> link_faces;
    if (stitch_perimeters) {
      link_faces = StitchSlices(from->second, to->second);
    } else {
      link_faces.reserve(a.size() * 2);
      for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::ranges::contains(options.window_faces, i)) {
          continue;
        }
        const auto next = (i + 1) % a.size();
        const int y = a[i].y();
        const bool vertical_side = a[next].y() == y && b[i].y() == y && b[next].y() == y;
        if (vertical_side && std::ranges::contains(options.covered_side_planes, y)) {
          continue;
        }
        link_faces.push_back({a[i], a[next], b[next]});
        link_faces.push_back({a[i], b[next], b[i]});
      }
    }
    for (auto& face : link_faces) {
      if (stitch_perimeters && face[0].y() == face[1].y() && face[1].y() == face[2].y() &&
          std::ranges::contains(options.covered_side_planes, face[0].y())) {
        continue;
      }
      if (area_twice < 0.0) {
        std::swap(face[1], face[2]);
      }
      const auto bounds = SurfaceBounds(face);
      for (std::size_t previous = 0; !options.prototype && previous < triangles.size(); ++previous) {
        if (bounds.intersects(surface_bounds[previous]) && CrossesSurface(face, triangles[previous])) {
          return std::unexpected(std::format("profile surfaces cross at link '{}' to '{}'", link.from, link.to));
        }
      }
      const auto axis = building::primitives::ThickeningAxisOf(face, options.keep_x_extent);
      if (!axis) {
        if (options.prototype) {
          continue;
        }
        return std::unexpected(std::format("profile link '{}' to '{}' collapses on the grid", link.from, link.to));
      }
      const auto normal = building::primitives::TriangleNormal(face);
      int direction = normal[*axis] > 0 ? 1 : -1;
      int thickness = *building::primitives::MinTriangleThickness(face, options.keep_x_extent);
      if (*axis == 1) {
        const auto [low, high] = std::ranges::minmax_element(face, {}, [](const auto& point) { return point.y(); });
        const int outer = direction > 0 ? high->y() : low->y();
        if (std::ranges::any_of(options.covered_side_planes, [&](int plane) {
              const int distance = direction * (plane - outer);
              return distance >= 0 && distance < thickness;
            })) {
          // Keep the joining panel's thickness inside the room at a retained wall.
          direction = -direction;
        }
      }
      const bool end_transition = link_index == 0 || link_index + 1 == build.links.size();
      if (options.straight_room_transitions && end_transition && *axis == 1) {
        thickness += kEndTransitionOverlapCells;
      }
      const bool sloped = normal.cwiseAbs().sum() > std::abs(normal[*axis]);
      const bool overlap = options.prototype && edited_section && sloped;
      auto block = (envelope || overlap)
                       ? ProfilePanelBlock(face, *axis, direction, thickness, palette, envelope, overlap)
                       : building::primitives::TrianglePanelBlock(face, direction * thickness, palette,
                                                                  options.keep_x_extent);
      if (!block) {
        if (options.prototype) {
          continue;
        }
        return std::unexpected(std::format("profile link '{}' to '{}': {}", link.from, link.to, block.error()));
      }
      block->grid = part.grid.id;
      panels.push_back(*block);
      triangles.push_back(face);
      surface_bounds.push_back(bounds);
    }
  }
  part.blocks.insert(part.blocks.end(), std::make_move_iterator(panels.begin()), std::make_move_iterator(panels.end()));
  if (options.inner_faces) {
    *options.inner_faces = std::move(triangles);
  }
  return {};
}

std::optional<Eigen::Vector3d> RouteCenter(const Route& route) {
  if (route.nodes.size() < kMinClosedRouteNodes) {
    return std::nullopt;
  }
  Eigen::Vector3d center = Eigen::Vector3d::Zero();
  for (const auto& node : route.nodes) {
    center += PoseOf(node).position;
  }
  center /= static_cast<double>(route.nodes.size());
  const auto first = PoseOf(route.nodes.front());
  const double radius = (first.position - center).norm();
  if (!center.allFinite() || !std::isfinite(radius) || radius <= kPoseTolerance) {
    return std::nullopt;
  }
  const double step = 2 * std::numbers::pi / route.nodes.size();
  const Eigen::Vector3d axis = first.orientation.col(2);
  const Eigen::Vector3d radial = first.orientation.col(0);
  for (std::size_t i = 0; i < route.nodes.size(); ++i) {
    const auto pose = PoseOf(route.nodes[i]);
    const Eigen::Vector3d expected = Eigen::AngleAxisd(i * step, axis) * radial;
    const auto& next = route.nodes[(i + 1) % route.nodes.size()].id;
    const bool linked = std::ranges::any_of(route.links, [&](const RouteLink& link) {
      return link.from == route.nodes[i].id && link.to == next;
    });
    if (!linked || !MatchesRoutePose(pose, center, expected, axis, radius)) {
      return std::nullopt;
    }
  }
  return center;
}

std::expected<void, std::string> AppendRouteShell(
    const Route& route, std::span<const RouteClip> clips, const building::primitives::Palette& palette,
    building::primitives::SceneBlueprint& scene, station::GridId grid) {
  const auto center_value = RouteCenter(route);
  if (!center_value) {
    return std::unexpected("the shell needs a uniformly sampled closed planar route");
  }
  const Eigen::Vector3d center = *center_value;
  const auto first = PoseOf(route.nodes.front());
  const Eigen::Vector3d axis = first.orientation.col(2);
  const Eigen::Vector3d start = first.orientation.col(0);
  const double radius = (first.position - center).norm();
  const std::size_t samples = route.nodes.size();
  if (!HasValidRouteProfile(route, samples)) {
    return std::unexpected("invalid route profile");
  }
  Eigen::Index axial_index;
  axis.cwiseAbs().maxCoeff(&axial_index);
  const int axial = static_cast<int>(axial_index);
  if ((axis.cwiseAbs() - Eigen::Vector3d::Unit(axial)).norm() > kTolerance) {
    return std::unexpected("the route axis must follow a grid axis");
  }
  const int u = (axial + 1) % 3;
  const int v = (axial + 2) % 3;
  const double cell = station::kCellSize;
  const double inner = radius - route.profile_height / 2;
  const double outer = radius + route.profile_height / 2;
  const double width_cells = route.profile_width / cell;
  const double furthest_cell = center.cwiseAbs().maxCoeff() / cell + outer / cell + width_cells;
  if (!FitsShellGrid(inner / cell, width_cells, palette.max_size_cells, furthest_cell)) {
    return std::unexpected("unsupported circular profile");
  }
  const double axial_center = center[axial] / cell;
  const double lower = axial_center - width_cells / 2;
  const double upper = axial_center + width_cells / 2;
  if (std::abs(lower - std::nearbyint(lower)) > kTolerance ||
      std::abs(upper - std::nearbyint(upper)) > kTolerance) {
    return std::unexpected("the route sides must lie on grid planes");
  }
  const int low = static_cast<int>(std::nearbyint(lower));
  const int high = static_cast<int>(std::nearbyint(upper));
  for (const auto& clip : clips) {
    if ((clip.size.array() <= 0).any() ||
        (clip.origin.cast<int64_t>() + clip.size.cast<int64_t>()).maxCoeff() > std::numeric_limits<int>::max()) {
      return std::unexpected("invalid route side clip");
    }
  }

  const double step = 2 * std::numbers::pi / samples;
  auto point = [&](double radius, const Eigen::Vector3d& radial) -> Point {
    const Eigen::Vector3d p = (center + radius * radial) / cell;
    return {static_cast<int>(std::nearbyint(p[u])), static_cast<int>(std::nearbyint(p[v]))};
  };
  std::array<std::vector<Point>, 4> rims;
  const std::array<double, 4> radii {inner, outer, inner - kShellCells * cell, outer + kShellCells * cell};
  for (std::size_t i = 0; i < samples; ++i) {
    const Eigen::Vector3d radial = Eigen::AngleAxisd(step / 2, axis) * PoseOf(route.nodes[i]).orientation.col(0);
    for (size_t r = 0; r < radii.size(); ++r) {
      rims[r].push_back(point(radii[r], radial));
    }
  }
  auto lift = [&](const Point& p) -> Eigen::Vector3i {
    Eigen::Vector3i result;
    result[axial] = low + kPlateCells;
    result[u] = p.x();
    result[v] = p.y();
    return result;
  };
  building::primitives::BlueprintGridPart part;
  const PrismFrame frame {.x_axis = u, .y_axis = axial, .z_axis = v};
  const auto stick = static_cast<station::WallAxis>(axial);
  for (std::size_t i = 0; i < samples; ++i) {
    const std::size_t next = (i + 1) % samples;
    const RoutePose facet = PoseOf(route.nodes[next]);
    for (int r = 0; r < 2; ++r) {
      const int direction = r == 0 ? -1 : 1;
      const Point first = rims[r][i];
      const Point second = rims[r][next];
      auto na = lift(first);
      auto nb = lift(second);
      if (na == nb) {
        return std::unexpected("route facets collapse on the grid");
      }
      const auto axes = building::primitives::PlanAxesOf(stick, nb - na);
      const Eigen::Vector3d outward = direction * facet.orientation.col(0);
      const int thickness = outward[axes.minor] >= 0 ? kShellCells : -kShellCells;
      const int length = high - low - 2 * kPlateCells;
      part.walls.push_back({.node_a = na, .node_b = nb, .stick_a = {.axis = stick, .length = length},
                                   .stick_b = {.axis = stick, .length = length}, .thickness = thickness});
      part.openings.emplace_back();
    }

    const Polygon outline {rims[2][i], rims[3][i], rims[3][next], rims[2][next]};
    std::vector<Polygon> pieces {outline};
    for (const auto& clip : clips) {
      std::vector<Polygon> next;
      for (auto& piece : pieces) {
        auto cut = Subtract(std::move(piece), clip);
        next.insert(next.end(), std::make_move_iterator(cut.begin()), std::make_move_iterator(cut.end()));
      }
      pieces = std::move(next);
    }
    for (const auto& piece : pieces) {
      if (auto status = AddPlate(part, piece, frame, low, palette); !status) {
        return std::unexpected(status.error());
      }
    }
    if (auto status = AddPlate(part, outline, frame, high - kPlateCells, palette); !status) {
      return std::unexpected(status.error());
    }

    const RoutePose pose = PoseOf(route.nodes[i]);
    building::primitives::BlueprintGravityZone zone;
    zone.zone.id = static_cast<uint32_t>(i);
    zone.zone.origin = center - axis * route.profile_width / 2;
    zone.zone.angles = Angles(pose.orientation);
    if (!route.nodes[i].gravity) {
      return std::unexpected("route shell nodes need gravity");
    }
    zone.zone.gravity = Eigen::Map<const Eigen::Vector3d>(route.nodes[i].gravity->data());
    zone.zone.height = route.profile_width;
    zone.zone.transition_width = radius * std::sin(step);
    for (const auto [radius, offset] : std::array<std::pair<double, double>, 4>{{
             {inner - kShellCells * cell, -step}, {outer + kShellCells * cell, -step},
             {outer + kShellCells * cell, step}, {inner - kShellCells * cell, step}}}) {
      zone.footprint.emplace_back(radius * std::cos(offset), radius * std::sin(offset));
    }
    scene.gravity.push_back(std::move(zone));
  }
  const auto finish = [&]() -> std::expected<void, std::string> {
    part.grid.id = grid;
    for (auto& block : part.blocks) {
      block.grid = grid;
    }
    scene.grids.push_back(std::move(part));
    return {};
  };
  if (route.lamp_count == 0) {
    return finish();
  }
  const auto lamp = palette.Find("Lamp");
  if (!lamp || lamp->get().min_size.z() != 1) {
    return std::unexpected("the route needs a one-cell-thick Lamp");
  }
  const Eigen::Vector3i size = lamp->get().min_size;
  const std::array<station::Orientation, 3> orientations {
      station::Orientation::kFacePosYUpPosX, station::Orientation::kFacePosZUpPosY,
      station::Orientation::kFacePosXUpPosZ};
  for (int i = 0; i < route.lamp_count; ++i) {
    const Point position = point(radius, Eigen::AngleAxisd(i * 2 * std::numbers::pi / route.lamp_count, axis) * start);
    Eigen::Vector3i cell_position;
    cell_position[axial] = high - 2 * kPlateCells;
    cell_position[u] = position.x() - size.x() / 2;
    cell_position[v] = position.y() - size.y() / 2;
    part.blocks.push_back({.spec = {.type_id = lamp->get().id, .size = size,
                                          .orientation = orientations[axial]}, .cell = cell_position});
  }
  return finish();
}

}  // namespace z13::editor::graph
