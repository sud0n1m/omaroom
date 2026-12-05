#pragma once
#include "zoom_sdk_def.h"
#include <string>
namespace zc::detail {
// Linux 7.1.5 hides this API behind WIN32. Never invent a vtable slot or call a
// nonexistent symbol. New SDK headers can expose it without changing the probe.
template<class Share,class Log>
ZOOM_SDK_NAMESPACE::SDKError start_computer_audio_probe(Share* share,Log log) {
  if constexpr (requires { share->StartSharePureComputerAudio(); }) {
    const auto result=share->StartSharePureComputerAudio();
    log("StartSharePureComputerAudio SDKError="+std::to_string(result)); return result;
  } else {
    log("StartSharePureComputerAudio unavailable in Linux headers (WIN32-only); local SDKError="+
      std::to_string(ZOOM_SDK_NAMESPACE::SDKERR_NO_IMPL));
    return ZOOM_SDK_NAMESPACE::SDKERR_NO_IMPL;
  }
}
}
