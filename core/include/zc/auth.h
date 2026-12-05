#pragma once
#include "zc/client.h"
#include <filesystem>
namespace zc {
// Environment overrides each file field. Empty path uses ~/.config/omaroom/credentials.toml (legacy zoom-client fallback).
// Throws std::runtime_error for missing/malformed credentials; never includes values.
SdkCredentials load_credentials(const std::filesystem::path& path = {});
// Empty meeting omits native-optional mn/role for standalone SDK authentication.
// Deterministic HS256 signer. Times are Unix seconds; lifetime must be 1800..172800.
std::string sign_sdk_jwt(const SdkCredentials& credentials, const std::string& meeting,
                         int role, int64_t issued_at, int64_t expires_at);

struct SdkAuthResult {
  bool success = false;
  int sdk_error = 0;
  int auth_result = -1;  // -1 means no authentication callback was received.
  std::string detail;
};
// Blocking diagnostic; initializes/authenticates/cleans up, never creates or joins
// a meeting. Requires no other SDK client in this process. timeout_seconds > 0.
SdkAuthResult authenticate_sdk(const SdkCredentials& credentials, int timeout_seconds = 30,
                               const ZoomClientOptions& options = {});
}
