#include <bit>
#include <cstdint>
#include <cstdio>

#include <rex/ppc/context.h>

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

class RestoreHostFpscr {
 public:
  RestoreHostFpscr() : value_(rex::platform::FPSCRPlatform::getcsr()) {}
  ~RestoreHostFpscr() { rex::platform::FPSCRPlatform::setcsr(value_); }

 private:
  uint32_t value_;
};

uint32_t RoundTripFloat(uint32_t bits) {
  volatile float input = std::bit_cast<float>(bits);
  volatile double extended = static_cast<double>(input);
  volatile float stored = static_cast<float>(extended);
  return std::bit_cast<uint32_t>(static_cast<float>(stored));
}

}  // namespace

int main() {
  RestoreHostFpscr restore;
  PPCFPSCRRegister fpscr{};
  rex::platform::FPSCRPlatform::setcsr(rex::platform::FPSCRPlatform::getcsr() |
                                       PPCFPSCRRegister::FlushMask);
  fpscr.InitHost();

  constexpr uint32_t kGraphRadiusInput = 0x00007041;
  CHECK(RoundTripFloat(kGraphRadiusInput) == kGraphRadiusInput);
  CHECK(std::bit_cast<float>(std::byteswap(RoundTripFloat(kGraphRadiusInput))) == 15.0f);
  CHECK(RoundTripFloat(0x00000001) == 0x00000001);
  CHECK(RoundTripFloat(0x007FFFFF) == 0x007FFFFF);
  CHECK(RoundTripFloat(0x80007041) == 0x80007041);
  CHECK(RoundTripFloat(0x3F800000) == 0x3F800000);
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == 0);
  CHECK((fpscr.vmx_csr & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);

  fpscr.enableFlushModeUnconditional();
  CHECK((fpscr.getcsr() & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  fpscr.loadFromHost();
  CHECK((fpscr.getcsr() & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  fpscr.disableFlushModeUnconditional();
  CHECK((fpscr.getcsr() & PPCFPSCRRegister::FlushMask) == 0);
  CHECK(RoundTripFloat(kGraphRadiusInput) == kGraphRadiusInput);

  fpscr.storeFromGuest(rex::ppc::kRoundTowardZero);
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == 0);
  CHECK(RoundTripFloat(kGraphRadiusInput) == kGraphRadiusInput);
  CHECK(fpscr.loadFromHost() == rex::ppc::kRoundTowardZero);
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == 0);
  CHECK(RoundTripFloat(kGraphRadiusInput) == kGraphRadiusInput);

  fpscr.InitHost(true);
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  CHECK(RoundTripFloat(kGraphRadiusInput) == 0);
  fpscr.storeFromGuest(rex::ppc::kRoundTowardZero);
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  fpscr.loadFromHost();
  CHECK((fpscr.fpu_csr & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  fpscr.enableFlushModeUnconditional();
  fpscr.disableFlushModeUnconditional();
  CHECK((fpscr.getcsr() & PPCFPSCRRegister::FlushMask) == PPCFPSCRRegister::FlushMask);
  return 0;
}
