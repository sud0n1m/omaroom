#include "zc/product_compat.h"
#include "zc/client.h"
#include "zoom_runtime.h"

#include <cstdlib>
#include <filesystem>
#include <pwd.h>
#include <stdexcept>
#include <unistd.h>

namespace zc {
void validate_sdk_data_dir(const std::string& name) {
  // The SDK lower-cases the postfix; accept only names it keeps unchanged.
  if (name.empty() || name.size() > 32 || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != name.npos)
    throw std::invalid_argument("SDK data dir must be 1..32 characters of [a-z0-9_-]");
}
namespace sdk_detail {
std::filesystem::path prepare_sdk_data_dir(const std::string& name) {
  validate_sdk_data_dir(name);
  const char* home = std::getenv("HOME");
  if (!home || !*home) { const passwd* pw = getpwuid(getuid()); home = pw ? pw->pw_dir : nullptr; }
  if (!home || !*home) throw std::runtime_error("Cannot locate the home directory for SDK data");
  // Linux SDK 7.1.5 maps sdkPathPostfix to ~/.zoomsdk/<name>/ but creates only
  // the last component, so the parent must exist or data silently goes nowhere.
  const auto parent = std::filesystem::path(home) / ".zoomsdk";
  if (name == "omaroom") zc::migrate_product_dir(parent);
  std::filesystem::create_directories(parent);
  std::filesystem::permissions(parent, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
  return parent / name;
}
}  // namespace sdk_detail
}  // namespace zc
