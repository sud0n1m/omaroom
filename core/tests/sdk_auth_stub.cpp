// Keep launch tests offline while exercising real InitSDK, meeting/settings
// services and CleanUPSDK. Only authentication is replaced at link time.
#include "zoom_sdk.h"
#include "auth_service_interface.h"
using namespace ZOOM_SDK_NAMESPACE;
namespace {
class OfflineAuth final : public IAuthService {
 public:
  IAuthServiceEvent* events = nullptr;
  SDKError SetEvent(IAuthServiceEvent* value) override { events=value; return SDKERR_SUCCESS; }
  SDKError SDKAuth(AuthContext&) override {
    if (events) events->onAuthenticationReturn(AUTHRET_JWTTOKENWRONG);
    return SDKERR_SUCCESS;
  }
  AuthResult GetAuthResult() override { return AUTHRET_JWTTOKENWRONG; }
  const zchar_t* GetSDKIdentity() override { return nullptr; }
  const zchar_t* GenerateSSOLoginWebURL(const zchar_t*) override { return nullptr; }
  SDKError SSOLoginWithWebUriProtocol(const zchar_t*) override { return SDKERR_WRONG_USAGE; }
  SDKError LogOut() override { return SDKERR_WRONG_USAGE; }
  IAccountInfo* GetAccountInfo() override { return nullptr; }
  LOGINSTATUS GetLoginStatus() override { return LOGIN_IDLE; }

};
}
extern "C" SDKError __wrap_CreateAuthService(IAuthService** auth) {
  *auth=new OfflineAuth; return SDKERR_SUCCESS;
}
extern "C" SDKError __wrap_DestroyAuthService(IAuthService* auth) {
  delete static_cast<OfflineAuth*>(auth); return SDKERR_SUCCESS;
}
