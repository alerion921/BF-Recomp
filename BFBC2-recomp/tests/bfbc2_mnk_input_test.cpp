#include <rex/cvar.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>

#include <cstdio>
#include <memory>

namespace {

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return 1;                                       \
  } while (false)

class TestAppContext final : public rex::ui::WindowedAppContext {
 protected:
  void NotifyUILoopOfPendingFunctions() override {}
  void PlatformQuitFromUIThread() override {}
};

class TestWindow final : public rex::ui::Window {
 public:
  explicit TestWindow(rex::ui::WindowedAppContext& context)
      : Window(context, "MnK input test", 1280, 720) {}

  ~TestWindow() override { EnterDestructor(); }

  bool SetRelativeMouseMode(bool enable) override {
    relative_mouse_mode = enable && relative_mouse_supported;
    return relative_mouse_mode;
  }

  bool WarpMouseToCenter(int32_t& x_out, int32_t& y_out) override {
    ++warp_count;
    x_out = 640;
    y_out = 360;
    return true;
  }

  bool relative_mouse_supported = true;
  bool relative_mouse_mode = false;
  uint32_t warp_count = 0;

 protected:
  bool OpenImpl() override { return false; }
  void RequestCloseImpl() override {}
  std::unique_ptr<rex::ui::Surface> CreateSurfaceImpl(
      rex::ui::Surface::TypeFlags) override {
    return nullptr;
  }
  void RequestPaintImpl() override {}
};

rex::ui::KeyEvent KeyEvent(TestWindow& window, rex::ui::VirtualKey key) {
  return rex::ui::KeyEvent(&window, key, 1, false, false, false, false, false);
}

}  // namespace

int main() {
  using rex::X_RESULT;
  using rex::input::X_INPUT_GAMEPAD_B;
  using rex::input::X_INPUT_STATE;
  using rex::input::mnk::MnkInputDriver;
  using rex::ui::MouseEvent;
  using rex::ui::VirtualKey;
  using rex::ui::Window;

  CHECK(rex::cvar::SetFlagByName("mnk_mode", "true"));
  CHECK(rex::cvar::SetFlagByName("mnk_capture_mouse", "true"));
  CHECK(rex::cvar::SetFlagByName("mnk_user_index", "0"));
  CHECK(rex::cvar::SetFlagByName("mnk_sensitivity", "1.0"));

  TestAppContext context;
  TestWindow window(context);
  window.SetCursorVisibility(Window::CursorVisibility::kAutoHidden);

  {
    MnkInputDriver driver(nullptr, 0);
    driver.OnWindowAvailable(&window);

    X_INPUT_STATE state{};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(!window.relative_mouse_mode);
    CHECK(!window.IsMouseCaptureRequested());
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(window.relative_mouse_mode);
    CHECK(window.IsMouseCaptureRequested());
    CHECK(window.GetCursorVisibility() == Window::CursorVisibility::kHidden);

    MouseEvent relative_move(&window, MouseEvent::Button::kNone, 500, 400, 0,
                             0, 2.5f, -1.25f);
    driver.OnMouseMove(relative_move);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 500);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 250);

    CHECK(rex::cvar::SetFlagByName("mnk_capture_mouse", "false"));
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(!window.relative_mouse_mode);
    CHECK(!window.IsMouseCaptureRequested());
    CHECK(window.GetCursorVisibility() ==
          Window::CursorVisibility::kAutoHidden);

    MouseEvent first_absolute(&window, MouseEvent::Button::kNone, 900, 700);
    driver.OnMouseMove(first_absolute);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 0);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 0);

    MouseEvent second_absolute(&window, MouseEvent::Button::kNone, 904, 697);
    driver.OnMouseMove(second_absolute);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 800);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 600);

    CHECK(rex::cvar::SetFlagByName("keybind_b", "E, C"));
    auto key_e = KeyEvent(window, VirtualKey::kE);
    driver.OnKeyDown(key_e);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK((static_cast<uint16_t>(state.gamepad.buttons) &
           X_INPUT_GAMEPAD_B) != 0);
    driver.OnKeyUp(key_e);
    CHECK(rex::ui::ParseVirtualKey("Mouse4") == VirtualKey::kXButton1);
    CHECK(rex::ui::ParseVirtualKey("Mouse5") == VirtualKey::kXButton2);

    window.relative_mouse_supported = false;
    CHECK(rex::cvar::SetFlagByName("mnk_capture_mouse", "true"));
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(!window.relative_mouse_mode);
    CHECK(window.IsMouseCaptureRequested());
    CHECK(window.warp_count == 1);

    MouseEvent fallback_move(&window, MouseEvent::Button::kNone, 645, 357);
    driver.OnMouseMove(fallback_move);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 1000);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 600);
    CHECK(window.warp_count == 2);

    rex::ui::UISetupEvent focus_event(&window);
    driver.OnLostFocus(focus_event);
    CHECK(!window.IsMouseCaptureRequested());
    CHECK(window.GetCursorVisibility() ==
          Window::CursorVisibility::kAutoHidden);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 0);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 0);

    driver.OnGotFocus(focus_event);
    window.relative_mouse_supported = true;
    driver.SetMouseLookActive(true);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(window.relative_mouse_mode);

    driver.SetMouseLookActive(false);
    CHECK(window.IsMouseCaptureRequested());
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(!window.IsMouseCaptureRequested());
    CHECK(!window.relative_mouse_mode);

    auto key_w = KeyEvent(window, VirtualKey::kW);
    driver.OnKeyDown(key_w);
    driver.OnMouseMove(relative_move);
    state = {};
    CHECK(driver.GetState(0, &state) == X_ERROR_SUCCESS);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ly) == INT16_MAX);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_rx) == 0);
    CHECK(static_cast<int16_t>(state.gamepad.thumb_ry) == 0);
    driver.OnKeyUp(key_w);
  }

  CHECK(!window.IsMouseCaptureRequested());
  return 0;
}
