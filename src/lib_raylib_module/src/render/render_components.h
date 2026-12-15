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

#include <memory>
#include <string>
#include <vector>

#include <raylib.h>

#include "block_checker.h"
#include "light_clusters.h"
#include "lights.h"

namespace z13::raylib {

// Per-entity camera, kept in sync with the entity's Eigen::Matrix4f transform.
struct RaylibCamera {
  ::Camera3D camera{};
};

// GPU resources for the skybox, independently owned; the model's deleter clears
// its own references to them before UnloadModel, so destruction order doesn't matter.
struct SkyboxResources {
  std::shared_ptr<::Shader> shader;
  std::shared_ptr<::Texture2D> cubemap;
  std::shared_ptr<::Model> model;
};

// Skybox singleton. Empty `res` means the skybox failed to load.
struct Skybox {
  using Singleton = void;
  std::shared_ptr<SkyboxResources> res;
};

// GPU resources for a loaded model (see MakeManagedModel, render_resources.h).
// The world TRS is baked into model->transform at load.
struct ModelResources {
  std::shared_ptr<::Model> model;
};

// A drawable model. Empty `res` means the model failed to load. Singleton for
// now (the demo spaceship); becomes per-entity when scene content grows.
struct RenderModel {
  using Singleton = void;
  std::shared_ptr<ModelResources> res;
};

// One octahedron mesh shared by every remote player's avatar. Singleton; empty `res`
// means it failed to load.
struct AvatarModel {
  using Singleton = void;
  std::shared_ptr<ModelResources> res;
};

// GPU resources for scene lighting. Singleton (see MakeManagedShader, render_resources.h).
struct LightingResources {
  std::shared_ptr<::Shader> shader;
  CheckerUniforms checker;
  LightUniforms lights;
  LightClusters clusters;
  int debug_view {};
  // The #defines of the last debug reload (reload_shaders), for the frame report.
  std::vector<std::string> defines;
};

struct LightingDiagnostics {
  using Singleton = void;
  std::string startup_error;
  std::string last_attempt;
  std::string last_error;
};

struct Lighting {
  using Singleton = void;
  std::shared_ptr<LightingResources> res;
};

}  // namespace z13::raylib
