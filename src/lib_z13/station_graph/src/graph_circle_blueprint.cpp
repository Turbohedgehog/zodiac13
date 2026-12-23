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

#include "station_graph/graph_circle_blueprint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numbers>
#include <utility>

#include <Eigen/Geometry>
#include <primitives/panel_prism.h>
#include <primitives/palette.h>
#include <primitives/wall_panel.h>
#include <z13/components/station/grid.h>

namespace z13::editor::graph {
namespace {

using building::primitives::PrismCorner;
using building::primitives::PrismFrame;
using Point = Eigen::Vector2i;
using Polygon = std::vector<Point>;

constexpr double kTolerance = 1e-6;
constexpr int kShellCells = 2;
constexpr int kPlateCells = 1;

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

std::vector<Polygon> Subtract(Polygon polygon, const CircleClip& clip) {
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
    CircleBlueprint& result, const Polygon& polygon, const PrismFrame& frame, int axial,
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
    result.part.blocks.push_back(*block);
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

Eigen::Vector3d Vector(const std::array<double, 3>& v) {
  return {v[0], v[1], v[2]};
}

Eigen::Vector3d Radial(const Eigen::Vector3d& start, const Eigen::Vector3d& axis, double angle) {
  return std::cos(angle) * start + std::sin(angle) * axis.cross(start);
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

std::expected<CircleBlueprint, std::string> BuildCircleBlueprint(
    const CircularTrajectory& circle, std::span<const CircleClip> clips,
    const building::primitives::Palette& palette) {
  const Eigen::Vector3d center = Vector(circle.center);
  const Eigen::Vector3d axis = Vector(circle.axis);
  const Eigen::Vector3d start = Vector(circle.radial_start);
  if (!center.allFinite() || !axis.allFinite() || !start.allFinite() ||
      std::abs(axis.norm() - 1) > kTolerance || std::abs(start.norm() - 1) > kTolerance ||
      std::abs(axis.dot(start)) > kTolerance || !std::isfinite(circle.radius) ||
      !std::isfinite(circle.profile_width) || !std::isfinite(circle.profile_height) ||
      !std::isfinite(circle.gravity) || circle.gravity < 0 ||
      circle.samples < kMinCircleSamples || circle.samples > kMaxCircleSamples ||
      circle.lamp_count < 0 || circle.lamp_count > circle.samples) {
    return std::unexpected("invalid circular trajectory");
  }
  Eigen::Index axial_index;
  axis.cwiseAbs().maxCoeff(&axial_index);
  const int axial = static_cast<int>(axial_index);
  if ((axis.cwiseAbs() - Eigen::Vector3d::Unit(axial)).norm() > kTolerance) {
    return std::unexpected("the circle axis must follow a grid axis");
  }
  const int u = (axial + 1) % 3;
  const int v = (axial + 2) % 3;
  const double cell = station::kCellSize;
  const double inner = circle.radius - circle.profile_height / 2;
  const double outer = circle.radius + circle.profile_height / 2;
  const double width_cells = circle.profile_width / cell;
  if (inner <= kShellCells * cell || circle.profile_height <= 0 ||
      width_cells < 2 * kPlateCells + 1 || width_cells > palette.max_size_cells ||
      center.cwiseAbs().maxCoeff() / cell + outer / cell + width_cells >
          std::numeric_limits<int>::max() / 2) {
    return std::unexpected("unsupported circular profile");
  }
  const double axial_center = center[axial] / cell;
  const double lower = axial_center - width_cells / 2;
  const double upper = axial_center + width_cells / 2;
  if (std::abs(lower - std::nearbyint(lower)) > kTolerance ||
      std::abs(upper - std::nearbyint(upper)) > kTolerance) {
    return std::unexpected("the circle sides must lie on grid planes");
  }
  const int low = static_cast<int>(std::nearbyint(lower));
  const int high = static_cast<int>(std::nearbyint(upper));
  for (const auto& clip : clips) {
    if ((clip.size.array() <= 0).any() ||
        (clip.origin.cast<int64_t>() + clip.size.cast<int64_t>()).maxCoeff() > std::numeric_limits<int>::max()) {
      return std::unexpected("invalid circle side clip");
    }
  }

  const double step = 2 * std::numbers::pi / circle.samples;
  auto point = [&](double radius, double angle) -> Point {
    const Eigen::Vector3d p = (center + radius * Radial(start, axis, angle)) / cell;
    return {static_cast<int>(std::nearbyint(p[u])), static_cast<int>(std::nearbyint(p[v]))};
  };
  std::array<std::vector<Point>, 4> rims;
  const std::array<double, 4> radii {inner, outer, inner - kShellCells * cell, outer + kShellCells * cell};
  for (size_t r = 0; r < radii.size(); ++r) {
    for (int i = 0; i < circle.samples; ++i) {
      rims[r].push_back(point(radii[r], (i + 0.5) * step));
    }
  }
  auto lift = [&](const Point& p) -> Eigen::Vector3i {
    Eigen::Vector3i result;
    result[axial] = low + kPlateCells;
    result[u] = p.x();
    result[v] = p.y();
    return result;
  };
  CircleBlueprint result;
  const PrismFrame frame {.x_axis = u, .y_axis = axial, .z_axis = v};
  const auto stick = static_cast<station::WallAxis>(axial);
  for (int i = 0; i < circle.samples; ++i) {
    const double a = (i + 0.5) * step;
    const double b = (i + 1.5) * step;
    const int next = (i + 1) % circle.samples;
    for (int r = 0; r < 2; ++r) {
      const int direction = r == 0 ? -1 : 1;
      const Point first = rims[r][i];
      const Point second = rims[r][next];
      auto na = lift(first);
      auto nb = lift(second);
      if (na == nb) {
        return std::unexpected("circle facets collapse on the grid");
      }
      const auto axes = building::primitives::PlanAxesOf(stick, nb - na);
      const Eigen::Vector3d outward = direction * Radial(start, axis, (a + b) / 2);
      const int thickness = outward[axes.minor] >= 0 ? kShellCells : -kShellCells;
      const int length = high - low - 2 * kPlateCells;
      result.part.walls.push_back({.node_a = na, .node_b = nb, .stick_a = {.axis = stick, .length = length},
                                   .stick_b = {.axis = stick, .length = length}, .thickness = thickness});
      result.part.openings.emplace_back();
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
      if (auto status = AddPlate(result, piece, frame, low, palette); !status) {
        return std::unexpected(status.error());
      }
    }
    if (auto status = AddPlate(result, outline, frame, high - kPlateCells, palette); !status) {
      return std::unexpected(status.error());
    }

    const double angle = i * step;
    const Eigen::Vector3d radial = Radial(start, axis, angle);
    Eigen::Matrix3d rotation;
    rotation.col(0) = radial;
    rotation.col(1) = axis.cross(radial);
    rotation.col(2) = axis;
    building::primitives::BlueprintGravityZone zone;
    zone.zone.id = static_cast<uint32_t>(i);
    zone.zone.origin = center - axis * circle.profile_width / 2;
    zone.zone.angles = Angles(rotation);
    zone.zone.gravity = circle.gravity * radial;
    zone.zone.height = circle.profile_width;
    zone.zone.transition_width = circle.radius * std::sin(step);
    for (const auto [radius, offset] : std::array<std::pair<double, double>, 4>{{
             {inner - kShellCells * cell, -step}, {outer + kShellCells * cell, -step},
             {outer + kShellCells * cell, step}, {inner - kShellCells * cell, step}}}) {
      zone.footprint.emplace_back(radius * std::cos(offset), radius * std::sin(offset));
    }
    result.gravity.push_back(std::move(zone));
  }
  if (circle.lamp_count == 0) {
    return result;
  }
  const auto lamp = palette.Find("Lamp");
  if (!lamp || lamp->get().min_size.z() != 1) {
    return std::unexpected("the circle needs a one-cell-thick Lamp");
  }
  const Eigen::Vector3i size = lamp->get().min_size;
  const std::array<station::Orientation, 3> orientations {
      station::Orientation::kFacePosYUpPosX, station::Orientation::kFacePosZUpPosY,
      station::Orientation::kFacePosXUpPosZ};
  for (int i = 0; i < circle.lamp_count; ++i) {
    const Point position = point(circle.radius, i * 2 * std::numbers::pi / circle.lamp_count);
    Eigen::Vector3i cell_position;
    cell_position[axial] = high - 2 * kPlateCells;
    cell_position[u] = position.x() - size.x() / 2;
    cell_position[v] = position.y() - size.y() / 2;
    result.part.blocks.push_back({.spec = {.type_id = lamp->get().id, .size = size,
                                          .orientation = orientations[axial]}, .cell = cell_position});
  }
  return result;
}

}  // namespace z13::editor::graph