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

#include "main_menu_window.h"

#include <memory>

#include <imgui.h>

#include <lib_core/utils/log.h>
#include <z13/components/gameplay/net.h>
#include <z13_settings/environment.h>
#include <z13_settings/settings.h>
#include <z13_settings/settings_file.h>

#include <raylib_module/raylib_components.h>

#include "graphics_settings_window.h"
#include "gui_widgets.h"
#include "input_settings_window.h"
#include "join_window.h"
#include "start_game_window.h"
#include "start_server_window.h"

namespace z13::raylib::gui {

namespace {

constexpr std::string_view kStartGameLabel = "Start Game...";
constexpr std::string_view kStartServerLabel = "Start Server...";
constexpr std::string_view kJoinLabel = "Join...";
constexpr std::string_view kMcpServerLabel = "MCP server";
constexpr std::string_view kExitLabel = "Exit";

}  // namespace

MainMenuWindow::MainMenuWindow(flecs::world world) : Window(world, "Main menu") {}

Window::StackRequest MainMenuWindow::OnBack() {
  return {};
}

Status MainMenuWindow::SaveMcpEnabled(bool enabled) {
  const auto path = z13::tools::environment::GetGameSettingsJsonPath();
  auto settings = z13::ReadSettings(path);
  if (!settings) {
    return std::unexpected(settings.error());
  }
  settings->mcp_server->enabled = enabled;
  return z13::WriteSettings(path, *settings);
}

void MainMenuWindow::DrawBody() {
  const auto& status = World().get<z13::net::ConnectionStatus>();
  if (status.state == z13::net::ConnectionState::kConnecting) {  // --connect
    ImGui::TextUnformatted("Connecting...");
    if (ImGui::Button(WidgetLabel(kCancelLabel, "cancel").c_str(), ButtonSize())) {
      World().entity().add<z13::net::LeaveRequest>();
    }
    return;
  }
  // Why the last session ended or failed, e.g. the server went away.
  if (status.state == z13::net::ConnectionState::kFailed ||
      status.state == z13::net::ConnectionState::kDisconnected) {
    DrawError(status.reason);
  }

  if (ImGui::Button(WidgetLabel(kStartGameLabel, "start_game").c_str(), ButtonSize())) {
    RequestPush(MakeStartGameWindow(World()));
  }
  if (ImGui::Button(WidgetLabel(kStartServerLabel, "start_server").c_str(), ButtonSize())) {
    RequestPush(MakeStartServerWindow(World()));
  }
  if (ImGui::Button(WidgetLabel(kJoinLabel, "join").c_str(), ButtonSize())) {
    RequestPush(MakeJoinWindow(World()));
  }
  if (ImGui::Button(WidgetLabel(kControlsLabel, "controls").c_str(), ButtonSize())) {
    RequestPush(MakeInputSettings(World()));
  }
  if (ImGui::Button(WidgetLabel(kGraphicsLabel, "graphics").c_str(), ButtonSize())) {
    RequestPush(MakeGraphicsSettings(World()));
  }
  if (auto* mcp = World().try_get_mut<z13::McpServerSettings>()) {
    if (ImGui::Checkbox(WidgetLabel(kMcpServerLabel, "mcp_server").c_str(), &mcp->enabled)) {
      if (const Status saved = SaveMcpEnabled(mcp->enabled); !saved) {
        log_error("Main menu: MCP server switch not saved: {}", saved.error());
      }
    }
  }
  if (ImGui::Button(WidgetLabel(kExitLabel, "exit").c_str(), ButtonSize())) {
    World().add<RaylibWindowClosed>();
  }
}

WindowPtr MakeMainMenu(flecs::world world) {
  return std::make_shared<MainMenuWindow>(world);
}

}  // namespace z13::raylib::gui
