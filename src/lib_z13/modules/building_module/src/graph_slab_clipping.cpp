// Copyright 2026 Ivan Kulenko / Zodiac13
// Licensed under the Apache License, Version 2.0.
#include "graph_slab_clipping.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include <primitives/occupancy.h>
#include <primitives/placement.h>

namespace z13::building {
namespace {

using primitives::CellShape;

void AppendClipped(std::vector<station::Block>& output, const station::Block& slab,
                   const std::vector<CellShape>& panels) {
  const auto box = primitives::OccupiedCells(slab);
  std::vector<const CellShape*> overlaps;
  for (const auto& panel : panels) {
    if (panel.box.Overlaps(box)) {
      overlaps.push_back(&panel);
    }
  }
  if (overlaps.empty()) {
    output.push_back(slab);
    return;
  }
  const int width = box.extent.x(), depth = box.extent.y();
  std::vector<bool> free(static_cast<size_t>(width) * depth, true);
  const auto index = [width](int x, int y) { return static_cast<size_t>(y) * width + x; };
  for (int y = 0; y < depth; ++y) {
    for (int x = 0; x < width; ++x) {
      const Eigen::Vector3i cell = box.min + Eigen::Vector3i{x, y, 0};
      free[index(x, y)] = std::ranges::none_of(overlaps, [&cell](const CellShape* panel) { return panel->Contains(cell); });
    }
  }
  for (int y = 0; y < depth; ++y) {
    for (int x = 0; x < width; ++x) {
      if (!free[index(x, y)]) {
        continue;
      }
      int run = 1;
      while (x + run < width && free[index(x + run, y)]) {
        ++run;
      }
      int rows = 1;
      for (; y + rows < depth; ++rows) {
        bool full = true;
        for (int dx = 0; dx < run; ++dx) {
          full = full && free[index(x + dx, y + rows)];
        }
        if (!full) {
          break;
        }
      }
      for (int dy = 0; dy < rows; ++dy) {
        for (int dx = 0; dx < run; ++dx) {
          free[index(x + dx, y + dy)] = false;
        }
      }
      auto tile = slab;
      tile.cell = box.min + Eigen::Vector3i{x, y, 0};
      tile.spec.size = {run, rows, 1};
      output.push_back(tile);
    }
  }
}

}  // namespace

void ClipGraphSlabs(primitives::BlueprintGridPart& part, editor::graph::GeneratedSlabRange slabs,
                    std::span<const station::Block> panels,
                    const primitives::Palette& palette) {
  const auto [begin, end] = slabs;
  if (begin >= end || end > part.blocks.size()) {
    return;
  }
  std::vector<CellShape> shapes;
  shapes.reserve(panels.size());
  for (const auto& panel : panels) {
    shapes.push_back(primitives::ShapeOfBlock(panel, palette));
  }
  std::vector<station::Block> blocks;
  blocks.insert(blocks.end(), part.blocks.begin(), part.blocks.begin() + begin);
  for (size_t i = begin; i < end; ++i) {
    AppendClipped(blocks, part.blocks[i], shapes);
  }
  blocks.insert(blocks.end(), part.blocks.begin() + end, part.blocks.end());
  part.blocks = std::move(blocks);
}

}  // namespace z13::building
