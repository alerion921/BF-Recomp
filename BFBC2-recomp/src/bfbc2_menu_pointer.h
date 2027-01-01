#pragma once

#include <algorithm>
#include <imgui.h>

namespace bfbc2 {
inline void DrawMenuPointer(const ImGuiIO& io) {
  if (!ImGui::IsMousePosValid(&io.MousePos) || io.MousePos.x < 0 || io.MousePos.y < 0 ||
      io.MousePos.x >= io.DisplaySize.x || io.MousePos.y >= io.DisplaySize.y) return;
  const float scale = .5f * std::clamp(std::min(io.DisplaySize.x / 1280.f, io.DisplaySize.y / 720.f), 0.85f, 3.f);
  auto* draw = ImGui::GetForegroundDrawList();
  const auto p = [&](float x, float y) {
    return ImVec2(io.MousePos.x + x * scale, io.MousePos.y + y * scale);
  };
  const ImVec2 arrow[]{p(0,0), p(15,13), p(8,13), p(12,21), p(8,23), p(4,15), p(0,20)};
  draw->AddPolyline(arrow, 7, IM_COL32(12, 10, 8, 235), ImDrawFlags_Closed, 3.2f * scale);
  draw->AddConcavePolyFilled(arrow, 7, IM_COL32(255, 144, 12, 255));
  draw->AddTriangleFilled(p(1,2), p(11,11), p(4,10), IM_COL32(255, 212, 112, 255));
}
}  // namespace bfbc2
