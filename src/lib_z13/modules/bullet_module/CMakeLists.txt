project(bullet_module)

find_package(Bullet REQUIRED)
find_package(Eigen3 REQUIRED NO_MODULE)
find_package(Boost REQUIRED COMPONENTS dll)

z13_add_plugin(
  ${PROJECT_NAME} modules/bullet_module EXPORT_ALL_SYMBOLS OPTIMIZE_IN_DEBUG
  PRECOMPILE "<flecs.h>" "<Eigen/Dense>"
  SOURCES
  src/block_shape.cpp
  src/blocking_sweep_callback.cpp
  src/bullet_module.cpp
  src/bullet_module_factory.cpp
  src/closest_ray_callback.cpp
  src/ladder_probe_callback.cpp
  src/penetration_callback.cpp
  src/physics_system.cpp
  src/physics_world.cpp
  PUBLIC
  Eigen3::Eigen
  PRIVATE
  zodiac13::core
  zodiac13::components
  zodiac13::primitives
  zodiac13::settings
  ${BULLET_LIBRARIES}
  Boost::dll
)

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${BULLET_INCLUDE_DIRS}>)
