#pragma once
#include "setting_service_interface.h"
#include <string>
namespace zc::detail {
// Settings are applied only to the explicitly requested diagnostic source.
// Template seam tests ordering/failures without initializing the proprietary SDK.
template<class Settings,class Log>
ZOOM_SDK_NAMESPACE::SDKError configure_virtual_mic(Settings* settings,Log log) {
  using namespace ZOOM_SDK_NAMESPACE;
  if (!settings) { log("virtual mic audio settings unavailable"); return SDKERR_UNINITIALIZE; }
  SDKError first=SDKERR_SUCCESS;
  auto result=[&](const char* call,SDKError code) {
    log(std::string("virtual mic ")+call+" SDKError="+std::to_string(code));
    if (first==SDKERR_SUCCESS && code!=SDKERR_SUCCESS) first=code;
    return code==SDKERR_SUCCESS;
  };
  // None is initialization-only. Original input below is the supported bypass.
  result("EnableAutoAdjustMic(false)",settings->EnableAutoAdjustMic(false));
  if (result("EnableMicOriginalInput(true)",settings->EnableMicOriginalInput(true)))
    result("DisableEchoCancellation(true)",settings->DisableEchoCancellation(true));
  else log("virtual mic DisableEchoCancellation skipped: original input unavailable");
  return first;
}
}
