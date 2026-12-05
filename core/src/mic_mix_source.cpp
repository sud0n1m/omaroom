#include "mic_mix_source.h"
namespace zc::detail {
void MicMixSource::microphone(const std::string& id,const std::string& name) {
  const auto now=std::chrono::steady_clock::now();
  if (id==mic_id_ && (mic_.error().empty() || now<next_retry_)) return;
  mic_id_=id; started_=now; next_retry_=now+std::chrono::seconds(2);
  if (id.empty()) { mic_.stop(); return; }
  mic_.start(id,name,true);
}
void MicMixSource::render(uint64_t first,AudioBlock& pcm) {
  ShareAudioBlock apps{};
  if (music_) {
    if (test_tone_) {
      AudioBlock tone; tone_->render(first,tone);
      for (size_t i=0;i<tone.size();++i) apps[2*i]=apps[2*i+1]=tone[i];
    } else apps=apps_.read();
  }
  pcm=mix_microphone_apps(mic_.read_pcm(),apps);
  double energy=0; for (auto s:pcm) energy+=double(s)*s;
  level_=share_meter(energy,pcm.size());
}
std::string MicMixSource::error() const {
  if (mic_id_.empty()) return "Microphone isn't reaching the mix: no selected device";
  if (!mic_.error().empty()) return "Microphone isn't reaching the mix: "+mic_.error();
  if (!mic_.has_audio() && std::chrono::steady_clock::now()-started_>std::chrono::seconds(1))
    return "Microphone isn't reaching the mix: no PipeWire PCM";
  if (music_ && !test_tone_) {
    const auto state=apps_.state();
    if (!state.error.empty()) return "App sound isn't reaching the mix: "+state.error;
  }
  return {};
}
}
