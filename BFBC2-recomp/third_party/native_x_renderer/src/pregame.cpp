// NativeXRenderer - the pages before the game on its window (Battlefield 1943 Reborn's pregame.cpp, for SDK 0.15).
//
// A program that has no game files yet shows a page of its own first. The renderer only starts with the title, so
// nothing would draw the UI system's Dear ImGui dialogs. Here a device and swap chain of their own present them, one
// frame a call, on the UI thread. The program starts itself anew afterwards; the renderer never follows in the same run.
#include <native_x_renderer/native_x_renderer.h>

#include <memory>

#include <rex/logging/log_category.h>
#include <rex/module.h>
#include <rex/overlay_renderer.h>
#include <rex/ui/ui_system.h>

#include "device.h"
#include "overlay.h"

using namespace Diligent;

namespace native_x_renderer {
namespace {

struct PreGame {
  std::unique_ptr<Device> device;  // declared first: released last
  Overlay overlay;
};
std::unique_ptr<PreGame> g_pre_game;

}  // namespace

bool StartPreGamePresenter(void* native_window) {
  if (g_pre_game) return true;
  if (!native_window) return false;
  auto made = std::make_unique<PreGame>();
  made->device = std::make_unique<Device>();
  if (!made->device->Create(native_window) ||
      !made->overlay.Initialize(made->device->device(), made->device->swap_chain()->GetDesc().ColorBufferFormat)) {
    REXLOG_ERROR("[native_x_renderer] pages before the game: no device or overlay; they are not drawn");
    return false;
  }
  g_pre_game = std::move(made);
  REXLOG_INFO("[native_x_renderer] pages before the game are drawn on a device of their own");
  return true;
}

void PresentPreGameFrame() {
  if (!g_pre_game) return;
  PreGame& p = *g_pre_game;
  Device& device = *p.device;
  auto* ui = REX_INTERFACE(rex::ui::IUISystem);
  if (!ui || !device.UpdateSize()) return;  // minimized: nothing to show
  const SwapChainDesc desc = device.swap_chain()->GetDesc();
  struct Painter final : rex::IOverlayRenderer {
    Overlay& overlay;
    uint32_t width, height;
    Painter(Overlay& o, uint32_t w, uint32_t h) : overlay(o), width(w), height(h) {}
    void RenderOverlays(ImDrawData& draw_data) override { overlay.Record(draw_data, width, height); }
  } painter(p.overlay, desc.Width, desc.Height);
  ui->DrawOverlays(painter);
  IDeviceContext* context = device.context();
  ITextureView* target = device.swap_chain()->GetCurrentBackBufferRTV();
  if (!target) return;
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  constexpr float kBlack[4] = {0, 0, 0, 1};
  context->ClearRenderTarget(target, kBlack, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  p.overlay.Present(context, target, desc.Width, desc.Height);
  device.Present();
}

void StopPreGamePresenter() {
  if (!g_pre_game) return;
  if (IDeviceContext* context = g_pre_game->device->context()) {
    context->Flush();
    context->WaitForIdle();
  }
  g_pre_game->device->device()->IdleGPU();
  g_pre_game.reset();
}

}  // namespace native_x_renderer
