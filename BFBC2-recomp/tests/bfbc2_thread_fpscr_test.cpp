#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <rex/cvar.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>
#include <rex/thread.h>

REXCVAR_DECLARE(bool, ppc_scalar_flush_denormals);

namespace {

constexpr uint32_t kGuestEntry = 0x82000000;
constexpr uint32_t kStartupApc = kGuestEntry + 4;
constexpr uint32_t kOrdinaryCallback = kGuestEntry + 8;
constexpr uint32_t kInterruptCallback = kGuestEntry + 12;

struct Snapshot {
  std::atomic<bool> captured{false};
  std::atomic<bool> scalar_flush{false};
  std::atomic<uint32_t> scalar{0};
  std::atomic<uint32_t> vector{0};
  std::atomic<uint32_t> initial{0};
  std::atomic<uint32_t> after_scalar{0};
  std::atomic<uint32_t> after_vector{0};
  std::atomic<uint32_t> scalar_roundtrip{0};
  std::atomic<int> order{0};

  void Capture(PPCFPSCRRegister& fpscr) {
    const uint32_t native = fpscr.getcsr();
    const uint32_t previous_csr = fpscr.csr;
    const bool previous_vmx_mode = fpscr.vmx_mode;
    scalar_flush = fpscr.scalar_flush_denormals;
    scalar = fpscr.fpu_csr;
    vector = fpscr.vmx_csr;
    initial = native;
    fpscr.disableFlushModeUnconditional();
    after_scalar = fpscr.getcsr();
    volatile float input = std::bit_cast<float>(uint32_t{0x00007041});
    volatile double extended = static_cast<double>(input);
    volatile float stored = static_cast<float>(extended);
    scalar_roundtrip = std::bit_cast<uint32_t>(static_cast<float>(stored));
    fpscr.setcsr(native);
    fpscr.enableFlushModeUnconditional();
    after_vector = fpscr.getcsr();
    fpscr.setcsr(native);
    fpscr.csr = previous_csr;
    fpscr.vmx_mode = previous_vmx_mode;
    captured = true;
  }
};

Snapshot guest_snapshot;
Snapshot apc_snapshot;
Snapshot ordinary_snapshot;
Snapshot interrupt_snapshot;
std::atomic<int> callback_order{0};

void GuestEntry(PPCContext& ctx, uint8_t*) {
  guest_snapshot.order = ++callback_order;
  guest_snapshot.Capture(ctx.fpscr);
  ctx.r3.u64 = 0;
}

void StartupApc(PPCContext& ctx, uint8_t*) {
  apc_snapshot.order = ++callback_order;
  apc_snapshot.Capture(ctx.fpscr);
}

void OrdinaryCallback(PPCContext& ctx, uint8_t*) {
  ordinary_snapshot.Capture(ctx.fpscr);
  ctx.r3.u64 = 0x51;
}

void InterruptCallback(PPCContext& ctx, uint8_t*) {
  interrupt_snapshot.Capture(ctx.fpscr);
  ctx.r3.u64 = 0x52;
}

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return false;                                   \
  } while (false)

void WaitForThread(rex::thread::Thread* thread) {
  if (!thread ||
      rex::thread::Wait(thread, false, std::chrono::seconds(15)) !=
          rex::thread::WaitResult::kSuccess) {
    std::fprintf(stderr, "Thread did not finish within 15 seconds\n");
    std::_Exit(EXIT_FAILURE);
  }
}

bool CheckSnapshot(const char* label, const Snapshot& snapshot, bool flush_scalar,
                   bool require_initial_scalar = false) {
  constexpr auto flush = static_cast<uint32_t>(PPCFPSCRRegister::FlushMask);
  constexpr auto control_mask = static_cast<uint32_t>(
      PPCFPSCRRegister::FlushMask | PPCFPSCRRegister::ExceptionMask | PPCFPSCRRegister::RoundMaskVal);
  const uint32_t expected_scalar = flush_scalar ? flush : 0;
  const uint32_t scalar = snapshot.scalar.load();
  const uint32_t vector = snapshot.vector.load();
  uint32_t masked_scalar = scalar;
  uint32_t masked_vector = vector;
  PPCFPSCRRegister::Platform::InitHostExceptions(masked_scalar);
  PPCFPSCRRegister::Platform::InitHostExceptions(masked_vector);

  if (!snapshot.captured.load() || snapshot.scalar_flush.load() != flush_scalar ||
      (scalar & flush) != expected_scalar || (vector & flush) != flush ||
      (require_initial_scalar &&
       (snapshot.initial.load() & control_mask) != (scalar & control_mask)) ||
      (snapshot.after_scalar.load() & control_mask) != (scalar & control_mask) ||
      (snapshot.after_vector.load() & control_mask) != (vector & control_mask) ||
      snapshot.scalar_roundtrip.load() != (flush_scalar ? 0u : 0x00007041u) ||
      scalar != masked_scalar || vector != masked_vector) {
    std::fprintf(stderr,
                 "%s: captured=%d policy=%d scalar=%08X vector=%08X "
                 "initial=%08X after_scalar=%08X after_vector=%08X roundtrip=%08X\n",
                 label, int(snapshot.captured.load()), int(snapshot.scalar_flush.load()), scalar,
                 vector, snapshot.initial.load(), snapshot.after_scalar.load(),
                 snapshot.after_vector.load(), snapshot.scalar_roundtrip.load());
    return false;
  }
  return true;
}

bool Run(int argc, char** argv) {
  using rex::X_STATUS;
  const auto remaining = rex::cvar::Init(argc, argv);
  CHECK(remaining.empty());
  const auto* flag = rex::cvar::GetFlagInfo("ppc_scalar_flush_denormals");
  CHECK(flag != nullptr);
  CHECK(flag->lifecycle == rex::cvar::Lifecycle::kRequiresRestart);
  const bool flush_scalar = REXCVAR_GET(ppc_scalar_flush_denormals);

  rex::Runtime runtime({});
  rex::RuntimeConfig config;
  config.tool_mode = true;
  CHECK(runtime.Setup(std::move(config)) == X_STATUS_SUCCESS);
  CHECK(REXCVAR_GET(ppc_scalar_flush_denormals) == flush_scalar);

  auto* dispatcher = runtime.function_dispatcher();
  CHECK(dispatcher->InitializeFunctionTable(kGuestEntry, 0x10000, kGuestEntry, 0x10000, true));
  CHECK(dispatcher->SetFunction(kGuestEntry, GuestEntry));
  CHECK(dispatcher->SetFunction(kStartupApc, StartupApc));
  CHECK(dispatcher->SetFunction(kOrdinaryCallback, OrdinaryCallback));
  CHECK(dispatcher->SetFunction(kInterruptCallback, InterruptCallback));

  std::atomic<uint32_t> native_reference{0};
  auto reference = rex::thread::Thread::Create({}, [&] {
    native_reference = rex::platform::FPSCRPlatform::getcsr();
  });
  WaitForThread(reference.get());

  auto guest = rex::system::object_ref<rex::system::XThread>(new rex::system::XThread(
      runtime.kernel_state(), 128 * 1024, 0, kGuestEntry, 0, rex::system::X_CREATE_SUSPENDED, true));
  CHECK(guest->Create() == X_STATUS_SUCCESS);
  guest->EnqueueApc(kStartupApc, 0, 0, 0);
  CHECK(guest->Resume() == X_STATUS_SUCCESS);
  WaitForThread(guest->thread());
  CHECK(apc_snapshot.order.load() == 1);
  CHECK(guest_snapshot.order.load() == 2);

  std::atomic<uint32_t> host_initial{0};
  std::atomic<uint64_t> ordinary_result{0};
  std::atomic<uint64_t> interrupt_result{0};
  auto host = rex::system::object_ref<rex::system::XHostThread>(
      new rex::system::XHostThread(runtime.kernel_state(), 128 * 1024, 0, [&] {
        host_initial = rex::platform::FPSCRPlatform::getcsr();
        auto* state = rex::runtime::ThreadState::Get();
        ordinary_result = dispatcher->Execute(state, kOrdinaryCallback, nullptr, 0);
        interrupt_result = dispatcher->ExecuteInterrupt(state, kInterruptCallback, nullptr, 0);
        return 0;
      }));
  CHECK(host->Create() == X_STATUS_SUCCESS);
  WaitForThread(host->thread());
  CHECK(ordinary_result.load() == 0x51);
  CHECK(interrupt_result.load() == 0x52);

  constexpr uint32_t control_mask = static_cast<uint32_t>(
      PPCFPSCRRegister::FlushMask | PPCFPSCRRegister::ExceptionMask | PPCFPSCRRegister::RoundMaskVal);
  CHECK((host_initial.load() & control_mask) == (native_reference.load() & control_mask));
  CHECK(CheckSnapshot("startup APC", apc_snapshot, flush_scalar, true));
  CHECK(CheckSnapshot("guest entry", guest_snapshot, flush_scalar, true));
  CHECK(CheckSnapshot("ordinary callback", ordinary_snapshot, flush_scalar));
  CHECK(CheckSnapshot("interrupt callback", interrupt_snapshot, flush_scalar));

  REXCVAR_SET(ppc_scalar_flush_denormals, !flush_scalar);
  Snapshot restart_snapshot;
  auto restart_host = rex::system::object_ref<rex::system::XHostThread>(
      new rex::system::XHostThread(runtime.kernel_state(), 128 * 1024, 0, [&] {
        restart_snapshot.Capture(rex::runtime::ThreadState::Get()->context()->fpscr);
        return 0;
      }));
  CHECK(restart_host->Create() == X_STATUS_SUCCESS);
  WaitForThread(restart_host->thread());
  REXCVAR_SET(ppc_scalar_flush_denormals, flush_scalar);
  CHECK(CheckSnapshot("restart-only policy", restart_snapshot, flush_scalar));
  std::printf("FPSCR thread startup and callbacks passed (scalar flush=%d)\n", int(flush_scalar));
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  return Run(argc, argv) ? EXIT_SUCCESS : EXIT_FAILURE;
}
