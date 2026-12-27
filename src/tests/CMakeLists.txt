project(z13_tests)

find_package(GTest CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)

include(GenerateExportHeader)
include(GoogleTest)

# Test code lives either here (for cross-module/serialization tests) or next to
# the module it covers, under that module's own tests/ directory.
set(MODULES_DIR ${CMAKE_SOURCE_DIR}/src/lib_z13/modules)
set(
  PROJECT_SOURCE_FILES
  src/lib_core/asset_pack_test.cpp
  src/lib_core/asset_source_test.cpp
  src/lib_core/camera_pose_test.cpp
  src/lib_core/command_registry_test.cpp
  src/lib_core/config_test.cpp
  src/lib_core/console_log_test.cpp
  src/lib_core/core_settings_test.cpp
  src/lib_core/drawn_poses_test.cpp
  src/lib_core/endpoint_test.cpp
  src/lib_core/enum_cycle_test.cpp
  src/lib_core/file_io_test.cpp
  src/lib_core/flecs_state/component_codec_test.cpp
  src/lib_core/flecs_state/eigen_meta_test.cpp
  src/lib_core/flecs_state/flecs_state_roundtrip_test.cpp
  src/lib_core/flecs_state/json_canonical.cpp
  src/lib_core/flecs_state/serialization_efficiency_test.cpp
  src/lib_core/flecs_state/snapshot_grouping_test.cpp
  src/lib_core/flecs_state/snapshot_hash_test.cpp
  src/lib_core/flecs_state/test_components.cpp
  src/lib_core/flecs_state/world_fixture.cpp
  src/lib_core/flecs_state/world_state_requests_test.cpp
  src/lib_core/flecs_state/world_state_test.cpp
  src/lib_core/frame_start_test.cpp
  src/lib_core/frame_recorder_test.cpp
  src/lib_core/frame_report_test.cpp
  src/lib_core/frame_timeline_test.cpp
  src/lib_core/frustum_test.cpp
  src/lib_core/lifecycle_test.cpp
  src/lib_core/pose_smoothing_test.cpp
  src/lib_core/schema_attributes_test.cpp
  src/lib_core/statistics_test.cpp
  src/lib_core/system_stats_test.cpp
  src/lib_core/system_time_sampler_test.cpp
  src/lib_core/text_lines_test.cpp
  src/lib_core/thread_pool_test.cpp
  src/lib_core/tick_log_test.cpp
  src/lib_core/tick_pacer_test.cpp
  src/lib_z13/atmos/atmos_test.cpp
  src/lib_z13/cell_light/cell_light_test.cpp
  src/lib_z13/console_input/console_input_test.cpp
  src/lib_z13/components/grid_pose_test.cpp
  src/lib_z13/components/overlay_layers_test.cpp
  src/lib_z13/grid/block_index_test.cpp
  src/lib_z13/sectors/interest_bench_test.cpp
  src/lib_z13/sectors/presence_bench_test.cpp
  src/lib_z13/sectors/interest_map_test.cpp
  src/lib_z13/sectors/sector_index_test.cpp
  src/lib_z13/sectors/sector_test.cpp
  src/lib_z13/primitives/chunk_mesh_test.cpp
  src/lib_z13/primitives/cut_test.cpp
  src/lib_z13/primitives/triangle_panel_test.cpp
  src/lib_z13/primitives/wall_bend_test.cpp
  src/lib_z13/primitives/wall_opening_test.cpp
  src/lib_z13/primitives/wall_panel_block_test.cpp
  src/lib_z13/primitives/wall_seam_test.cpp
  src/lib_z13/primitives/draw_order_test.cpp
  src/lib_z13/primitives/geometry_test.cpp
  src/lib_z13/primitives/decor_test.cpp
  src/lib_z13/primitives/lights_test.cpp
  src/lib_z13/primitives/occupancy_test.cpp
  src/lib_z13/primitives/palette_test.cpp
  src/lib_z13/primitives/placement_test.cpp
  src/lib_z13/primitives/station_viewpoints_test.cpp
  src/lib_z13/networks/networks_test.cpp
  src/lib_z13/editor_camera/orbit_camera_test.cpp
  src/lib_z13/graph_frames/gravity_field_test.cpp
  src/lib_z13/station_graph/graph_decks_test.cpp
  src/lib_z13/station_graph/graph_diagnosis_test.cpp
  src/lib_z13/station_graph/route_nodes_test.cpp
  src/lib_z13/station_graph/graph_drag_test.cpp
  src/lib_z13/station_graph/graph_editor_test.cpp
  src/lib_z13/station_graph/graph_geometry_test.cpp
  src/lib_z13/station_graph/graph_json_test.cpp
  src/lib_z13/station_graph/property_schema_test.cpp
  src/lib_z13/power/balance_test.cpp
  src/lib_z13/rooms/oblique_rooms_test.cpp
  src/lib_z13/rooms/box_tree_test.cpp
  src/lib_z13/rooms/corridor_walk_test.cpp
  src/lib_z13/rooms/openings_test.cpp
  src/lib_z13/rooms/view_culling_test.cpp
  src/lib_z13/rooms/portal_source_test.cpp
  src/lib_z13/rooms/rect_holes_test.cpp
  src/lib_z13/rooms/room_builder_test.cpp
  src/lib_z13/rooms/room_cache_test.cpp
  src/lib_z13/rooms/room_changes_test.cpp
  src/lib_z13/rooms/room_parallel_test.cpp
  src/lib_z13/rooms/room_update_test.cpp
  src/lib_z13/rooms/room_visibility_test.cpp
  src/lib_z13/rooms/space_walk_test.cpp
  src/lib_z13/rooms/tour_viewpoints_test.cpp
  src/lib_z13/touch/touch_mapping_test.cpp
  src/test_runner.cpp
  src/z13_launcher/log_file_test.cpp
  src/z13_launcher/module_list_test.cpp
  src/z13_launcher/settings_loader_test.cpp
  src/z13_launcher/station_assets_check_test.cpp
  ${MODULES_DIR}/building_module/tests/block_building_test.cpp
  ${MODULES_DIR}/building_module/tests/block_snapshot_test.cpp
  ${MODULES_DIR}/building_module/tests/blueprint_walls_test.cpp
  ${MODULES_DIR}/building_module/tests/scanner_test.cpp
  ${MODULES_DIR}/building_module/tests/brush_aim_test.cpp
  ${MODULES_DIR}/building_module/tests/brush_test.cpp
  ${MODULES_DIR}/building_module/tests/build_tool_test.cpp
  ${MODULES_DIR}/building_module/tests/build_validation_test.cpp
  ${MODULES_DIR}/building_module/tests/building_block_test.cpp
  ${MODULES_DIR}/building_module/tests/build_commands_test.cpp
  ${MODULES_DIR}/building_module/tests/grid_build_test.cpp
  ${MODULES_DIR}/building_module/tests/building_mode_test.cpp
  ${MODULES_DIR}/building_module/tests/palette_system_test.cpp
  ${MODULES_DIR}/building_module/tests/player_order_test.cpp
  ${MODULES_DIR}/building_module/tests/primitive_build_test.cpp
  ${MODULES_DIR}/building_module/tests/station_mode_test.cpp
  ${MODULES_DIR}/building_module/tests/test_station_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_bridge_test.cpp
  ${MODULES_DIR}/building_module/tests/state_change_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_brush_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_edits_net_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_fit_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_opening_brush_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_joints_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_merge_net_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_merge_test.cpp
  ${MODULES_DIR}/building_module/tests/wall_panel_system_test.cpp
  ${MODULES_DIR}/bullet_module/tests/broadphase_order_test.cpp
  ${MODULES_DIR}/bullet_module/tests/kinematic_body_test.cpp
  ${MODULES_DIR}/bullet_module/tests/ladder_test.cpp
  ${MODULES_DIR}/bullet_module/tests/physics_collision_test.cpp
  ${MODULES_DIR}/conduit_module/tests/conduit_commands_test.cpp
  ${MODULES_DIR}/conduit_module/tests/conduit_index_test.cpp
  ${MODULES_DIR}/conduit_module/tests/conduit_tool_test.cpp
  ${MODULES_DIR}/conduit_module/tests/network_system_test.cpp
  ${MODULES_DIR}/conduit_render_module/tests/conduit_mesh_test.cpp
  ${MODULES_DIR}/door_render_module/tests/door_leaf_test.cpp
  ${MODULES_DIR}/mcp_module/tests/mcp_server_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/editor_camera_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/editor_display_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/editor_drag_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/editor_panel_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/editor_selection_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/station_editor_command_test.cpp
  ${MODULES_DIR}/station_editor_module/tests/scene_reload_test.cpp
  ${MODULES_DIR}/power_module/tests/power_commands_test.cpp
  ${MODULES_DIR}/power_module/tests/power_system_test.cpp
  ${MODULES_DIR}/atmos_module/tests/atmos_system_test.cpp
  ${MODULES_DIR}/door_module/tests/door_commands_test.cpp
  ${MODULES_DIR}/door_module/tests/door_system_test.cpp
  ${MODULES_DIR}/lift_module/tests/lift_system_test.cpp
  ${MODULES_DIR}/gravity_module/tests/generator_system_test.cpp
  ${MODULES_DIR}/gravity_module/tests/gravity_system_test.cpp
  ${MODULES_DIR}/net_module/tests/discovery/discovery_socket_test.cpp
  ${MODULES_DIR}/net_module/tests/discovery/lan_discovery_test.cpp
  ${MODULES_DIR}/net_module/tests/discovery/network_interfaces_test.cpp
  ${MODULES_DIR}/net_module/tests/protocol/codec_test.cpp
  ${MODULES_DIR}/net_module/tests/protocol/hint_packet_test.cpp
  ${MODULES_DIR}/net_module/tests/protocol/pose_packet_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/interest_district_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/interest_events_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/interest_system_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/sector_hash_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/sector_system_test.cpp
  ${MODULES_DIR}/net_module/tests/sectors/simulated_set_test.cpp
  ${MODULES_DIR}/net_module/tests/session/confirm_input_test.cpp
  ${MODULES_DIR}/net_module/tests/session/light_client_test.cpp
  ${MODULES_DIR}/net_module/tests/session/relay_packing_test.cpp
  ${MODULES_DIR}/net_module/tests/session/utility_modules_test.cpp
  ${MODULES_DIR}/net_module/tests/session/station_bounds_log_test.cpp
  ${MODULES_DIR}/net_module/tests/transport/enet_loss_bench_test.cpp
  ${MODULES_DIR}/net_module/tests/transport/enet_transport_test.cpp
  ${MODULES_DIR}/net_module/tests/transport/in_memory_transport_test.cpp
  ${MODULES_DIR}/net_module/tests/transport/lossy_udp_proxy.cpp
  ${MODULES_DIR}/station_module/tests/block_change_test.cpp
  ${MODULES_DIR}/station_module/tests/interaction_system_test.cpp
  ${MODULES_DIR}/station_module/tests/octant_rooms_test.cpp
  ${MODULES_DIR}/station_module/tests/room_commands_test.cpp
  ${MODULES_DIR}/station_module/tests/room_system_test.cpp
  ${MODULES_DIR}/station_module/tests/prototype_rooms_test.cpp
  ${MODULES_DIR}/station_module/tests/shard_rooms_test.cpp
  ${MODULES_DIR}/station_module/tests/utility_phases_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/camera_look_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/hotbar_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/roles_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/main_menu_test.cpp
  ${MODULES_DIR}/z13_module/tests/console/console_commands_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/pause_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/player_color_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/server_launch_test.cpp
  ${MODULES_DIR}/z13_module/tests/gameplay/spawn_point_test.cpp
  ${MODULES_DIR}/z13_module/tests/input/action_negotiation_test.cpp
  ${MODULES_DIR}/z13_module/tests/input/input_config_defaults_test.cpp
  ${MODULES_DIR}/z13_module/tests/input/input_pipeline_test.cpp
  ${MODULES_DIR}/z13_module/tests/input/input_script_test.cpp
  ${MODULES_DIR}/z13_module/tests/input/touch_input_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/action_hints_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/action_negotiation_net_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/clock_lead_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/clock_sync_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/command_stream_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/ghost_edits_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/ghost_poses_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/block_names_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/convergence_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/desync_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/lan_discovery_world_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/listen_server_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/motion_metrics_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/net_session_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/paused_peer_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/quick_save_in_session_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/remote_prediction_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/server_traffic_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/session_churn_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/session_settings_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/station_session_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/uplink_budget_test.cpp
  ${MODULES_DIR}/z13_module/tests/net/world_lifetime_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/action_quantization_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/action_replay_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/cross_platform_state_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/game_state_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/phase_order_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/player_action_log_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/quick_save_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/two_player_replay_test.cpp
  ${MODULES_DIR}/z13_module/tests/state/world_snapshot_history_test.cpp
  ${MODULES_DIR}/z13_module/tests/support/load_session.cpp
  ${MODULES_DIR}/z13_module/tests/support/motion_metrics.cpp
  ${MODULES_DIR}/z13_module/tests/support/z13_test_world.cpp
)

if(Z13_BUILD_BENCHMARKS)
  list(
    APPEND
    PROJECT_SOURCE_FILES
    src/lib_core/bench/thread_pool_bench_test.cpp
    ${MODULES_DIR}/bullet_module/tests/bench/empty_sector_bench_test.cpp
    ${MODULES_DIR}/bullet_module/tests/bench/item_physics_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/cell_light_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/opening_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/props_culling_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/render_prep_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/room_build_bench_test.cpp
    ${MODULES_DIR}/station_module/tests/bench/room_edit_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/frame_walk_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/net_load_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/render_chunk_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/snapshot_cost_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/space_walk_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/station_load_bench_test.cpp
    ${MODULES_DIR}/z13_module/tests/bench/sync_bench_test.cpp
  )
endif()

# Standalone DLL exercising lib_core and lib_z13.
add_library(${PROJECT_NAME} SHARED ${PROJECT_SOURCE_FILES})
add_library(${PROJECT_NAMESPACE}::${PROJECT_NAME} ALIAS ${PROJECT_NAME})
if(Z13_PRECOMPILE_HEADERS)
  target_precompile_headers(${PROJECT_NAME} PRIVATE <gtest/gtest.h> <flecs.h> <Eigen/Dense>)
endif()

# Third-party test headers (reflect-cpp, gtest, flecs meta) are noisy under /W4.
set_target_properties(${PROJECT_NAME} PROPERTIES COMPILE_WARNING_AS_ERROR OFF)

generate_export_header(${PROJECT_NAME}
  BASE_NAME Z13_TESTS
  EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/z13_tests/z13_tests_export.h
)

target_include_directories(
  ${PROJECT_NAME}
  PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)

target_link_libraries(
  ${PROJECT_NAME}
  PRIVATE
  zodiac13::core
  zodiac13::components
  zodiac13::z13_module
  zodiac13::input
  zodiac13::player
  zodiac13::building_module
  zodiac13::bullet_module
  zodiac13::station_module
  zodiac13::door_module
  zodiac13::lift_module
  zodiac13::conduit_module
  zodiac13::conduit_render_module
  zodiac13::door_render_module
  zodiac13::mcp_module
  zodiac13::station_editor_module
  zodiac13::power_module
  zodiac13::atmos_module
  zodiac13::gravity_module
  zodiac13::net_module
  zodiac13::z13_launcher
  zodiac13::settings
  zodiac13::primitives
  zodiac13::grid
  zodiac13::sectors
  zodiac13::cell_light
  zodiac13::rooms
  zodiac13::networks
  zodiac13::station_graph
  zodiac13::graph_frames
  zodiac13::editor_camera
  zodiac13::power
  zodiac13::atmos
  zodiac13::touch
  zodiac13::console_input
  GTest::gtest
  GTest::gmock
  reflectcpp::reflectcpp
)

if(Z13_BUILD_BENCHMARKS)
  # ItemPhysicsBench steps a Bullet dynamics world of its own.
  find_package(Bullet REQUIRED)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${BULLET_LIBRARIES})
  target_include_directories(${PROJECT_NAME} PRIVATE ${BULLET_INCLUDE_DIRS})
endif()

# The palette and blueprint tests read the shipped assets from the source tree.
target_compile_definitions(${PROJECT_NAME} PRIVATE
  Z13_SOURCE_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
  Z13_ASSET_PACK="${Z13_ASSET_PACK}")

# Windows finds the plugin DLLs only next to the exe; ELF finds them by build-tree RPATH.
if(WIN32)
  add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:zodiac13::core>
      $<TARGET_FILE:zodiac13::z13_module>
      $<TARGET_FILE:zodiac13::building_module>
      $<TARGET_FILE:zodiac13::bullet_module>
      $<TARGET_FILE:zodiac13::station_module>
      $<TARGET_FILE:zodiac13::door_module>
      $<TARGET_FILE:zodiac13::lift_module>
      $<TARGET_FILE:zodiac13::conduit_module>
      $<TARGET_FILE:zodiac13::conduit_render_module>
      $<TARGET_FILE:zodiac13::door_render_module>
      $<TARGET_FILE:zodiac13::mcp_module>
      $<TARGET_FILE:zodiac13::station_editor_module>
      $<TARGET_FILE:zodiac13::power_module>
      $<TARGET_FILE:zodiac13::atmos_module>
      $<TARGET_FILE:zodiac13::gravity_module>
      $<TARGET_FILE:zodiac13::net_module>
      $<TARGET_FILE_DIR:${PROJECT_NAME}>
  )
endif()

z13_set_output_directory(${PROJECT_NAME} ${Z13_BIN_DIR}/tests)

# Host executable CTest invokes; the test code stays in the DLL.
add_executable(z13_test_runner runner/main.cpp)
target_link_libraries(z13_test_runner PRIVATE ${PROJECT_NAME} GTest::gtest)
z13_set_output_directory(z13_test_runner ${Z13_BIN_DIR}/tests)

set(Z13_REAL_NETWORK_TESTS "EnetTransportTest.*:LanDiscoverySocketTest.*:LanDiscoveryWorldTest.*")
# Over 10 s each in a Debug build (about half of the run): labelled `heavy`, so `ctest -LE heavy` is the quick set.
set(Z13_HEAVY_TESTS
    "InterestStationTest.*:InterestDistrictTest.*:InterestGhostSwapTest.*:GhostPosesTest.*:BroadphaseOrderTest.*:LightClientTest.*"
    ":*SessionChurnTest.*:*ConvergenceTest.*seed1"
    ":*ShippedRoomsTest.TheOverlayOfAllRoomsHoldsTheirWholeVolume/hub:*ShippedRoomsTest.TheOverlayOfAllRoomsHoldsTheirWholeVolume/spire"
    ":*ShippedRoomsTest.TheOverlayOfAllRoomsHoldsTheirWholeVolume/test:*ShippedRoomsTest.TheOverlayOfAllRoomsHoldsTheirWholeVolume/octant"
    ":*TestStationTest.ClientJoiningGetsTheWholeStation/hub:*TestStationTest.ClientJoiningGetsTheWholeStation/spire"
    ":*TestStationTest.SaveAndLoadKeepEveryBlock/hub:*TestStationTest.SaveAndLoadKeepEveryBlock/spire"
    ":NamesTest.ABlockBuiltBeyondAClientsPresenceIsNamedAsTheServerNamesIt"
    ":ActionHintsTest.OnlyTheClientsInTheFilterGetHints"
    ":RoomUpdateTest.MovingCutWallsEndWhereAFullBuildDoes"
    ":HubFreightHangarTest.TheHangarIsAGridWithASealedRoomBehindALobbyJoinedToTheSpineByADoor"
    ":HubDoorsTest.EveryDoorIsPoweredAndShutUntilABodyComes:HubWiringTest.*:HubTechTrunkTest.*:*HubDistrictTechTest.*:HubLiftTest.*")
string(CONCAT Z13_HEAVY_TESTS ${Z13_HEAVY_TESTS})
set(suite_include "${CMAKE_CURRENT_BINARY_DIR}/z13_suite_tests_include")
get_property(is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(is_multi_config)
    set(suite_config_include "${suite_include}-$<CONFIG>.cmake")
    file(WRITE "${suite_include}.cmake"
        "include(\"${suite_include}-\${CTEST_CONFIGURATION_TYPE}.cmake\" OPTIONAL)\n")
else()
    set(suite_config_include "${suite_include}.cmake")
endif()
file(GENERATE OUTPUT "${suite_config_include}" CONTENT
"include(\"${CMAKE_SOURCE_DIR}/cmake/z13_gtest_suites.cmake\")
z13_add_gtest_suite_tests(\"$<TARGET_FILE:z13_test_runner>\" \"${Z13_BIN_DIR}/tests\"
    \"${Z13_REAL_NETWORK_TESTS}:${Z13_HEAVY_TESTS}\")
")
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${suite_include}.cmake")
gtest_discover_tests(z13_test_runner
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY ${Z13_BIN_DIR}/tests
    TEST_FILTER "${Z13_HEAVY_TESTS}"
    PROPERTIES LABELS heavy
)
# Real sockets and wall-clock bounds: alone, so the load of a parallel run can't time them out.
gtest_discover_tests(z13_test_runner
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY ${Z13_BIN_DIR}/tests
    TEST_FILTER "${Z13_REAL_NETWORK_TESTS}"
    PROPERTIES RUN_SERIAL TRUE
)

# The launcher's plugin path, out of process: z13_test_runner links the plugins directly
# instead, so it can't tell whether separately loaded plugins share one flecs.
find_package(Boost REQUIRED COMPONENTS dll)
add_executable(z13_plugin_smoke plugin_smoke/main.cpp)
target_link_libraries(z13_plugin_smoke PRIVATE zodiac13::core zodiac13::z13_launcher Boost::dll)
z13_set_output_directory(z13_plugin_smoke ${Z13_BIN_DIR}/tests)
if(WIN32)
  add_custom_command(TARGET z13_plugin_smoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:zodiac13::core> $<TARGET_FILE_DIR:z13_plugin_smoke>
  )
endif()
add_dependencies(
    z13_plugin_smoke z13_config z13_module building_module net_module bullet_module station_module door_module lift_module conduit_module
    conduit_render_module door_render_module power_module atmos_module gravity_module mcp_module station_editor_module)
add_test(NAME PluginSmoke COMMAND z13_plugin_smoke)
