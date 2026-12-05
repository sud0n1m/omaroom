#include "zc/product_compat.h"
#include "../src/zoom_runtime.h"
#include <cassert>
#include <fstream>
#include <unistd.h>

int main() {
  char pattern[] = "/tmp/omaroom-compat-XXXXXX";
  const std::filesystem::path root = mkdtemp(pattern);
  assert(!root.empty());
  const auto legacyName = "OMAZOOM_COMPAT_TEST";
  unsetenv("OMAROOM_COMPAT_TEST");
  setenv(legacyName, "old", 1);
  assert(std::string(zc::product_env("OMAROOM_COMPAT_TEST")) == "old");
  setenv("OMAROOM_COMPAT_TEST", "new", 1);
  assert(std::string(zc::product_env("OMAROOM_COMPAT_TEST")) == "new");
  setenv("OMAROOM_COMPAT_TEST", "", 1);
  assert(std::string(zc::product_env("OMAROOM_COMPAT_TEST")).empty());
  std::filesystem::create_directories(root / "omazoom/logs");
  std::ofstream(root / "omazoom/logs/keep") << "sentinel";
  assert(zc::migrate_product_dir(root));
  assert(std::filesystem::exists(root / "omaroom/logs/keep"));
  assert(!std::filesystem::exists(root / "omazoom"));
  assert(!zc::migrate_product_dir(root));
  std::filesystem::create_directories(root / "omazoom");
  assert(!zc::migrate_product_dir(root));
  assert(std::filesystem::exists(root / "omazoom"));
  assert(zc::product_config(root, "oauth.json") == root / ".config/omaroom/oauth.json");
  std::filesystem::create_directories(root / ".config/zoom-client");
  std::ofstream(root / ".config/zoom-client/oauth.json") << "legacy";
  assert(zc::product_config(root, "oauth.json") == root / ".config/zoom-client/oauth.json");
  std::filesystem::create_directories(root / ".config/omaroom");
  std::ofstream(root / ".config/omaroom/oauth.json") << "preferred";
  assert(zc::product_config(root, "oauth.json") == root / ".config/omaroom/oauth.json");
  std::filesystem::create_directories(root / ".zoomsdk/omazoom");
  setenv("HOME", root.c_str(), 1); // Child process only; no live data access.
  assert(zc::sdk_detail::prepare_sdk_data_dir("omaroom") == root / ".zoomsdk/omaroom");
  assert(!std::filesystem::exists(root / ".zoomsdk/omazoom"));
  std::filesystem::remove_all(root);
}
