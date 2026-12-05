#include "zc/auth.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <unistd.h>
int main() {
  std::ifstream fixture(ZC_JWT_VECTOR); std::string expected; std::getline(fixture,expected);
  if (zc::sign_sdk_jwt({"test-client","test-secret"},"123456789",0,1700000000,1700007200)!=expected) return 1;
  std::ifstream native_fixture(ZC_NATIVE_JWT_VECTOR); std::string native_expected; std::getline(native_fixture,native_expected);
  if (zc::sign_sdk_jwt({"test-client","test-secret"},"",0,1700000000,1700007200)!=native_expected) return 8;
  try { zc::sign_sdk_jwt({"x","y"},"1",0,0,1799); return 2; } catch (const std::invalid_argument&) {}
  try { zc::sign_sdk_jwt({"x","y"},"1",2,0,1800); return 3; } catch (const std::invalid_argument&) {}
  unsetenv("ZC_CLIENT_ID"); unsetenv("ZC_CLIENT_SECRET"); unsetenv("ZC_OAUTH_CLIENT_ID");
  auto path = std::filesystem::temp_directory_path()/("zc-auth-test-"+std::to_string(getpid())+".toml");
  { std::ofstream f(path); f << "oauth_client_id = 'public-file-id'\nclient_id = 'file-id' # comment\nclient_secret = \"a#b\\\"c\"\n"; }
  auto c = zc::load_credentials(path);
  if (c.oauth_client_id!="public-file-id" || c.client_id!="file-id" || c.client_secret!="a#b\"c") return 4;
  setenv("ZC_OAUTH_CLIENT_ID","public-env-id",1);
  setenv("ZC_CLIENT_ID","env-id",1); c = zc::load_credentials(path);
  if (c.oauth_client_id!="public-env-id" || c.client_id!="env-id" || c.client_secret!="a#b\"c") return 5;
  setenv("ZC_CLIENT_SECRET","env-secret",1); std::filesystem::remove(path);
  c = zc::load_credentials(path); if (c.client_secret!="env-secret") return 6;
  unsetenv("ZC_CLIENT_ID"); unsetenv("ZC_CLIENT_SECRET"); unsetenv("ZC_OAUTH_CLIENT_ID");
  try { zc::load_credentials(path); return 7; } catch (const std::runtime_error&) {}
  std::cout << "Python HS256 vector, invalid inputs, TOML, environment overrides and missing credentials passed\n";
}
