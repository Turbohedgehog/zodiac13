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

#include <format>
#include <string>
#include <string_view>

#include <Eigen/Geometry>
#include <imgui.h>

namespace z13::raylib::gui {

// Widths in font heights, so they follow the display scale with the font (GuiSystem).
inline constexpr float kButtonWidthEm = 15.f;
inline constexpr float kAddressFieldWidthEm = 15.f;
inline constexpr ImVec4 kErrorColor{1.f, 0.4f, 0.4f, 1.f};

inline constexpr std::string_view kBackLabel = "Back";
inline constexpr std::string_view kCancelLabel = "Cancel";
inline constexpr std::string_view kControlsLabel = "Controls...";
inline constexpr std::string_view kGraphicsLabel = "Graphics...";
inline constexpr std::string_view kPortLabel = "Port";
inline constexpr std::string_view kLampShadowsLabel = "Lamp shadows";

inline std::string WidgetLabel(std::string_view caption, std::string_view id) {
  return std::format("{}###{}", caption, id);
}

inline float Em(float em) {
  return em * ImGui::GetFontSize();
}

inline ImVec2 ButtonSize() {
  return {Em(kButtonWidthEm), 0.f};
}

inline float AddressFieldWidth() {
  return Em(kAddressFieldWidthEm);
}

inline void DrawError(std::string_view text) {
  ImGui::TextColored(kErrorColor, "%s", std::string(text).c_str());
}

// Debug overlays stack down the top-left corner, this far apart and from the screen's edges.
inline constexpr float kOverlayMarginEm = 0.75f;
inline constexpr float kOverlayBackgroundAlpha = 0.5f;
inline constexpr ImGuiWindowFlags kOverlayFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                                  ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

// Whether an overlay takes the mouse: only while the cursor is free, so its text can be copied.
enum class OverlayInput { kPassThrough, kSelectable };

// Where an overlay was drawn, in ImGui units, and where the next one starts.
struct OverlayPlacement {
  Eigen::AlignedBox2f area;
  float next_top {};
};

inline ImGuiWindowFlags OverlayFlags(OverlayInput input) {
  return input == OverlayInput::kSelectable ? kOverlayFlags & ~ImGuiWindowFlags_NoInputs : kOverlayFlags;
}

inline float FirstOverlayTop() {
  return Em(kOverlayMarginEm);
}

inline void PlaceOverlay(float top) {
  ImGui::SetNextWindowPos({Em(kOverlayMarginEm), top});
  ImGui::SetNextWindowBgAlpha(kOverlayBackgroundAlpha);
}

// Measured from this frame's content, as an auto-resized window's size lags a frame; call before End.
inline float OverlayTopBelow() {
  const ImGuiStyle& style = ImGui::GetStyle();
  return ImGui::GetCursorScreenPos().y - style.ItemSpacing.y + style.WindowPadding.y + Em(kOverlayMarginEm);
}

}  // namespace z13::raylib::gui
