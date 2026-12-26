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

#include "physics_system.h"

#include "physics_world.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>

#include <flecs.h>
#include <Eigen/Dense>

#include <bullet/btBulletDynamicsCommon.h>

#include <bullet_module/bullet_components.h>

#include <lib_core/state/world_serializer.h>
#include <lib_core/state/world_state.h>
#include <lib_core/time/simulation_clock.h>
#include <lib_core/utils/flecs_utils.h>
#include <lib_core/utils/math.h>
#include <lib_core/world/components.h>
#include <lib_core/world/lifecycle.h>
#include <lib_profile/profile.h>

#include <primitives_generated.h>

#include <z13/components/station/graph_replacement.h>
#include <z13/components/station/block_change_reader.h>
#include <z13/components/station/block_changes.h>
#include <z13/components/station/building.h>
#include <z13/components/gameplay/gameplay.h>
#include <z13/components/gameplay/gameplay_phases.h>
#include <z13/components/gameplay/kinematic_body.h>
#include <z13/components/gameplay/player.h>
#include <z13/components/gameplay/player_parts.h>
#include <z13/components/utility/gravity.h>
#include <z13/components/input/input_phases.h>
#include <z13/components/station/block.h>
#include <z13/components/station/door.h>
#include <z13/components/station/grid_pose.h>
#include <z13/components/station/station_mode.h>
#include <primitives/geometry.h>
#include <primitives/palette.h>
#include <primitives/placement.h>
#include <z13_settings/building_tuning.h>
#include <z13_settings/physics_tuning.h>

namespace z13::bullet_module {

// Where the player stood when the frame began; the collision sweep starts there. Derived
// every frame, so a rollback or teleport between frames is never swept.
struct SweepOrigin {
  Eigen::Vector3f position = Eigen::Vector3f::Zero();
};

namespace {

// Straight down or up, without sliding along what is hit.
constexpr uint32_t kFloorProbeSweeps = 1;
// A probe ending this close to its full length found no floor.
constexpr float kFloorProbeSkin = 1e-4f;
// Meters a rising head is pushed back along the gravity to count as hitting a ceiling.
constexpr float kCeilingPush = 1e-3f;

void RegisterComponents(flecs::world world) {
  z13::flecs_tools::RegisterComponents<PhysicsWorld, RigidBody, SweepOrigin, z13::PhysicsTuning, z13::BuildingTuning,
                                        z13::kinematic::KinematicBody>(world);
  world.component<z13::kinematic::KinematicBody>().add<z13::station::BlocksGraphReplacement>();
}

using BlockQuery = flecs::query<const z13::station::Block>;
using z13::building::primitives::BlockPalette;
using z13::building::primitives::OptionalPalette;

using GridQuery = flecs::query<const z13::station::Grid>;

// The block in its grid's pose among the world's.
btTransform BlockTransform(const z13::station::Block& block, const z13::station::GridPoses& poses) {
  const Eigen::Isometry3f pose =
      z13::station::PoseOfGrid(poses, block.grid) *
      z13::building::primitives::WorldPose(z13::building::primitives::PoseOf(block), z13::station::kCellSize);
  const Eigen::Matrix3f& r = pose.linear();
  btTransform transform;
  transform.setBasis(btMatrix3x3(r(0, 0), r(0, 1), r(0, 2), r(1, 0), r(1, 1), r(1, 2), r(2, 0), r(2, 1), r(2, 2)));
  transform.setOrigin(btVector3(pose.translation().x(), pose.translation().y(), pose.translation().z()));
  return transform;
}

std::vector<z13::building::primitives::ConvexSolid> ShapeSolids(const BlockShapeKey& shape, OptionalPalette palette) {
  std::vector<z13::building::primitives::ConvexSolid> solids = z13::building::primitives::BlockSolids(palette, shape);
  if (!shape.door_leaf) {
    std::erase_if(solids, [](const z13::building::primitives::ConvexSolid& solid) {
      return solid.role == z13::building::primitives::PartRole::kDoorLeaf;
    });
  }
  return z13::building::primitives::Scaled(std::move(solids), z13::station::kCellSize);
}

void SyncBlockBody(flecs::entity e, const z13::station::Block& block, PhysicsWorld& physics_world,
                   OptionalPalette palette, const z13::station::GridPoses& poses) {
  BlockShapeKey shape = z13::building::primitives::ShapeKeyOf(block.spec);
  // A door without a state yet, or in a world without doors, lets players through.
  const auto* door = e.try_get<z13::station::DoorState>();
  shape.door_leaf = door != nullptr && door->leaf_blocks;
  const auto primitive = palette ? palette->get().Find(block.spec.type_id) : std::nullopt;
  const bool climbable = primitive && primitive->get().Has(z13::building::primitives::PrimitiveFlags::Climbable);
  physics_world.SyncBody(e.id(), shape, BlockTransform(block, poses), [&shape, palette]() {
    return ShapeSolids(shape, palette);
  }, climbable);
  if (!e.has<RigidBody>()) {
    e.add<RigidBody>();
  }
}

void ReleaseOrphanBodies(const flecs::world& world, PhysicsWorld& physics_world) {
  physics_world.RemoveBodiesIf([&world](flecs::entity_t id) {
    if (!world.is_alive(id)) {
      return true;
    }

    const flecs::entity e = world.entity(id);
    if (e.has<z13::station::Block>() || e.has<z13::kinematic::KinematicBody>()) {
      return false;
    }
    e.remove<RigidBody>();
    return true;
  });
}

// The body in the pose its path gives at `tick`.
btTransform KinematicTransform(const z13::kinematic::KinematicBody& body, uint64_t tick) {
  Eigen::Isometry3f pose = z13::building::primitives::WorldPose(
      z13::building::primitives::PoseOf({.spec = body.spec}), z13::station::kCellSize);
  pose.translation() += z13::kinematic::PositionAt(body, tick);
  return ToBtTransform(pose.matrix());
}

// Bodies of the kinematic entities still alive, to drop the ones that went; only those few are walked each tick.
using KinematicIds = std::unordered_set<flecs::entity_t>;

void SyncKinematicBodies(const flecs::world& world, const flecs::query<const z13::kinematic::KinematicBody>& bodies,
                         PhysicsWorld& physics_world, OptionalPalette palette, uint64_t tick, KinematicIds& known) {
  KinematicIds present;
  bodies.each([&](flecs::entity e, const z13::kinematic::KinematicBody& body) {
    present.insert(e.id());
    const BlockShapeKey shape = z13::building::primitives::ShapeKeyOf(body.spec);
    physics_world.SyncBody(e.id(), shape, KinematicTransform(body, tick),
                           [&shape, palette]() { return ShapeSolids(shape, palette); });
    if (!e.has<RigidBody>()) {
      e.add<RigidBody>();
    }
  });
  for (const flecs::entity_t id : known) {
    if (!present.contains(id)) {
      physics_world.RemoveBody(id);
      if (world.is_alive(id)) {
        world.entity(id).remove<RigidBody>();
      }
    }
  }
  known = std::move(present);
}

void SyncBlockTables(const flecs::world& world, const BlockQuery& blocks, PhysicsWorld& physics_world,
                     OptionalPalette palette, const z13::station::GridPoses& poses) {
  Z13_PROFILE_ZONE("SyncBlockTables");
  ReleaseOrphanBodies(world, physics_world);
  blocks.run([&physics_world, palette, &poses](flecs::iter& it) {
    while (it.next()) {
      const auto blocks_field = it.field<const z13::station::Block>(0);
      for (const size_t i : it) {
        SyncBlockBody(it.entity(i), blocks_field[i], physics_world, palette, poses);
      }
    }
  });
}

void ApplyBlockChange(const flecs::world& world, const z13::station::BlockChange& change, PhysicsWorld& physics_world,
                      OptionalPalette palette, const z13::station::GridPoses& poses) {
  if (change.kind == z13::station::BlockChangeKind::kRemoved) {
    physics_world.RemoveBody(change.entity);
  } else if (world.is_alive(change.entity)) {
    SyncBlockBody(world.entity(change.entity), change.block, physics_world, palette, poses);
  }
}

// A fresh PhysicsWorld has no bodies, so its count makes the reader resync; kinematic bodies (a lift's cabin) are
// not blocks and would make it resync every tick.
void SyncBlockBodies(const flecs::world& world, PhysicsWorld& physics_world, z13::station::BlockChangeReader& reader,
                     uint64_t restores, uint64_t tick, OptionalPalette palette, const GridQuery& grids,
                     size_t kinematic_bodies) {
  const z13::station::BlockChangeBatch batch =
      reader.Read(restores, tick, physics_world.BodyCount() - std::min(kinematic_bodies, physics_world.BodyCount()));
  // A grid's pose is set once, before its blocks: a body is not moved if the pose changes later.
  const z13::station::GridPoses poses = z13::station::PosesOf(grids);
  if (batch.resync) {
    SyncBlockTables(world, reader.Blocks(), physics_world, palette, poses);
    return;
  }
  for (const z13::station::BlockChange& change : batch.changes) {
    ApplyBlockChange(world, change, physics_world, palette, poses);
  }
}

btVector3 ToBtVector(const Eigen::Vector3f& vector) {
  return {vector.x(), vector.y(), vector.z()};
}

void RecordSweepOrigin(flecs::entity e, const z13::gameplay::PlayerCollider&, const Eigen::Matrix4f& transform) {
  e.set(SweepOrigin {.position = z13::math::ExtractTranslation<float>(transform)});
}

// Under gravity the collider is the head, kept eye_height above the floor below it.
struct Footing {
  btVector3 down;
  float radius {};
  float legs {};
  float step_height {};
};

struct HeadPath {
  btVector3 origin;
  btVector3 intended;
  btVector3 resolved;
};

// Lands a falling player and steps a walking one up or down within step_height; nullopt
// when a walking player meets a higher floor, an obstacle.
std::optional<btVector3> StandOnFloor(
    const btVector3& head, const Footing& footing, PhysicsWorld& physics_world, z13::gameplay::PlayerMotion& motion) {
  if (motion.fall_speed < 0.f) {
    motion.grounded = false;
    return head;
  }
  const float reach = motion.grounded ? footing.legs + footing.step_height : footing.legs;
  const btVector3 floor_contact =
      physics_world.SweepSphere(head, head + (footing.down * reach), footing.radius, kFloorProbeSweeps);
  const float floor_distance = (floor_contact - head).dot(footing.down);
  if (floor_distance >= reach - kFloorProbeSkin) {
    motion.grounded = false;
    return head;
  }
  if (motion.grounded && footing.legs - floor_distance > footing.step_height) {
    return std::nullopt;
  }
  motion = {.grounded = true};
  const btVector3 standing = floor_contact - (footing.down * footing.legs);
  // Swept, so standing up under a low ceiling stops at it.
  return physics_world.SweepSphere(head, standing, footing.radius, kFloorProbeSweeps);
}

btVector3 ApplyGravity(
    const HeadPath& path, const Footing& footing, PhysicsWorld& physics_world, z13::gameplay::PlayerMotion& motion) {
  // A rising climber leaves the floor instead of being pulled back onto it.
  if (motion.climbing && (path.resolved - path.origin).dot(footing.down) < 0.f) {
    motion.grounded = false;
    return path.resolved;
  }
  // A jump stops at a ceiling.
  if (motion.fall_speed < 0.f && (path.resolved - path.intended).dot(footing.down) > kCeilingPush) {
    motion.fall_speed = 0.f;
  }
  if (const auto stood = StandOnFloor(path.resolved, footing, physics_world, motion)) {
    return *stood;
  }
  // An obstacle too high to step onto stops the walk; the fall along the gravity goes on.
  const btVector3 stopped = path.origin + (footing.down * (path.resolved - path.origin).dot(footing.down));
  if (const auto stood = StandOnFloor(stopped, footing, physics_world, motion)) {
    return *stood;
  }
  motion.grounded = false;
  return stopped;
}

// `blocked` is the move the collision took back; the speed along the wall stays, the part into it goes.
void CancelDriftIntoSurface(const Eigen::Vector3f& blocked, z13::gameplay::PlayerMotion& motion) {
  if (blocked.squaredNorm() < z13::math::kEpsilon * z13::math::kEpsilon) {
    return;
  }
  const Eigen::Vector3f into_surface = blocked.normalized();
  const float speed_into = motion.drift.dot(into_surface);
  if (speed_into > 0.f) {
    motion.drift -= into_surface * speed_into;
  }
}

// Mutate-then-e.set() idiom (like BuildingSystem::UpdateBrush), so OnSet
// observers see the correction. Compared exactly: a sweep can stop a step short by
// less than any epsilon. The push-out still runs after the sweep, for blocks placed
// onto the player.
void ResolvePlayerCollision(
    flecs::entity e, const z13::gameplay::PlayerCollider& collider, const SweepOrigin& origin,
    Eigen::Matrix4f& transform, z13::gameplay::PlayerMotion* motion, const z13::gravity::Gravity* gravity,
    PhysicsWorld& physics_world, const z13::PhysicsTuning& tuning) {
  const Eigen::Vector3f position = z13::math::ExtractTranslation<float>(transform);
  const btVector3 swept = physics_world.SweepSphere(
      ToBtVector(origin.position), ToBtVector(position), collider.radius, tuning.max_sweep_iterations);
  btVector3 resolved = physics_world.ResolveSpherePosition(swept, collider.radius);
  if (motion != nullptr && gravity != nullptr && gravity->Pulls()) {
    const Footing footing {
        .down = ToBtVector(gravity->acceleration.normalized()),
        .radius = collider.radius,
        .legs = tuning.eye_height - collider.radius,
        .step_height = tuning.step_height,
    };
    const HeadPath path {.origin = ToBtVector(origin.position), .intended = ToBtVector(position), .resolved = resolved};
    resolved = ApplyGravity(path, footing, physics_world, *motion);
    motion->near_ladder = physics_world.TouchesLadder(resolved, collider.radius + tuning.climb_reach);
  }
  const Eigen::Vector3f resolved_position(resolved.x(), resolved.y(), resolved.z());
  if (resolved_position == position) {
    return;
  }
  if (motion != nullptr && (gravity == nullptr || !gravity->Pulls())) {
    CancelDriftIntoSurface(position - resolved_position, *motion);
  }

  z13::math::SetTranslation(resolved_position, transform);
  e.set(transform);
}

// A grounded player stands on a kinematic body's top: it moves with the body by what the body moved this tick.
void CarryByKinematicFloor(
    flecs::entity e, const z13::gameplay::PlayerCollider&, Eigen::Matrix4f& transform,
    const z13::gameplay::PlayerMotion& motion, const z13::gravity::Gravity& gravity, PhysicsWorld& physics_world,
    const z13::PhysicsTuning& tuning, const z13::flecs_tools::SimulationClock& clock) {
  if (!motion.grounded || !gravity.Pulls() || clock.tick == 0) {
    return;
  }
  const Eigen::Vector3f head = z13::math::ExtractTranslation<float>(transform);
  const Eigen::Vector3f down = gravity.acceleration.normalized();
  const Eigen::Vector3f reach = head + (down * (tuning.eye_height + tuning.step_height));
  const auto floor = physics_world.RaycastEntity(ToBtVector(head), ToBtVector(reach));
  if (!floor || !e.world().is_alive(*floor)) {
    return;
  }
  const auto* body = e.world().entity(*floor).try_get<z13::kinematic::KinematicBody>();
  if (body == nullptr) {
    return;
  }
  const Eigen::Vector3f moved =
      z13::kinematic::PositionAt(*body, clock.tick) - z13::kinematic::PositionAt(*body, clock.tick - 1);
  if (moved.isZero()) {
    return;
  }
  z13::math::SetTranslation(Eigen::Vector3f(head + moved), transform);
  e.set(transform);
}

void ProcessDestroyBlockRequest(
    flecs::entity player, z13::building::RequestDestroyBlock, const z13::gameplay::Player& owner,
    const Eigen::Matrix4f& transform, PhysicsWorld& physics_world, const z13::BuildingTuning& tuning,
    z13::gameplay::EditActor& actor) {
  // Station mode destroys through building_module's cell index instead.
  if (player.world().has<z13::station::StationMode>()) {
    return;
  }
  player.remove<z13::building::RequestDestroyBlock>();
  const z13::gameplay::ActorScope scope(actor, owner.id);

  const Eigen::Vector3f origin = z13::math::ExtractTranslation<float>(transform);
  const Eigen::Vector3f forward = transform.block<3, 3>(0, 0).col(0);
  const Eigen::Vector3f target = origin + forward * tuning.destroy_reach_distance;

  const auto hit = physics_world.RaycastEntity(
      btVector3(origin.x(), origin.y(), origin.z()), btVector3(target.x(), target.y(), target.z()));
  if (hit) {
    physics_world.RemoveBody(*hit);
    const flecs::entity block = player.world().entity(*hit);
    z13::station::DestroyBlock(block, block.get<z13::station::Block>());
  }
}

// PhysicsWorld exists exactly while a gameplay scene does. It's set here, not next to
// `.add(flecs::Singleton)`: doing both in one event aborts with flecs_assert_relation_unused.
void ReconcilePhysicsWorld(flecs::world world) {
  const bool scene_exists = world.has<z13::gameplay::Gameplay>();
  const bool has_physics_world = world.has<PhysicsWorld>();
  if (scene_exists && !has_physics_world) {
    world.set<PhysicsWorld>(PhysicsWorld());
  } else if (!scene_exists && has_physics_world) {
    world.remove<PhysicsWorld>();
  }
}

void RegisterSystems(flecs::world world) {
  world.system("PhysicsSystem::ReconcilePhysicsWorld")
      .kind<z13::gameplay::PreUpdatePhase>()
      .immediate()
      .run([](flecs::iter& it) { ReconcilePhysicsWorld(it.world()); });

  const auto reader = std::make_shared<z13::station::BlockChangeReader>(world);
  const GridQuery grids = world.query<const z13::station::Grid>();
  const auto kinematic_ids = std::make_shared<KinematicIds>();

  // PostUpdate runs after the building phase, so a block placed this frame gets its
  // body this frame; systems in one phase run in registration order.
  world.system<PhysicsWorld, const z13::flecs_tools::WorldRestores, const z13::flecs_tools::SimulationClock,
               const BlockPalette*>("PhysicsSystem::SyncBlockBodies")
      .kind<z13::gameplay::PostUpdatePhase>()
      .read<z13::station::Block>()
      .read<z13::station::BlockChange>()
      .read<z13::station::Grid>()
      .write<RigidBody>()
      .each([reader, grids, kinematic_ids](flecs::iter& it, size_t, PhysicsWorld& physics_world,
                     const z13::flecs_tools::WorldRestores& restores, const z13::flecs_tools::SimulationClock& clock,
                     const BlockPalette* palette) {
        SyncBlockBodies(it.world(), physics_world, *reader, restores.count, clock.tick,
                        palette != nullptr ? OptionalPalette(palette->palette) : std::nullopt, grids,
                        kinematic_ids->size());
      });

  // A door's leaf blocks while the door is shut enough (DoorState::leaf_blocks); SyncBody leaves a body alone that
  // still matches.
  const auto doors = world.query<const z13::station::DoorState, const z13::station::Block>();
  world.system<PhysicsWorld, const BlockPalette*>("PhysicsSystem::SyncDoorLeaves")
      .kind<z13::gameplay::PostUpdatePhase>()
      .read<z13::station::DoorState>()
      .read<z13::station::Block>()
      .read<z13::station::Grid>()
      .write<RigidBody>()
      .each([doors, grids](flecs::iter& it, size_t, PhysicsWorld& physics_world, const BlockPalette* palette) {
        const OptionalPalette optional_palette =
            palette != nullptr ? OptionalPalette(palette->palette) : std::nullopt;
        const z13::station::GridPoses poses = z13::station::PosesOf(grids);
        doors.each([&](flecs::entity e, const z13::station::DoorState&, const z13::station::Block& block) {
          SyncBlockBody(e, block, physics_world, optional_palette, poses);
        });
      });

  const auto kinematic_bodies = world.query<const z13::kinematic::KinematicBody>();
  world.system<PhysicsWorld, const z13::flecs_tools::SimulationClock, const BlockPalette*>(
           "PhysicsSystem::SyncKinematicBodies")
      .kind<z13::gameplay::PostUpdatePhase>()
      .read<z13::kinematic::KinematicBody>()
      .write<RigidBody>()
      .each([kinematic_bodies, kinematic_ids](flecs::iter& it, size_t, PhysicsWorld& physics_world,
                                              const z13::flecs_tools::SimulationClock& clock,
                                              const BlockPalette* palette) {
        SyncKinematicBodies(it.world(), kinematic_bodies, physics_world,
                            palette != nullptr ? OptionalPalette(palette->palette) : std::nullopt, clock.tick,
                            *kinematic_ids);
      });

  // Before RecordSweepOrigin, so the sweep starts from the carried position.
  world.system<const z13::gameplay::PlayerCollider, Eigen::Matrix4f, const z13::gameplay::PlayerMotion,
               const z13::gravity::Gravity, PhysicsWorld, const z13::PhysicsTuning,
               const z13::flecs_tools::SimulationClock>("PhysicsSystem::CarryByKinematicFloor")
      .kind<z13::input::ClearActionFramePhase>()
      .read<z13::kinematic::KinematicBody>()
      .each(CarryByKinematicFloor);

  // Before movement (ApplyActionFramePhase); nothing earlier in the frame moves the player.
  world.system<const z13::gameplay::PlayerCollider, const Eigen::Matrix4f>("PhysicsSystem::RecordSweepOrigin")
      .kind<z13::input::ClearActionFramePhase>()
      .write<SweepOrigin>()
      .each(RecordSweepOrigin);

  world.system<const z13::gameplay::PlayerCollider, const SweepOrigin, Eigen::Matrix4f, z13::gameplay::PlayerMotion*,
               const z13::gravity::Gravity*, PhysicsWorld, const z13::PhysicsTuning>(
           "PhysicsSystem::ResolvePlayerCollision")
      .kind<z13::gameplay::PostUpdatePhase>()
      .without<z13::gameplay::NoClip>()
      .each(ResolvePlayerCollision);

  // After ResolvePlayerCollision in the same phase, so the raycast sees the final player
  // transform; a later phase would run after rendering. write<> merges the destroy early.
  world.system<z13::building::RequestDestroyBlock, const z13::gameplay::Player, const Eigen::Matrix4f, PhysicsWorld,
               const z13::BuildingTuning, z13::gameplay::EditActor>("PhysicsSystem::ProcessDestroyBlockRequest")
      .kind<z13::gameplay::PostUpdatePhase>()
      .order_by<z13::gameplay::Player>(z13::gameplay::CompareByPlayerId)
      .read<z13::station::StationMode>()
      .write<z13::station::Block>()
      .write<z13::station::BlockChange>()
      .each(ProcessDestroyBlockRequest);
}

}  // namespace

void PhysicsSystem::Register(flecs::world& world) {
  OnRegisterComponents(world, RegisterComponents);

  OnInitSystems(world, RegisterSystems);
}

}  // namespace z13::bullet_module
