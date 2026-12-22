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

// Draw a screen-width ribbon for each segment. Hardware line widths vary by driver and a
// one-pixel line can disappear between pixels when the camera moves.
void DrawWideSegments(std::span<const z13::station::OverlaySegment> segments, int viewport_height) {
  if (segments.empty()) {
    return;
  }
  const Eigen::Matrix4f view = RaylibToEigenMatrix(rlGetMatrixModelview());
  const Eigen::Matrix4f projection = RaylibToEigenMatrix(rlGetMatrixProjection());
  const float determinant = view.determinant();
  if (!view.allFinite() || !std::isfinite(determinant) || std::abs(determinant) <= z13::math::kEpsilon) {
    return;
  }
  const Eigen::Matrix4f inverse_view = view.inverse();
  if (!inverse_view.allFinite()) {
    return;
  }
  constexpr float kHalfWidthPixels = 1.5f;
  if (viewport_height <= 0 || !std::isfinite(projection(1, 1)) || projection(1, 1) <= z13::math::kEpsilon) {
    return;
  }
  const float projection_scale = viewport_height * projection(1, 1);
  if (!std::isfinite(projection_scale) || projection_scale <= z13::math::kEpsilon) {
    return;
  }
  const float pixel_scale = 2.f * kHalfWidthPixels / projection_scale;
  // Clip slightly beyond the near plane to keep projected vertices in front of it.
  constexpr float kNearPlanePadding = 0.01f;
  const float near_depth = static_cast<float>(rlGetCullDistanceNear()) * (1.f + kNearPlanePadding);
  if (!std::isfinite(near_depth) || near_depth <= z13::math::kEpsilon) {
    return;
  }
  // Short projected segments become a mark before their direction is normalized.
  constexpr float kShortSegmentWidthFraction = 0.7f;
  constexpr float kMinLength = 1e-6f;
  constexpr float cell = z13::station::kCellSize;
  const auto to_view = [&](const Eigen::Vector3f& point) -> Eigen::Vector3f {
    return (view * (point * cell).homogeneous()).head<3>();
  };
  const auto vertex = [&](const Eigen::Vector3f& point) {
    const Eigen::Vector3f world = (inverse_view * point.homogeneous()).head<3>();
    rlVertex3f(world.x(), world.y(), world.z());
  };
  rlBegin(RL_TRIANGLES);
  for (const auto& segment : segments) {
    Eigen::Vector3f a = to_view(segment.a);
    Eigen::Vector3f b = to_view(segment.b);
    if (!a.allFinite() || !b.allFinite()) {
      continue;
    }
    if (-a.z() < near_depth && -b.z() < near_depth) {
      continue;
    }
    if (-a.z() < near_depth) {
      const float depth_delta = b.z() - a.z();
      if (!std::isfinite(depth_delta) || std::abs(depth_delta) <= z13::math::kEpsilon) {
        continue;
      }
      a = a + ((-near_depth - a.z()) / depth_delta) * (b - a);
    }
    if (-b.z() < near_depth) {
      const float depth_delta = a.z() - b.z();
      if (!std::isfinite(depth_delta) || std::abs(depth_delta) <= z13::math::kEpsilon) {
        continue;
      }
      b = b + ((-near_depth - b.z()) / depth_delta) * (a - b);
    }
    if (!a.allFinite() || !b.allFinite() || -a.z() <= z13::math::kEpsilon || -b.z() <= z13::math::kEpsilon) {
      continue;
    }
    const Eigen::Vector2f delta = b.head<2>() / -b.z() - a.head<2>() / -a.z();
    const float length = delta.norm();
    if (!std::isfinite(length)) {
      continue;
    }
    if (length < std::max(kMinLength, pixel_scale * kShortSegmentWidthFraction)) {
      // A segment pointing at the camera or shorter than a pixel still gets a visible mark.
      const Eigen::Vector3f center = (a + b) * 0.5f;
      const float radius = pixel_scale * -center.z();
      const Eigen::Vector3f right = center + Eigen::Vector3f(radius, 0.f, 0.f);
      const Eigen::Vector3f top = center + Eigen::Vector3f(0.f, radius, 0.f);
      const Eigen::Vector3f left = center - Eigen::Vector3f(radius, 0.f, 0.f);
      const Eigen::Vector3f bottom = center - Eigen::Vector3f(0.f, radius, 0.f);
      rlColor4ub(segment.color[0], segment.color[1], segment.color[2], segment.color[3]);
      vertex(right);
      vertex(top);
      vertex(left);
      vertex(right);
      vertex(left);
      vertex(bottom);
      continue;
    }
    const Eigen::Vector2f normal(-delta.y() / length, delta.x() / length);
    const Eigen::Vector3f da(normal.x() * pixel_scale * -a.z(), normal.y() * pixel_scale * -a.z(), 0.f);
    const Eigen::Vector3f db(normal.x() * pixel_scale * -b.z(), normal.y() * pixel_scale * -b.z(), 0.f);
    rlColor4ub(segment.color[0], segment.color[1], segment.color[2], segment.color[3]);
    vertex(a - da);
    vertex(b - db);
    vertex(b + db);
    vertex(a - da);
    vertex(b + db);
    vertex(a + da);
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
    for (const z13::station::OverlaySegment& segment : segments) {
      rlColor4ub(segment.color[0], segment.color[1], segment.color[2], segment.color[3]);
      rlVertex3f(segment.a.x() * kCell, segment.a.y() * kCell, segment.a.z() * kCell);
      rlVertex3f(segment.b.x() * kCell, segment.b.y() * kCell, segment.b.z() * kCell);
    }
  }
  rlEnd();
  if (viewport_height > 0) {
    DrawWideSegments(segments, viewport_height);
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
