#include "bfbc2_regpu_menu.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <rex/logging.h>
#include "bfbc2_settings_dialog.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace bfbc2 {
namespace {
// ReGPU has no ReXGlue presenter. Keep ImGui, input and the owned popup on
// the host UI thread. The game keeps its own D3D12 queue and swap chain.
using Microsoft::WRL::ComPtr;
constexpr wchar_t kClass[] = L"BC2.ReGPU.Settings";
constexpr UINT_PTR kTimer = 1;
constexpr UINT_PTR kSubclass = 0xbc2;
struct Panel {
  explicit Panel(const std::filesystem::path& config) : view(config) {}
  HWND owner{}, window{};
  RuntimeSettingsView view;
  ImGuiContext* context{};
  bool win32{}, dx11{}, drawing{};
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> commands;
  ComPtr<IDXGISwapChain> swap;
  ComPtr<ID3D11RenderTargetView> target;
};
std::unique_ptr<Panel> panel;

struct Current {
  ImGuiContext* previous = ImGui::GetCurrentContext();
  explicit Current(ImGuiContext* context) { ImGui::SetCurrentContext(context); }
  ~Current() { ImGui::SetCurrentContext(previous); }
};

void Hide(bool restoreFocus) {
  panel->view.Hide();
  KillTimer(panel->window, kTimer);
  ShowWindow(panel->window, SW_HIDE);
  if (restoreFocus && IsWindow(panel->owner)) {
    SetForegroundWindow(panel->owner);
    SetFocus(panel->owner);
  }
}

void Draw() {
  auto& p = *panel;
  if (!p.view.visible() || !p.dx11 || p.drawing) return;
  p.drawing = true;
  Current current(p.context);
  ImGui_ImplDX11_NewFrame();
  ImGui_ImplWin32_NewFrame();
  ImGui::NewFrame();
  p.view.Draw(ImGui::GetIO(), nullptr);
  ImGui::Render();
  const float clear[] = {0.02f,0.035f,0.02f,1.f};
  p.commands->OMSetRenderTargets(1, p.target.GetAddressOf(), nullptr);
  p.commands->ClearRenderTargetView(p.target.Get(),clear);
  ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
  p.swap->Present(0,0);
  p.drawing = false;
  if (!p.view.visible()) Hide(true);
}

LRESULT CALLBACK Popup(HWND hwnd, UINT msg, WPARAM key, LPARAM data) {
  if (panel && panel->window == hwnd && panel->win32) {
    if (msg == WM_CLOSE || (msg == WM_KEYDOWN && (key == VK_F1 || key == VK_ESCAPE))) {
      if (msg == WM_CLOSE || !(data & (1LL << 30))) Hide(true);
      return 0;
    }
    if (msg == WM_TIMER && key == kTimer) {
      Draw();
      return 0;
    }
    if (msg == WM_ACTIVATE && LOWORD(key) == WA_INACTIVE && panel->view.visible()) {
      Hide(false);
      return 0;
    }
    Current current(panel->context);
    if (ImGui_ImplWin32_WndProcHandler(hwnd,msg,key,data)) return 1;
  }
  return DefWindowProcW(hwnd,msg,key,data);
}

void ReleasePanel() {
  auto& p = *panel;
  if (p.context) {
    Current current(p.context);
    if (p.dx11) ImGui_ImplDX11_Shutdown();
    if (p.win32) ImGui_ImplWin32_Shutdown();
    p.win32 = p.dx11 = false;
    if (current.previous == p.context) current.previous = nullptr;
    ImGui::DestroyContext(p.context);
    p.context = nullptr;
  }
  if (IsWindow(p.window)) DestroyWindow(p.window);
  p.window = nullptr;
  p.target.Reset();
  p.swap.Reset();
  p.commands.Reset();
  p.device.Reset();
}

bool CreatePanel(int width, int height) {
  auto& p = *panel;
  WNDCLASSW wc{};
  wc.lpfnWndProc = Popup;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kClass;
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
  p.window = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"BC2 Settings", WS_POPUP,
                             0,0,width,height,p.owner,nullptr,wc.hInstance,nullptr);
  if (!p.window) return false;
  DXGI_SWAP_CHAIN_DESC sd{};
  sd.BufferCount = 2;
  sd.BufferDesc.Width = width;
  sd.BufferDesc.Height = height;
  sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.SampleDesc.Count = 1;
  sd.OutputWindow = p.window;
  sd.Windowed = TRUE;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  ComPtr<ID3D11Texture2D> back;
  if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,
          nullptr,0,D3D11_SDK_VERSION,&sd,&p.swap,&p.device,nullptr,&p.commands)) ||
      FAILED(p.swap->GetBuffer(0,IID_PPV_ARGS(&back))) ||
      FAILED(p.device->CreateRenderTargetView(back.Get(),nullptr,&p.target))) return false;

  Current current(nullptr);
  p.context = ImGui::CreateContext();
  ImGui::GetIO().IniFilename = nullptr;
  ImGui::GetIO().LogFilename = nullptr;
  ImGui::StyleColorsDark();
  auto& style = ImGui::GetStyle();
  style.WindowPadding = ImVec2(14,12);
  style.FramePadding = ImVec2(6,4);
  style.Colors[ImGuiCol_TitleBgActive] = ImVec4(.17f,.34f,.12f,1);
  style.Colors[ImGuiCol_CheckMark] = ImVec4(.55f,.94f,.34f,1);
  p.win32 = ImGui_ImplWin32_Init(p.window);
  p.dx11 = p.win32 && ImGui_ImplDX11_Init(p.device.Get(),p.commands.Get());
  return p.dx11;
}

void Toggle() {
  auto& p = *panel;
  if (p.view.visible()) {
    Hide(true);
    return;
  }
  RECT r{};
  GetClientRect(p.owner,&r);
  POINT origin{};
  ClientToScreen(p.owner,&origin);
  if (!p.window && !CreatePanel(std::clamp(int(r.right)-24,400,780),
                                std::clamp(int(r.bottom)-24,320,620))) {
    ReleasePanel();
    REXLOG_ERROR("ReGPU: failed to initialize F1 settings panel");
    return;
  }
  RECT size{};
  GetWindowRect(p.window,&size);
  p.view.Show();
  SetWindowPos(p.window, HWND_TOP, origin.x + (r.right-size.right+size.left)/2,
               origin.y + (r.bottom-size.bottom+size.top)/2,0,0,SWP_NOSIZE|SWP_SHOWWINDOW);
  SetForegroundWindow(p.window);
  SetFocus(p.window);
  SetTimer(p.window,kTimer,16,nullptr);
  Draw();
}

LRESULT CALLBACK Owner(HWND hwnd, UINT msg, WPARAM key, LPARAM data, UINT_PTR id, DWORD_PTR) {
  if (msg == WM_KEYDOWN && key == VK_F1) {
    if (!(data & (1LL << 30))) Toggle();
    return 0;
  }
  if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(hwnd,Owner,id);
    panel->owner = nullptr;
  }
  return DefSubclassProc(hwnd,msg,key,data);
}
}

void InstallReGpuMenu(void* host, const std::filesystem::path& config) {
  if (!host || panel) return;
  panel = std::make_unique<Panel>(config);
  panel->owner = static_cast<HWND>(host);
  if (!SetWindowSubclass(panel->owner,Owner,kSubclass,0)) {
    REXLOG_ERROR("ReGPU: F1 shortcut could not attach to the game window");
    panel.reset();
  }
}

void RemoveReGpuMenu() {
  if (!panel) return;
  if (panel->owner) RemoveWindowSubclass(panel->owner,Owner,kSubclass);
  ReleasePanel();
  panel.reset();
  UnregisterClassW(kClass,GetModuleHandleW(nullptr));
}
}
