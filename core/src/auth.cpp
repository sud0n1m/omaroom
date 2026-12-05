#include "zc/product_compat.h"
#include "zc/auth.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace zc {
namespace {
std::string json(const std::string& value) {
  constexpr char hex[] = "0123456789abcdef";
  std::string out = "\"";
  for (unsigned char ch : value) {
    if (ch == '"' || ch == '\\') { out += '\\'; out += ch; }
    else if (ch < 32) { out += "\\u00"; out += hex[ch>>4]; out += hex[ch&15]; }
    else out += ch;
  }
  return out + '"';
}
std::string base64(const unsigned char* bytes, size_t length) {
  std::string out(4*((length+2)/3), '\0');
  EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), bytes, static_cast<int>(length));
  while (!out.empty() && out.back() == '=') out.pop_back();
  std::replace(out.begin(), out.end(), '+', '-'); std::replace(out.begin(), out.end(), '/', '_');
  return out;
}
std::string base64(const std::string& s) { return base64(reinterpret_cast<const unsigned char*>(s.data()), s.size()); }
std::string_view trim(std::string_view s) {
  auto first = s.find_first_not_of(" \t\r\n");
  return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(" \t\r\n")-first+1);
}
std::string toml_string(std::string_view value) {
  value = trim(value);
  if (value.size()<2 || (value[0]!='"' && value[0]!='\'')) throw std::runtime_error("Credential values must be quoted strings");
  const char quote = value[0]; std::string out; size_t i = 1;
  for (; i<value.size(); ++i) {
    char ch = value[i];
    if (ch == quote) break;
    if (ch == '\\' && quote == '"') {
      if (++i == value.size()) throw std::runtime_error("Invalid credential string escape");
      ch = value[i];
      switch (ch) {
        case 'n': ch='\n'; break; case 'r': ch='\r'; break; case 't': ch='\t'; break;
        case '\\': case '"': break;
        default: throw std::runtime_error("Unsupported credential string escape");
      }
    }
    out += ch;
  }
  if (i==value.size()) throw std::runtime_error("Unterminated credential string");
  auto suffix = trim(value.substr(i+1));
  if (!suffix.empty() && suffix.front()!='#') throw std::runtime_error("Invalid credential string suffix");
  return out;
}
}
SdkCredentials load_credentials(const std::filesystem::path& supplied) {
  const char* id = std::getenv("ZC_CLIENT_ID"); const char* secret = std::getenv("ZC_CLIENT_SECRET");
  const char* oauth_id = std::getenv("ZC_OAUTH_CLIENT_ID");
  SdkCredentials c;
  if (!id || !secret || !oauth_id) {
    auto path = supplied;
    if (path.empty()) {
      const char* home = std::getenv("HOME");
      if (!home || !*home) throw std::runtime_error("HOME is unavailable for credential lookup");
      path = zc::product_config(home, "credentials.toml");
    }
    std::ifstream input(path);
    if (!input && std::filesystem::exists(path)) throw std::runtime_error("Cannot read credentials file");
    std::string line; bool seen_id = false, seen_secret = false, seen_oauth_id = false;
    while (std::getline(input, line)) {
      auto s = trim(line); if (s.empty() || s[0]=='#') continue;
      auto eq = s.find('=');
      if (eq==s.npos) throw std::runtime_error("Invalid credentials file: expected key = quoted value");
      auto key = trim(s.substr(0,eq));
      if (key=="client_id") {
        if (seen_id) throw std::runtime_error("Duplicate client_id in credentials file");
        seen_id = true; c.client_id = toml_string(s.substr(eq+1));
      } else if (key=="client_secret") {
        if (seen_secret) throw std::runtime_error("Duplicate client_secret in credentials file");
        seen_secret = true; c.client_secret = toml_string(s.substr(eq+1));
      } else if (key=="oauth_client_id") {
        if (seen_oauth_id) throw std::runtime_error("Duplicate oauth_client_id in credentials file");
        seen_oauth_id=true; c.oauth_client_id=toml_string(s.substr(eq+1));
      } else throw std::runtime_error("Unknown key in credentials file");
    }
    if (input.bad()) throw std::runtime_error("Cannot read credentials file");
  }
  if (id) c.client_id = id;
  if (secret) c.client_secret = secret;
  if (oauth_id) c.oauth_client_id = oauth_id;
  if (c.client_id.empty() || c.client_secret.empty()) throw std::runtime_error("Set ZC_CLIENT_ID/ZC_CLIENT_SECRET or credentials.toml client_id/client_secret");
  return c;
}
std::string sign_sdk_jwt(const SdkCredentials& c, const std::string& meeting, int role, int64_t iat, int64_t exp) {
  if (c.client_id.empty() || c.client_secret.empty() || c.client_id.size()>4096 || c.client_secret.size()>4096)
    throw std::invalid_argument("Invalid SDK credentials");
  if (meeting.size()>20 || meeting.find_first_not_of("0123456789")!=meeting.npos || (role!=0 && role!=1))
    throw std::invalid_argument("Invalid meeting number or role");
  if (iat<0 || iat>std::numeric_limits<int64_t>::max()-172800 || exp<iat+1800 || exp>iat+172800)
    throw std::invalid_argument("JWT lifetime must be 1800 through 172800 seconds");
  const auto meeting_claims = meeting.empty() ? std::string{} : ",\"mn\":"+json(meeting)+",\"role\":"+std::to_string(role);
  std::string payload = "{\"appKey\":"+json(c.client_id)+",\"sdkKey\":"+json(c.client_id)+meeting_claims+",\"iat\":"+std::to_string(iat)+",\"exp\":"+std::to_string(exp)+",\"tokenExp\":"+std::to_string(exp)+"}";
  auto content = base64("{\"alg\":\"HS256\",\"typ\":\"JWT\"}")+"."+base64(payload);
  unsigned char digest[EVP_MAX_MD_SIZE]; unsigned int size = 0;
  if (!HMAC(EVP_sha256(), c.client_secret.data(), static_cast<int>(c.client_secret.size()),
       reinterpret_cast<const unsigned char*>(content.data()), content.size(), digest, &size))
    throw std::runtime_error("SDK JWT signing failed");
  return content+"."+base64(digest,size);
}
}
