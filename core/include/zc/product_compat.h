#pragma once
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace zc {
// One-release compatibility. Never print environment values (possibly secrets).
inline const char* product_env(const char* name) {
  if (const auto* value = std::getenv(name)) return value;
  if (!std::string_view(name).starts_with("OMAROOM_")) return nullptr;
  const auto legacy = std::string("OMAZOOM_") + (name + 8);
  const auto* value = std::getenv(legacy.c_str());
  static std::atomic_flag warned = ATOMIC_FLAG_INIT;
  if (value && !warned.test_and_set())
    std::fputs("[compat] OMAZOOM_* environment names are deprecated; use OMAROOM_* (legacy fallback for one release)\n", stderr);
  return value;
}

// Use rename(2), never copy or merge an existing destination.
inline bool migrate_product_dir(const std::filesystem::path& parent) {
  const auto old = parent / "omazoom", current = parent / "omaroom";
  if (std::filesystem::exists(current) || !std::filesystem::exists(old)) return false;
  std::filesystem::rename(old, current);
  std::fputs("[migration] Moved legacy omazoom directory to omaroom\n", stderr);
  return true;
}

inline std::filesystem::path product_config(const std::filesystem::path& home, const char* file) {
  const auto preferred = home / ".config/omaroom" / file;
  const auto legacy = home / ".config/zoom-client" / file;
  return !std::filesystem::exists(preferred) && std::filesystem::exists(legacy) ? legacy : preferred;
}
} // namespace zc
