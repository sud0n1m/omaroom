#pragma once
#include "setting_service_interface.h"
namespace zc::detail {
// Linux None is an initialization sentinel, not a settable suppression level.
// Keep this seam testable without initializing or authenticating Zoom.
template<class Audio>
ZOOMSDK::SDKError apply_noise_preference(Audio* audio, int preference) {
  using namespace ZOOMSDK;
  if (!audio) return SDKERR_UNINITIALIZE;
  switch (preference) {
    case 0: return audio->EnableMicOriginalInput(true);
    case 1: return audio->SetSuppressBackgroundNoiseLevel(Suppress_BGNoise_Level_Auto);
    case 2: return audio->SetSuppressBackgroundNoiseLevel(Suppress_BGNoise_Level_Low);
    case 3: return audio->SetSuppressBackgroundNoiseLevel(Suppress_BGNoise_Level_Medium);
    case 4: return audio->SetSuppressBackgroundNoiseLevel(Suppress_BGNoise_Level_High);
    default: return SDKERR_INVALID_PARAMETER;
  }
}
}
