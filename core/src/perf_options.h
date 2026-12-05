#pragma once
#include "zc/product_compat.h"
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace zc::detail {
// Read once on the SDK worker; invalid experiments never silently change policy.
template<class Log>
std::optional<int> perf_choice(const char* name, std::initializer_list<std::string_view> choices, Log log) {
  const char* value = zc::product_env(name);
  if (!value) return {};
  int index = 0;
  for (auto choice : choices) {
    if (choice == value) { log(std::string(name)+"="+value); return index; }
    ++index;
  }
  log(std::string(name)+" invalid; retaining SDK setting");
  return {};
}
}
