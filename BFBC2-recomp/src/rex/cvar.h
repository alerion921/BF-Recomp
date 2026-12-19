#pragma once
#include <rex/setting.h>
#include <rex/settings_registry.h>
#include <functional>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace rex::cvar {
enum class Lifecycle { kHotReload, kInitOnly, kRequiresRestart };
enum class FlagType { Value, Command };
struct FlagEntry {
  FlagType type = FlagType::Value;
  Lifecycle lifecycle = Lifecycle::kHotReload;
  std::function<std::string()> getter;
};
inline std::string Canonical(std::string_view n) {
  if (n.starts_with("keybind_") || n == "mnk_mode" || n == "mnk_sensitivity")
    return "hid." + std::string(n);
  if (n == "audio_mute") return "apu.mute";
  if (n == "present_dither" || n == "present_letterbox" || n == "readback_resolve")
    return "gpu.xenos." + std::string(n);
  if (n == "d3d12_submit_on_primary_buffer_end") return "gpu.d3d12.submit_on_primary_buffer_end";
  if (n == "user_language") return "kernel.user_language";
  if (n == "gpu_backend") return "gpu.driver";
  if (n == "vsync") return "gpu.vsync";
  if (n == "resolution_scale") return "gpu.resolution_scale_x";
  if (n == "anisotropic_override") return "gpu.anisotropic_override";
  if (n == "async_shader_compilation") return "gpu.xenos.async_shader_compilation";
  if (n == "vulkan_pipeline_creation_threads") return "gpu.vulkan.pipeline_creation_threads";
  return std::string(n);
}
inline SettingBase* Find(std::string_view n) {
  auto custom = REX_SETTINGS().Find("bfbc2." + std::string(n));
  if (custom) return *custom;
  auto found = REX_SETTINGS().Find(Canonical(n));
  return found ? *found : nullptr;
}
template<class T> T Query(std::string_view n) {
  auto* s = Find(n);
  if (s && s->GetType() == detail::TypeOf<T>()) return static_cast<Setting<T>*>(s)->Get();
  return T{};
}
inline std::string GetFlagByName(std::string_view n) { auto* s = Find(n); return s ? s->GetText() : std::string{}; }
inline bool HasNonDefaultValue(std::string_view n) { auto* s = Find(n); return s && s->GetText() != s->GetDefaultText(); }
inline bool SetFlagByName(std::string_view n, std::string_view v) { auto* s = Find(n); return s && bool(s->SetText(SettingLayer::kRuntime,v)); }
inline const FlagEntry* GetFlagInfo(std::string_view n) {
  auto* s = Find(n); if (!s) return nullptr;
  thread_local FlagEntry e;
  auto mode = s->GetConstraints().mode;
  e.lifecycle = mode == SettingMode::kNormal ? Lifecycle::kHotReload : mode == SettingMode::kRequiresRestart ? Lifecycle::kRequiresRestart : Lifecycle::kInitOnly;
  e.getter = [s]{ return s->GetText(); }; return &e;
}
inline bool SaveConfigValues(const std::filesystem::path& p, std::initializer_list<std::string_view>) { return bool(REX_SETTINGS().Save(p)); }
template<class T> struct Definition {
  std::string name, help; T value; std::optional<Range> limits; SettingMode mode = SettingMode::kNormal;
  Definition(const char* n,T v,const char* h):name(n),help(h),value(std::move(v)){}
  Definition& range(double lo,double hi) { limits=Range{lo,hi}; return *this; }
  Definition& lifecycle(Lifecycle l) { mode=l==Lifecycle::kInitOnly?SettingMode::kInitOnly:l==Lifecycle::kRequiresRestart?SettingMode::kRequiresRestart:SettingMode::kNormal; return *this; }
};
template<class T> struct Registered {
  Registered(const Definition<T>& d) {
    // Process lifetime: registry retains these owners and settings.
    auto owner=std::make_unique<SettingOwner>("bfbc2");
    auto setting=d.limits ? std::make_unique<Setting<T>>(owner.get(),d.name,d.value,d.help,*d.limits,d.mode) : std::make_unique<Setting<T>>(owner.get(),d.name,d.value,d.help,d.mode);
    if (!REX_SETTINGS().Register(*owner)) throw std::runtime_error("Cannot register BFBC2 setting: "+d.name);
    REX_SETTINGS().AddAlias(d.name,setting->GetName());
    setting.release(); owner.release();
  }
};
}
#define BFBC2_CVAR_DEFINE(T,n,v,c,h) using bfbc2_cvar_type_##n = T; static const ::rex::cvar::Registered<T> bfbc2_cvar_reg_##n = ::rex::cvar::Definition<T>(#n,v,h)
#define REXCVAR_DEFINE_BOOL(n,v,c,h) BFBC2_CVAR_DEFINE(bool,n,v,c,h)
#define REXCVAR_DEFINE_INT32(n,v,c,h) BFBC2_CVAR_DEFINE(int32_t,n,v,c,h)
#define REXCVAR_DEFINE_UINT32(n,v,c,h) BFBC2_CVAR_DEFINE(uint32_t,n,v,c,h)
#define REXCVAR_DEFINE_DOUBLE(n,v,c,h) BFBC2_CVAR_DEFINE(double,n,v,c,h)
#define REXCVAR_DEFINE_STRING(n,v,c,h) BFBC2_CVAR_DEFINE(std::string,n,v,c,h)
#define REXCVAR_DECLARE(T,n) using bfbc2_cvar_type_##n = T
#define REXCVAR_GET(n) ::rex::cvar::Query<bfbc2_cvar_type_##n>(#n)
using bfbc2_cvar_type_trace_gpu_prefix = std::string;
