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

#include <array>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <Eigen/Geometry>

namespace z13::editor::graph {

// Rotation is a quaternion in w, x, y, z order. The local axes describe the cross-section and forward direction.
struct RouteNode {
  std::string id;
  std::array<double, 3> position {};
  std::array<double, 4> rotation {1, 0, 0, 0};
  std::optional<std::array<double, 3>> gravity;

  bool operator==(const RouteNode&) const = default;
};

struct RouteLink {
  std::string from;
  std::string to;

  bool operator==(const RouteLink&) const = default;
};

// A point serialized in the graph or editor command as [x, y].
using ProfileCoordinates = std::array<double, 2>;

struct RouteProfileSection {
  std::vector<RouteLink> links;
  double width {};
  double height {};
  std::vector<ProfileCoordinates> profile;

  bool operator==(const RouteProfileSection&) const = default;
};

struct Route {
  std::string id;
  std::string name;
  std::vector<RouteNode> nodes;
  std::vector<RouteLink> links;
  double profile_width {};
  double profile_height {};
  std::optional<std::vector<ProfileCoordinates>> profile;
  int lamp_count {};
  std::optional<std::vector<RouteProfileSection>> profile_sections;

  bool operator==(const Route&) const = default;
};

struct RouteBranch {
  std::string from;
  std::vector<std::string> destinations;
};

struct RouteSelection {
  Route route;
  std::vector<RouteBranch> branches;
  std::string error;
};

RouteSelection SelectRoute(const Route& source, std::string_view start, std::size_t link_count,
                           std::span<const RouteLink> choices);

struct RoutePose {
  Eigen::Vector3d position = Eigen::Vector3d::Zero();
  Eigen::Matrix3d orientation = Eigen::Matrix3d::Identity();
};

RoutePose PoseOf(const RouteNode& node);

}  // namespace z13::editor::graph
