#include "zc/auth.h"
#include "zoom_runtime.h"
#include "zoom_sdk.h"
#include "auth_service_interface.h"
#include <glib.h>
#include <atomic>
#include <chrono>
#include <thread>

namespace zc {
namespace {
using namespace ZOOM_SDK_NAMESPACE;
class AuthProbe final : public IAuthServiceEvent {
 public:
  std::atomic<int> result{-1};
  void onAuthenticationReturn(AuthResult value) override { result = static_cast<int>(value); }
  void onLoginReturnWithReason(LOGINSTATUS, IAccountInfo*, LoginFailReason) override {}
  void onLogout() override {}
  void onZoomIdentityExpired() override {}
  void onZoomAuthIdentityExpired() override {}
};
struct Runtime {
  AuthProbe observer;  // Must outlive DestroyAuthService/CleanUPSDK callbacks.
  IAuthService* auth = nullptr;
  bool initialized = false;
  ~Runtime() {
    if (auth) { auth->SetEvent(nullptr); DestroyAuthService(auth); }
    if (initialized) CleanUPSDK();
    sdk_detail::sdk_in_use = false;
  }
};
}
SdkAuthResult authenticate_sdk(const SdkCredentials& credentials, int timeout_seconds, const ZoomClientOptions& options) {
  if (timeout_seconds<=0) return {false,0,-1,"Invalid authentication timeout"};
  if (sdk_detail::sdk_in_use.exchange(true)) return {false,0,-1,"SDK runtime is already in use"};
  Runtime runtime;
  const auto iat = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()-30;
  // Native SDK auth needs no meeting number or role and has no meeting side effect.
  const auto jwt = sign_sdk_jwt(credentials,"",0,iat,iat+7200);
  InitParam init{};
  init.strWebDomain = "https://zoom.us"; init.strSupportUrl = "https://zoom.us";
  init.emLanguageID = LANGUAGE_English;
  init.enableLogByDefault = false; init.enableGenerateDump = false;
  if (!options.sdk_data_dir.empty()) {
    try { sdk_detail::prepare_sdk_data_dir(options.sdk_data_dir); }
    catch (const std::exception& e) { return {false,0,-1,e.what()}; }
    init.obConfigOpts.sdkPathPostfix = options.sdk_data_dir.c_str();
  }
  auto rc = InitSDK(init);
  if (rc!=SDKERR_SUCCESS) return {false,static_cast<int>(rc),-1,"InitSDK failed"};
  runtime.initialized = true;
  rc = CreateAuthService(&runtime.auth);
  if (rc!=SDKERR_SUCCESS) return {false,static_cast<int>(rc),-1,"CreateAuthService failed"};
  rc = runtime.auth->SetEvent(&runtime.observer);
  if (rc!=SDKERR_SUCCESS) return {false,static_cast<int>(rc),-1,"Auth SetEvent failed"};
  AuthContext context{}; context.jwt_token = jwt.c_str();
  rc = runtime.auth->SDKAuth(context);
  if (rc!=SDKERR_SUCCESS) return {false,static_cast<int>(rc),-1,"SDKAuth submission failed"};
  const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(timeout_seconds);
  while (runtime.observer.result<0 && std::chrono::steady_clock::now()<deadline) {
    for (int i=0;i<32 && g_main_context_pending(nullptr);++i) g_main_context_iteration(nullptr,FALSE);
    if (runtime.observer.result<0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const int result = runtime.observer.result;
  if (result<0) return {false,0,-1,"Authentication timed out"};
  const bool success = result==static_cast<int>(AUTHRET_SUCCESS);
  return {success,0,result,success?"AUTHRET_SUCCESS":"SDK authentication rejected"};
}
}
