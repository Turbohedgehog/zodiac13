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

#include "game_scenes.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string_view>

#include <primitives/station_assets.h>


namespace z13::raylib::gui {

namespace {

constexpr std::string_view kNewStationLabel = "New station";

}  // namespace

std::vector<GameScene> GameScenes(const AssetSource& assets) {
  std::vector<GameScene> scenes {{.label = std::string(kSpaceshipLabel)}};
  namespace primitives = z13::building::primitives;
  auto names = primitives::BlueprintScenes(assets.ListAssets(primitives::BlueprintsDir()));
  std::erase(names, primitives::kGraphBuiltScene);
  if (assets.ReadAsset(primitives::StationSceneFile(primitives::kGraphBuiltScene))) {
    names.insert(std::ranges::lower_bound(names, primitives::kGraphBuiltScene), std::string(primitives::kGraphBuiltScene));
  }
  std::ranges::transform(names, std::back_inserter(scenes), [](const std::string& name) {
    return GameScene {.label = name, .station = z13::station::StationSceneChoice {.scene = name}};
  });
  const auto first = std::ranges::find(scenes, z13::building::primitives::kDefaultScene, &GameScene::label);
  if (first != scenes.end()) {
    std::rotate(scenes.begin(), first, std::next(first));
  }
  scenes.push_back({.label = std::string(kNewStationLabel), .station = z13::station::StationSceneChoice {}});
  return scenes;
}

void SelectScene(flecs::world world, const GameScene& scene) {
  if (scene.station) {
    world.add<z13::station::StationMode>();
    world.set(*scene.station);
  } else {
    world.remove<z13::station::StationMode>();
    world.remove<z13::station::StationSceneChoice>();
  }
}

}  // namespace z13::raylib::gui
