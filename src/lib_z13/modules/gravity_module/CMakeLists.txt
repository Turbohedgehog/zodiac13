project(gravity_module)

find_package(Eigen3 REQUIRED NO_MODULE)
find_package(Boost REQUIRED COMPONENTS dll)

z13_add_plugin(
  ${PROJECT_NAME} modules/gravity_module EXPORT_ALL_SYMBOLS
  PRECOMPILE "<flecs.h>" "<Eigen/Dense>"
  SOURCES
  src/generator_system.cpp
  src/gravity_system.cpp
  src/gravity_module.cpp
  src/gravity_module_factory.cpp
  PUBLIC
  Eigen3::Eigen
  PRIVATE
  zodiac13::core
  zodiac13::components
  zodiac13::settings
  zodiac13::primitives
  zodiac13::rooms
  zodiac13::player
  zodiac13::graph_frames
  Boost::dll
)
