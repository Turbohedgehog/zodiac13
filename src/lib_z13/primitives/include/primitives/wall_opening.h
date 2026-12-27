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
#include <expected>
#include <span>
#include <string>
#include <vector>

#include <z13/components/station/block.h>
#include <z13/components/station/wall.h>
#include <primitives/palette_fwd.h>
#include <primitives/wall_seam.h>

namespace z13::building::primitives {

// An opening leaves at least this many steps of wall at each end of the wall, and a cell above it.
inline constexpr int kMinSideSteps = 1;
inline constexpr int kMinLintelCells = 1;

// The nominal face before adding panel thickness and end cuts.
struct WallPanelSurface {
  std::array<Eigen::Vector3i, 4> vertices;
  bool glass {};
};

// The whole steps a wall's openings are measured in: its plan offset over their gcd, so every
// step ends on whole cells. Zero where the nodes coincide in the plane.
int WallSteps(const WallGeometry& wall);

// The wall's height at a step, in whole cells: the sticks' lengths interpolated and rounded, so
// neighbouring stretches meet at the same height, and a trapezoid's top is a broken line.
int WallHeightAt(const WallGeometry& wall, int steps, int step);

// The wall's panels around its openings: the wall beside, above and (under a window) below each,
// and a pane of glass in a window; the seams at the ends go to the first and last. An error for
// a bent wall, openings that overlap or leave less than a step of wall at an end or a cell above
// them (at either side of the opening), or a door with a sill.
std::expected<std::vector<z13::station::Block>, std::string> OpeningPanels(
    const WallGeometry& wall, const WallEnds& ends, std::span<const z13::station::WallOpening> openings,
    const Palette& palette, std::vector<WallPanelSurface>* surfaces = nullptr);

}  // namespace z13::building::primitives
