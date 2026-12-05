#pragma once
#include "zc/audio_source.h"
#include "setting_service_interface.h"
#include <functional>
#include <memory>
#include <string>
namespace zc::detail {
// SDK callback state and sender ownership are confined to the implementation.
class VirtualAudioMic {
 public:
  explicit VirtualAudioMic(std::function<void(std::string)> diagnostic);
  ~VirtualAudioMic();
  void source(std::shared_ptr<AudioSource> source);
  void attach(ZOOM_SDK_NAMESPACE::IAudioSettingContext* settings=nullptr, bool configure=true);
  void tick();
  bool started() const;
  bool sending() const;
  std::string error() const;
  void stop(); // drain sends and detach before SDK cleanup; retain source for rejoin
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
