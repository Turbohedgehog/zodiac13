project(raylib_module)

find_package(raylib CONFIG REQUIRED)   # used only as an rlgl render lib (no InitWindow)
if(NOT ANDROID)
  find_package(glfw3 CONFIG REQUIRED)  # the desktop raylib's rcore needs it, its exported target omits it
endif()
find_package(SDL3 CONFIG REQUIRED)     # owns the window / GL context / event loop
find_package(imgui CONFIG REQUIRED)    # UI layer (sdl3 + opengl3 bindings)
find_package(Boost REQUIRED COMPONENTS dll)
find_package(Eigen3 REQUIRED NO_MODULE)
find_package(assimp CONFIG REQUIRED)

# Ribbon preparation is math-heavy and runs each frame, including in Debug.
z13_add_library(
  overlay_geometry STATIC OPTIMIZE_IN_DEBUG
  SOURCES src/render/overlay_geometry.cpp
  PUBLIC Eigen3::Eigen
  PRIVATE zodiac13::core zodiac13::components
)

z13_add_plugin(
  ${PROJECT_NAME} modules/raylib FBS_HEADERS
  PRECOMPILE "<flecs.h>" "<Eigen/Dense>"
  SOURCES
  src/debug/debug_commands.cpp
  src/gui/build_info.cpp
  src/gui/console_window.cpp
  src/gui/panel_windows.cpp
  src/gui/overlays_tab.cpp
  src/gui/game_scenes.cpp
  src/gui/game_transitions.cpp
  src/gui/gui_keybindings.cpp
  src/gui/gui_system.cpp
  src/gui/graphics_settings_window.cpp
  src/gui/gui_windows.cpp
  src/gui/hotbar_hud.cpp
  src/gui/input_settings_window.cpp
  src/gui/join_window.cpp
  src/gui/key_bindings_window.cpp
  src/gui/loading_screen.cpp
  src/gui/main_menu_window.cpp
  src/gui/palette_window.cpp
  src/gui/pause_menu_window.cpp
  src/gui/profile_teleport.cpp
  src/gui/profile_window.cpp
  src/gui/report_view.cpp
  src/gui/render_diagnostics.cpp
  src/gui/room_label.cpp
  src/gui/start_game_window.cpp
  src/gui/start_server_window.cpp
  src/gui/stats_overlay.cpp
  src/gui/touch_hud.cpp
  src/gui/ui_font.cpp
  src/platform/gl_info.cpp
  src/platform/sdl_platform.cpp
  src/raylib_module.cpp
  src/raylib_module_factory.cpp
  src/raylib_system.cpp
  src/render/block_checker.cpp
  src/render/block_chunks.cpp
  src/render/block_chunks_state.cpp
  src/render/block_meshes.cpp
  src/render/block_meshes_state.cpp
  src/render/block_model.cpp
  src/render/block_textures.cpp
  src/render/cell_lighting.cpp
  src/render/cell_lighting_state.cpp
    src/render/grid_cell_lights.cpp
  src/render/debug_view.cpp
  src/render/environment_render_system.cpp
  src/render/frame_profile.cpp
  src/render/gl_depth_buffer.cpp
  src/render/gl_blit.cpp
  src/render/gl_volumes.cpp
  src/render/lights.cpp
  src/render/render_resources.cpp
  src/render/shader_gl.cpp
  src/render/scene_overlay.cpp
  src/render/scene_models.cpp
  src/render/scene_camera.cpp
  src/render/render_tour_step.cpp
  src/render/remote_players.cpp
  src/render/frame_lighting.cpp
  src/render/chunk_sync.cpp
  src/render/render_tour.cpp
  src/render/scene_mesh_system.cpp
  src/render/scene_meshes.cpp
  src/render/scene_meshes_state.cpp
  src/render/shadow_maps.cpp
  src/render/scene_target.cpp
  src/render/shadow_maps_state.cpp
  src/render/skybox.cpp
  src/render/station_props.cpp
  src/render/light_clusters.cpp
  src/tools/assimp_loader.cpp
  src/tools/input_publisher.cpp
  src/tools/math_convert.cpp
  src/tools/shader_asset.cpp
  PRIVATE
  zodiac13::core
  zodiac13::overlay_geometry
  zodiac13::components
  zodiac13::console_input
  zodiac13::editor_camera
  zodiac13::primitives
  zodiac13::rooms
  zodiac13::cell_light
  zodiac13::settings
  zodiac13::touch
  raylib
  SDL3::SDL3
  imgui::imgui
  Boost::dll
  Eigen3::Eigen
  assimp::assimp
)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# raylib.h and <windows.h> both declare CloseWindow/ShowCursor/DrawText/Rectangle/...
# Drop the GDI/USER parts of windows.h (this module needs neither).
if(WIN32)
  target_compile_definitions(${PROJECT_NAME} PRIVATE
    WIN32_LEAN_AND_MEAN NOMINMAX NOGDI NOUSER)
endif()

# imgui's and raylib's GL calls resolve against GLES there; rlgl.h must see the same API.
if(ANDROID)
  target_compile_definitions(${PROJECT_NAME} PRIVATE GRAPHICS_API_OPENGL_ES3)
  target_link_libraries(${PROJECT_NAME} PRIVATE GLESv3 EGL)
else()
  target_link_libraries(${PROJECT_NAME} PRIVATE glfw)
endif()

# vcpkg's applocal step already deploys raylib.dll / glfw3.dll / ... next to
# raylib_module.dll; the exe loads it with LOAD_WITH_ALTERED_SEARCH_PATH, so the
# whole chain resolves from bin/modules/raylib/.
