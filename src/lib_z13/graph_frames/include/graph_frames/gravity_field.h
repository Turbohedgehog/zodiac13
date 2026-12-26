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

#include <cstddef>
#include <optional>
#include <span>

#include "graph_frames/field_sample.h"
#include "graph_frames/frame.h"

namespace z13::station {
struct GravityZone;
}

namespace z13::graph_frames {

Frame FrameOfZone(const station::GravityZone& zone);

// A zero endpoint has no direction. Nonzero antipodal endpoints need an intermediate node.
bool ValidGravityPair(const Eigen::Vector3d& first, const Eigen::Vector3d& second);

std::optional<Eigen::Vector3d> Up(const FieldSample& sample);

FieldSample Sample(std::span<const Frame> frames, const Eigen::Vector3d& point);

// Returns a frame only when its weight can be proven to reach 1 - epsilon throughout the world-space box. Requires 0 <= epsilon < 0.5.
std::optional<std::size_t> OwnerOf(std::span<const Frame> frames, const Eigen::AlignedBox3d& volume, double epsilon);

}  // namespace z13::graph_frames
