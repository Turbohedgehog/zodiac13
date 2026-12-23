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

#include "scene_overlay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <Eigen/Dense>

#include <lib_core/utils/math.h>
#include <z13/components/station/overlay_layers.h>
#include <z13/components/station/station_mode.h>
#include <primitives/placement.h>
#include <primitives/chunk_mesh.h>

#include "../tools/math_convert.h"
#include "block_checker.h"

namespace z13::raylib {

namespace {

constexpr ::Color kBrushPreviewTint {255, 255, 255, 128};
constexpr ::Color kValidBuildTint {120, 255, 120, 128};
constexpr ::Color kRefusedBuildTint {255, 90, 90, 128};
// A cut that would be accepted: the box it takes, in orange.
constexpr ::Color kValidCutTint {255, 170, 60, 128};

void DrawBlock(const SingleBlockDrawing& drawing, const z13::station::Block& block, ::Color tint) {
  const std::shared_ptr<::Model> model =
      drawing.meshes.get().Get({.type_id = block.spec.type_id, .size = block.spec.size}, drawing.palette);
  if (model->meshCount == 0) {
    return;
  }
  UseChecker(drawing.lighting, z13::building::primitives::MaterialOf(drawing.palette, block.spec.type_id));
  const Eigen::Isometry3f pose =
      z13::building::primitives::WorldPose(z13::building::primitives::PoseOf(block), z13::station::kCellSize);
  model->transform = EigenToRaylibMatrix(Eigen::Matrix4f(pose.matrix()));
  DrawModel(*model, Vector3Zero(), 1.f, tint);
}

// A box corner's index has one bit per axis (x, y, z), set for the high side of the axis.
constexpr std::array kAxisBits {1, 2, 4};
constexpr int kBoxCorners = 1 << kAxisBits.size();

// Plain floats, not Eigen: a Debug build keeps every Eigen temporary, and a station has thousands of boxes.
struct Corner {
  float x {};
  float y {};
  float z {};
};

// The 12 edges of a box in world coordinates, straight into the line batch: no matrix
// stack, whose state this renderer sets by hand (BeginScene3D).
void AddBoxEdges(const Corner& low, const Corner& high) {
  const auto corner = [&](int index) {
    return Corner {(index & kAxisBits[0]) != 0 ? high.x : low.x, (index & kAxisBits[1]) != 0 ? high.y : low.y,
                   (index & kAxisBits[2]) != 0 ? high.z : low.z};
  };
  // Corners differing in exactly one bit are joined.
  for (int index = 0; index < kBoxCorners; ++index) {
    for (const int bit : kAxisBits) {
      if ((index & bit) == 0) {
        const Corner from = corner(index);
        const Corner to = corner(index | bit);
        rlVertex3f(from.x, from.y, from.z);
        rlVertex3f(to.x, to.y, to.z);
      }
    }
  }
}

Corner TransformPoint(const Matrix& m, Corner p) {
  return {m.m0 * p.x + m.m4 * p.y + m.m8 * p.z + m.m12,
          m.m1 * p.x + m.m5 * p.y + m.m9 * p.z + m.m13,
          m.m2 * p.x + m.m6 * p.y + m.m10 * p.z + m.m14};
}

Corner MixPoint(Corner a, Corner b, float t) {
  return {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z)};
}

bool FinitePoint(Corner p) {
  return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

struct Ribbon {
  std::array<Corner, 6> vertices;
  std::array<unsigned char, 4> color;
};

// Keep ribbon width constant in screen pixels as the endpoints move in depth.
void PrepareWideSegments(std::span<const z13::station::OverlaySegment> segments, int height,
                         std::vector<Ribbon>& ribbons) {
  ribbons.clear();
  const Matrix view = rlGetMatrixModelview();
  const Matrix projection = rlGetMatrixProjection();
  constexpr float kHalfWidthPixels = 1.5f;
  constexpr float kNearPlanePadding = 0.01f;
  constexpr float kShortSegmentWidthFraction = 0.7f;
  constexpr float kMinLength = 1e-6f;
  constexpr float cell = z13::station::kCellSize;
  const float scale = height * projection.m5;
  const float near_depth = static_cast<float>(rlGetCullDistanceNear()) * (1.f + kNearPlanePadding);
  if (height <= 0 || !std::isfinite(scale) || scale <= z13::math::kEpsilon ||
      !std::isfinite(near_depth) || near_depth <= z13::math::kEpsilon) {
    return;
  }

  const Eigen::Matrix4f view_matrix = RaylibToEigenMatrix(view);
  const float determinant = view_matrix.determinant();
  if (!view_matrix.allFinite() || !std::isfinite(determinant) || std::abs(determinant) <= z13::math::kEpsilon) {
    return;
  }
  const Matrix inverse = MatrixInvert(view);
  const float pixel_scale = 2.f * kHalfWidthPixels / scale;
  const bool symmetric_perspective = projection.m11 == -1.f && projection.m15 == 0.f &&
                                     projection.m8 == 0.f && projection.m9 == 0.f &&
                                     std::isfinite(projection.m0) && projection.m0 > z13::math::kEpsilon &&
                                     projection.m5 > z13::math::kEpsilon;
  const float x_limit = symmetric_perspective ? 1.f / projection.m0 + pixel_scale : 0.f;
  const float y_limit = symmetric_perspective ? 1.f / projection.m5 + pixel_scale : 0.f;
  const auto world = [&](Corner p) { return TransformPoint(inverse, p); };
  const auto view_point = [&](const Eigen::Vector3f& p) {
    return TransformPoint(view, {p.x() * cell, p.y() * cell, p.z() * cell});
  };
  ribbons.reserve(segments.size());
  for (const auto& segment : segments) {
    Corner a = view_point(segment.a), b = view_point(segment.b);
    if (!FinitePoint(a) || !FinitePoint(b) || (-a.z < near_depth && -b.z < near_depth)) {
      continue;
    }
    if (-a.z < near_depth) {
      const float dz = b.z - a.z;
      if (!std::isfinite(dz) || std::abs(dz) <= z13::math::kEpsilon) {
        continue;
      }
      a = MixPoint(a, b, (-near_depth - a.z) / dz);
    }
    if (-b.z < near_depth) {
      const float dz = a.z - b.z;
      if (!std::isfinite(dz) || std::abs(dz) <= z13::math::kEpsilon) {
        continue;
      }
      b = MixPoint(b, a, (-near_depth - b.z) / dz);
    }
    if (!FinitePoint(a) || !FinitePoint(b) || -a.z <= z13::math::kEpsilon || -b.z <= z13::math::kEpsilon) {
      continue;
    }
    if (symmetric_perspective) {
      const float x_limit_a = -a.z * x_limit;
      const float x_limit_b = -b.z * x_limit;
      const float y_limit_a = -a.z * y_limit;
      const float y_limit_b = -b.z * y_limit;
      if ((a.x < -x_limit_a && b.x < -x_limit_b) || (a.x > x_limit_a && b.x > x_limit_b) ||
          (a.y < -y_limit_a && b.y < -y_limit_b) || (a.y > y_limit_a && b.y > y_limit_b)) {
        continue;
      }
    }
    const float dx = b.x / -b.z - a.x / -a.z;
    const float dy = b.y / -b.z - a.y / -a.z;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (!std::isfinite(length)) {
      continue;
    }
    Ribbon ribbon {.color = {segment.color[0], segment.color[1], segment.color[2], segment.color[3]}};
    auto& v = ribbon.vertices;
    if (length < std::max(kMinLength, pixel_scale * kShortSegmentWidthFraction)) {
      const Corner center = MixPoint(a, b, 0.5f);
      const float r = pixel_scale * -center.z;
      const Corner right = world({center.x + r, center.y, center.z});
      const Corner top = world({center.x, center.y + r, center.z});
      const Corner left = world({center.x - r, center.y, center.z});
      const Corner bottom = world({center.x, center.y - r, center.z});
      v = {right, top, left, right, left, bottom};
    } else {
      const float nx = -dy / length * pixel_scale, ny = dx / length * pixel_scale;
      const float ar = -a.z, br = -b.z;
      const Corner am = world({a.x - nx * ar, a.y - ny * ar, a.z});
      const Corner ap = world({a.x + nx * ar, a.y + ny * ar, a.z});
      const Corner bm = world({b.x - nx * br, b.y - ny * br, b.z});
      const Corner bp = world({b.x + nx * br, b.y + ny * br, b.z});
      v = {am, bm, bp, am, bp, ap};
    }
    ribbons.push_back(ribbon);
  }
}

void SubmitWideSegments(std::span<const Ribbon> ribbons) {
  rlBegin(RL_TRIANGLES);
  for (const auto& ribbon : ribbons) {
    rlColor4ub(ribbon.color[0], ribbon.color[1], ribbon.color[2], ribbon.color[3]);
    for (const Corner p : ribbon.vertices) {
      rlVertex3f(p.x, p.y, p.z);
    }
  }
  rlEnd();
}

// The debug overlay's boxes as wireframes, when it is on: on the default shader and texture
// (the block shader would light the lines by view angle) and past the depth test, as the
// edges lie on the walls' own faces.
void DrawOverlayLines(std::span<const z13::station::OverlayBox> boxes,
                      std::span<const z13::station::OverlaySegment> segments, int viewport_height = 0) {
  rlDrawRenderBatchActive();
  rlSetShader(rlGetShaderIdDefault(), rlGetShaderLocsDefault());
  rlSetTexture(rlGetTextureIdDefault());
  rlDisableDepthTest();
  rlBegin(RL_LINES);
  constexpr float kCell = z13::station::kCellSize;
  for (const z13::station::OverlayBox& box : boxes) {
    rlColor4ub(box.color[0], box.color[1], box.color[2], box.color[3]);
    const Corner low {static_cast<float>(box.min.x()) * kCell, static_cast<float>(box.min.y()) * kCell,
                      static_cast<float>(box.min.z()) * kCell};
    const Corner high {static_cast<float>(box.min.x() + box.extent.x()) * kCell,
                       static_cast<float>(box.min.y() + box.extent.y()) * kCell,
                       static_cast<float>(box.min.z() + box.extent.z()) * kCell};
    AddBoxEdges(low, high);
  }
  if (viewport_height == 0) {
    for (const auto& segment : segments) {
      rlColor4ub(segment.color[0], segment.color[1], segment.color[2], segment.color[3]);
      rlVertex3f(segment.a.x() * kCell, segment.a.y() * kCell, segment.a.z() * kCell);
      rlVertex3f(segment.b.x() * kCell, segment.b.y() * kCell, segment.b.z() * kCell);
    }
  }
  rlEnd();
  if (viewport_height > 0 && !segments.empty()) {
    static thread_local std::vector<Ribbon> ribbons;
    PrepareWideSegments(segments, viewport_height, ribbons);
    SubmitWideSegments(ribbons);
  }
  rlDrawRenderBatchActive();
  rlEnableDepthTest();
}

}  // namespace

void DrawBrushPreview(
    const flecs::world& world, flecs::entity brush, const Eigen::Matrix4f& transform,
    const SingleBlockDrawing& drawing) {
  if (world.has<z13::station::StationMode>()) {
    if (brush.has<z13::station::BrushPreview>()) {
      const auto& preview = brush.get<z13::station::BrushPreview>();
      const ::Color valid_tint =
          preview.kind == z13::station::BrushPreview::Kind::kBuild ? kValidBuildTint : kValidCutTint;
      const ::Color tint = preview.valid ? valid_tint : kRefusedBuildTint;
      DrawBlock(drawing, preview.block, tint);
      for (const z13::station::Block& part : preview.parts) {
        DrawBlock(drawing, part, tint);
      }
    }
    return;
  }
  const Eigen::Vector3f point = z13::math::ExtractTranslation<float>(transform) / z13::station::kCellSize;
  DrawBlock(drawing, z13::building::primitives::PlaceCentredOn(point, z13::station::CubeSpec()), kBrushPreviewTint);
}

void DrawRoomOverlay(const flecs::world& world) {
  const auto* overlay = world.try_get<z13::station::RoomOverlay>();
  if (overlay == nullptr || overlay->mode == z13::station::RoomOverlayMode::kOff) {
    return;
  }
  DrawOverlayLines(overlay->boxes, overlay->segments);
}

// The layer a module publishes (z13/components/station/overlay_layers.h), if one is shown.
void DrawLayerOverlay(const flecs::world& world, int viewport_height) {
  const auto* layers = world.try_get<z13::station::OverlayLayers>();
  const z13::station::OverlayLayer* layer = layers != nullptr && layers->shown ? layers->Find(*layers->shown) : nullptr;
  if (layer != nullptr) {
    DrawOverlayLines(layer->boxes, layer->segments, viewport_height);
  }
}

// On the default shader and past the depth test, like the room overlay.
void DrawBrushLines(const BrushQuery& brushes) {
  rlDrawRenderBatchActive();
  rlSetShader(rlGetShaderIdDefault(), rlGetShaderLocsDefault());
  rlSetTexture(rlGetTextureIdDefault());
  rlDisableDepthTest();
  rlBegin(RL_LINES);
  brushes.each([](flecs::entity brush, const z13::building::Brush&, const Eigen::Matrix4f&) {
    if (!brush.has<z13::station::BrushPreview>()) {
      return;
    }
    const auto& preview = brush.get<z13::station::BrushPreview>();
    const ::Color tint = preview.valid ? kValidBuildTint : kRefusedBuildTint;
    rlColor4ub(tint.r, tint.g, tint.b, 255);
    for (const z13::station::BrushLine& line : preview.lines) {
      const Eigen::Vector3f from = line.from * z13::station::kCellSize;
      const Eigen::Vector3f to = line.to * z13::station::kCellSize;
      rlVertex3f(from.x(), from.y(), from.z());
      rlVertex3f(to.x(), to.y(), to.z());
    }
  });
  rlEnd();
  rlDrawRenderBatchActive();
  rlEnableDepthTest();
}

}  // namespace z13::raylib
