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

#include "ladder_probe_callback.h"

#include "collision_groups.h"

namespace z13::bullet_module {

LadderProbeCallback::LadderProbeCallback() {
  m_collisionFilterMask = kLadderGroup;
}

btScalar LadderProbeCallback::addSingleResult(btManifoldPoint& point, const btCollisionObjectWrapper*, int, int,
                                              const btCollisionObjectWrapper*, int, int) {
  touched_ = touched_ || point.getDistance() <= 0.f;
  return 0.f;
}

}  // namespace z13::bullet_module
