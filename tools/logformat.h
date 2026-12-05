#pragma once
#include <regex>
#include <string>
#ifdef ZC_LOG_HAS_SDK
#include <zoom_sdk.h>
#endif
namespace zc_log {
inline std::string redact(std::string text) {
  // Defense in depth; callers must still withhold unlabelled credentials/chat.
  static const std::regex secret(R"re((\b(?:pwd|passcode|password|access_token|refresh_token|id_token|client_secret|sdk_secret|token|zak)\b["']?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s&,;]+))re", std::regex::icase);
  static const std::regex bearer(R"(Bearer\s+[^\s,;]+)", std::regex::icase);
  text = std::regex_replace(text, secret, "$1[redacted]");
  text = std::regex_replace(text, bearer, "Bearer [redacted]");
  for (auto& c : text) if (c == '\n' || c == '\r') c = ' ';
  return text;
}
inline std::string sdk_version() {
#ifdef ZC_LOG_HAS_SDK
  const auto* version = ZOOMSDK::GetSDKVersion();
  return version ? version : "unknown";
#else
  return "unavailable";
#endif
}
inline std::string metadata(bool fake, const std::string& theme) {
  return std::string("version=\"") + ZC_LOG_VERSION + "\" sdk=\"" +
      (fake ? "unused" : sdk_version()) + "\" theme=\"" + theme +
      "\" backend=" + (fake ? "fake" : "sdk");
}
}
