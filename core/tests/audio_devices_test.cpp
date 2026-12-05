// Audio device choice: SDK list normalization, PipeWire default mapping,
// queued/persisted preferences and the speaker test contract (fake client).
#include "zc/client.h"
#include "audio_device_list.h"
#include "pipewire_audio.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

using zc::AudioDevice;
namespace {
// Representative Linux SDK audio device enumeration.
std::vector<AudioDevice> logged_mics() {
  return {{"alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo","OBSBOT Meet 2 Analog Stereo",false},
          {"wavexlr-source","Elgato Wave XLR Mono",true},
          {"alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source","Core Ultra Processors (Series 3) HD Audio Microphones",false},
          {"wavexlr-source","Same as System (Elgato Wave XLR Mono)",false}};
}

struct Recorder : zc::ClientEvents {
  std::mutex m; std::condition_variable cv;
  int device_events=0; std::vector<std::pair<bool,std::string>> tests; std::vector<std::string> diagnostics;
  void on_state(zc::MeetingState,const std::string&) override {}
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool,const std::string&) override {}
  void on_error(const std::string& e) override { std::lock_guard l(m); diagnostics.push_back("error: "+e); cv.notify_all(); }
  void on_diagnostic(const std::string& d) override { std::lock_guard l(m); diagnostics.push_back(d); cv.notify_all(); }
  void on_audio_devices() override { std::lock_guard l(m); ++device_events; cv.notify_all(); }
  void on_speaker_test(bool playing,const std::string& error) override { std::lock_guard l(m); tests.push_back({playing,error}); cv.notify_all(); }
  template<class P> bool wait(P p,int ms=3000) { std::unique_lock l(m); return cv.wait_for(l,std::chrono::milliseconds(ms),p); }
  bool has(const std::string& text) const {  // Caller holds m (wait predicates).
    for (const auto& d:diagnostics) if (d.find(text)!=std::string::npos) return true;
    return false;
  }
  bool saw(const std::string& text) { std::lock_guard l(m); return has(text); }
};
std::string selected(const std::vector<AudioDevice>& list) {
  for (const auto& d:list) if (d.is_selected) return d.id;
  return {};
}
const AudioDevice* find(const std::vector<AudioDevice>& list,const std::string& id) {
  for (const auto& d:list) if (d.id==id) return &d;
  return nullptr;
}
}

int main() {
  using namespace zc::detail;
  // The pseudo-entry is folded away and names the SDK's idea of the default.
  auto mics=logged_mics();
  assert(fold_same_as_system(mics)=="wavexlr-source");
  assert(mics.size()==3);
  for (const auto& d:mics) assert(!same_as_system(d));
  // PipeWire default wins and matches by exact id (node.name) only.
  mark_system_default(mics,"alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source","wavexlr-source");
  assert(!mics[1].is_system_default && mics[2].is_system_default);
  // No PipeWire: fall back to the SDK pseudo-entry. Neither: no tag at all.
  mark_system_default(mics,"","wavexlr-source");
  assert(mics[1].is_system_default && !mics[2].is_system_default);
  mark_system_default(mics,"","");
  for (const auto& d:mics) assert(!d.is_system_default);
  // A description is not an id: never guess by name.
  mark_system_default(mics,"Elgato Wave XLR Mono","");
  for (const auto& d:mics) assert(!d.is_system_default);
  // A selected pseudo-entry keeps the selection on the real device.
  std::vector<AudioDevice> pseudo={{"a","A",false},{"a","Same as System (A)",true}};
  assert(fold_same_as_system(pseudo)=="a" && pseudo.size()==1 && pseudo[0].is_selected);
  // A pseudo-entry without its real device becomes that device.
  pseudo={{"b","Same as System (Bluetooth (A2DP))",false}};
  assert(fold_same_as_system(pseudo)=="b" && pseudo.size()==1 && pseudo[0].name=="Bluetooth (A2DP)");

  assert(default_metadata_name(R"({"name":"alsa_output.usb-Elgato-00.analog-stereo"})")=="alsa_output.usb-Elgato-00.analog-stereo");
  assert(default_metadata_name("not json").empty() && default_metadata_name(R"({"id":3})").empty());

  // Chime: exactly 2 s, audible, bounded, silent at both ends (no clicks).
  const auto chime=chime_samples(48000);
  assert(chime.size()==96000);
  float peak=0; for (float s:chime) peak=std::max(peak,std::fabs(s));
  assert(peak>0.4f && peak<=0.5f);
  assert(chime.front()==0.0f && std::fabs(chime.back())<1e-6f);

  // Fake client: a pick before audio init is queued, not an error, and applied.
  {
    zc::FakeClientOptions options; options.scenario="audio-starting"; options.step_ms=300;
    auto client=zc::make_fake_client(options);
    Recorder events; client->set_events(&events);
    const std::string obsbot="alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo";
    client->select_mic(obsbot);
    client->select_speaker("omarchy_speaker_tuning");
    client->initialize_audio();
    assert(events.wait([&] { return events.diagnostics.size()>0; }));
    assert(client->mics().empty());
    assert(events.wait([&] { return events.device_events>0; }));
    assert(events.saw("queued until SDK audio settings are ready"));
    assert(!events.saw("error:"));
    assert(selected(client->mics())==obsbot);
    assert(selected(client->speakers())=="omarchy_speaker_tuning");
    // System default is reported separately from the selection.
    const auto micList=client->mics();
    const auto* wave=find(micList,"alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo");
    assert(wave && wave->is_system_default && !wave->is_selected);
    // The null sink is listed by the SDK; hiding it is the UI's job.
    assert(find(client->speakers(),"null-sink-for-wavexlr-source"));
    // Unknown preference: kept, current selection stays, no error.
    client->select_mic("bluez_input.not-here");
    assert(events.wait([&] { return events.has("not present"); }));
    assert(selected(client->mics())==obsbot);
    assert(!events.saw("error:"));
    // Speaker test: start, then a natural finish ~2 s later; unknown id fails.
    client->test_speaker("omarchy_speaker_tuning");
    assert(events.wait([&] { return events.tests.size()==1; }) && events.tests[0].first);
    assert(events.wait([&] { return events.tests.size()==2; },4000) && !events.tests[1].first && events.tests[1].second.empty());
    client->test_speaker("nope");
    assert(events.wait([&] { return events.tests.size()==3; }) && !events.tests[2].first && events.tests[2].second=="Unknown speaker");
    client->test_speaker("omarchy_speaker_tuning");
    assert(events.wait([&] { return events.tests.size()==4; }));
    client->stop_speaker_test();
    assert(events.wait([&] { return events.tests.size()==5; }) && !events.tests[4].first);
    client->set_events(nullptr);
  }
  // Hotplug: preferred Wave leaves (fallback to laptop), returns (switched
  // back automatically), then a new headset arrives without being selected.
  {
    zc::FakeClientOptions options; options.scenario="devices"; options.step_ms=300;
    auto client=zc::make_fake_client(options);
    Recorder events; client->set_events(&events);
    const std::string wave="alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo";
    const std::string laptop="alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source";
    client->initialize_audio();
    assert(events.wait([&] { return events.device_events>0; }));
    client->select_mic(wave);
    zc::JoinParams join; join.meeting_number="123456789"; join.display_name="Devices";
    client->join(join);
    assert(events.wait([&] { return events.has("Fake preferred devices removed"); }));
    assert(selected(client->mics())==laptop && !find(client->mics(),wave));
    assert(events.wait([&] { return events.has("Fake preferred devices restored"); }));
    assert(selected(client->mics())==wave);
    assert(events.wait([&] { return events.has("Fake headset connected"); }));
    assert(find(client->mics(),"bluez_input.FA_KE_00_00_00_01") && selected(client->mics())==wave);
    client->leave();
    client->set_events(nullptr);
  }
}
