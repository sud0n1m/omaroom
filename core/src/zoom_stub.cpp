#include "zc/auth.h"
namespace zc {
std::unique_ptr<Client> make_zoom_client(const SdkCredentials&) { return nullptr; }
std::unique_ptr<Client> make_zoom_client(const SdkCredentials&, const ZoomClientOptions&) { return nullptr; }
SdkAuthResult authenticate_sdk(const SdkCredentials&, int, const ZoomClientOptions&) {
  return {false,0,-1,"Zoom SDK unavailable in this build"};
}
}
