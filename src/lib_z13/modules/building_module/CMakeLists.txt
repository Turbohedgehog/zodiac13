project(building_module)

find_package(Eigen3 REQUIRED NO_MODULE)
find_package(Boost REQUIRED COMPONENTS dll)

# The schema only this module uses; it includes the shared ones.
z13_generate_schemas(
  BUILDING_MODULE_SCHEMAS
  SCHEMAS ${PROJECT_SOURCE_DIR}/fbs/building.fbs
  INCLUDE ${Z13_SHARED_SCHEMA_DIR}
)

z13_add_plugin(
  ${PROJECT_NAME} modules/building_module FBS_HEADERS EXPORT_ALL_SYMBOLS
  PRECOMPILE "<flecs.h>" "<Eigen/Dense>"
  SOURCES
  src/block_building_system.cpp
  src/block_cutting.cpp
  src/block_entities.cpp
  src/block_snapshot_system.cpp
  src/blueprint_walls.cpp
  src/brush_aim.cpp
  src/brush_system.cpp
  src/build_action_ids.cpp
  src/build_commands.cpp
  src/build_grids.cpp
  src/build_validation.cpp
  src/graph_route_blueprint.cpp
  src/graph_route_docks.cpp
  src/graph_station_blueprint.cpp
  src/graph_wiring.cpp
  src/graph_blueprint.cpp
  src/graph_room_inserts.cpp
  src/graph_slab_clipping.cpp
  src/graph_scene_placement.cpp
  src/graph_scene_system.cpp
  src/building_input_system.cpp
  src/building_module.cpp
  src/building_module_factory.cpp
  src/building_system.cpp
  src/held_blocks.cpp
  src/held_tool.cpp
  src/scanner_system.cpp
  src/palette_system.cpp
  src/station_scene_system.cpp
  src/wall_bridge.cpp
  src/wall_brush.cpp
  src/wall_entities.cpp
  src/wall_fit.cpp
  src/wall_joints.cpp
  src/wall_merge.cpp
  src/wall_opening_brush.cpp
  src/wall_panel_system.cpp
  PUBLIC
  Eigen3::Eigen
  PRIVATE
  zodiac13::core
  zodiac13::components
  zodiac13::input
  zodiac13::player
  zodiac13::settings
  zodiac13::primitives
  zodiac13::grid
  zodiac13::graph_frames
  zodiac13::rooms
  zodiac13::sectors
  zodiac13::station_graph
  Boost::dll
)

add_dependencies(${PROJECT_NAME} GENERATE_BUILDING_MODULE_SCHEMAS)
target_include_directories(
  ${PROJECT_NAME} PRIVATE $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/BUILDING_MODULE_SCHEMAS>)
