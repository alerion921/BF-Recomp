
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "bfbc2_settings_access.h"

#include <rex/logging/log_category.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/guest_memory.h>
#include <rex/ppc/call.h>

namespace {

    uint32_t WriteName(PPCRegister& stack,
        PPCRegister& source,
        bool profile) {
        const auto name = bfbc2::ReadSetting<std::string>(
            "bfbc2.user_profile_name", "");

        auto* mem = REX_GUEST_MEMORY();

        if (name.empty() || !mem)
            return 0;

        const uint32_t size =
            static_cast<uint32_t>(
                std::min<size_t>(15, name.size()));

        const uint32_t temp = stack.u32 + 80;

        auto writable = mem->GetWritableSpan(temp, 24);

        if (!writable)
            return 0;

        auto* bytes = writable->data();

        if (profile) {
            if (!source.u32)
                return 0;

            auto original =
                mem->GetReadOnlySpan(source.u32, 8);

            if (!original)
                return 0;

            std::memcpy(bytes, original->data(), 8);
        }
        else {
            rex::be_u32 begin = temp + 8;
            rex::be_u32 end = temp + 8 + size;

            std::memcpy(bytes, &begin, 4);
            std::memcpy(bytes + 4, &end, 4);
        }

        std::memset(bytes + 8, 0, 16);
        std::memcpy(bytes + 8, name.data(), size);

        source.u64 = temp;

        return size;
    }

}  // namespace

void Bfbc2ConnectName(PPCRegister& string,
    PPCContext& ctx) {
    PPCRegister stack = ctx.r1;
    stack.u64 += rex::ppc::kRedZone;

    if (const auto size =
        WriteName(stack, string, false)) {
        REXLOG_INFO(
            "[Online] Sending launcher profile name ({} bytes)",
            size);
    }
}

void Bfbc2ConnectProfile(PPCRegister& profile,
    PPCContext& ctx) {
    PPCRegister stack = ctx.r1;
    stack.u64 += rex::ppc::kRedZone;

    WriteName(stack, profile, true);
}
