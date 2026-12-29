#pragma once
#include <rex/setting.h>
#include <rex/settings_registry.h>

namespace bfbc2 {
template <typename T>
T ReadSetting(std::string_view name, T fallback) {
  auto found = REX_SETTINGS().Find(name);
  if (!found || (*found)->GetType() != rex::detail::TypeOf<T>()) return fallback;
  return static_cast<rex::Setting<T>*>(*found)->Get();
}
}
