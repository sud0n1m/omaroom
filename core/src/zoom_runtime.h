#pragma once
#include <atomic>
#include <filesystem>
#include <string>
namespace zc::sdk_detail {
// Zoom owns process-global runtime state. Share the lease with auth-only probes.
inline std::atomic<bool> sdk_in_use{false};
// Validates the name, creates ~/.zoomsdk (0700) and returns ~/.zoomsdk/<name>.
std::filesystem::path prepare_sdk_data_dir(const std::string& name);
}
