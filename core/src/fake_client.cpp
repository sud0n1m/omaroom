#include "admit_queue.h"
#include "zc/video_resolution.h"
#include "raw_subscription.h"
#include "zc/product_compat.h"
#include "zc/client.h"
#include "zc/meeting_status.h"
#include "share_lifecycle.h"
#include "sound_send_health.h"
#include "audio_level.h"
#include "smart_summary.h"
#include "raw_permission.h"
#include "device_choice.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <pthread.h>

namespace zc {
namespace {
using Clock = std::chrono::steady_clock;
int64_t milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}
class FakeClient final : public Client {
 public:
  explicit FakeClient(FakeClientOptions options) : options_(std::move(options)), worker_([this] { run(); }) {}
  ~FakeClient() override {
    { std::lock_guard lock(mutex_); stopping_ = true; }
    wake_.notify_one();
    worker_.join();
  }
  void set_events(ClientEvents* ev) override {
    sync([this, ev] { events_ = ev; if (ev) ev->on_state(state_, "fake client"); });
  }
  void set_frame_sink(FrameSink* sink) override { sync([this, sink] { sink_ = sink; }); }
  MeetingState state() const override { return state_.load(); }
  void join(const JoinParams& p) override {
    post([this, p] {
      if (state_ == MeetingState::Connecting || state_ == MeetingState::InMeeting) {
        error("Already joining or in a meeting"); return;
      }
      diagnostic("Join (fake): ZAK length=" + std::to_string(p.zak.size()) +
                 " meeting_owned=" + (p.meeting_owned ? "true" : "false"));
      tx_monitor_.reset(); tx_recovered_=false;
      recording_token_=!p.app_privilege_token.empty();
      if (events_) events_->on_phase("Join/Start sent");
      people_ = {{1, p.display_name.empty() ? "Omaroom" : p.display_name, true, true, false,
                  p.start_muted, !p.start_video_off},
                 {2, "Ada", false, false, false, false, true, true},
                 {3, "Grace", false, false, false, false, true},
                 {4, "Linus", false, false, false, false, true}};
      if (zc::product_env("OMAROOM_PERF_SCENARIO")) people_[1].sharing = false;
      // Joined someone else's meeting: Ada hosts, remote video waits for the
      // host's recording privilege, self video still shows (SDK camera tap).
      if (non_host()) { people_[0].is_host = false; people_[1].is_host = true; }
      // Co-host of someone else's meeting: CanStartRawRecording is WRONG_USAGE.
      if (cohost()) { people_[0].is_host = false; people_[0].is_cohost = true; people_[1].is_host = true; }
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO"); scenario && std::string_view(scenario)=="two") people_.resize(2);
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO"); scenario && std::string_view(scenario)=="jitter") people_.resize(3);
      if (const auto* scenario = zc::product_env("OMAROOM_PERF_SCENARIO"); scenario && std::string_view(scenario) == "nine")
        for (UserId id = 5; id <= 9; ++id)
          people_.push_back({id, "Guest " + std::to_string(id), false, false, false, false, true});
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO"); scenario && std::string_view(scenario)=="eleven")
        for (UserId id=5;id<=11;++id) people_.push_back({id,"Guest "+std::to_string(id),false,false,false,false,true});
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO"); scenario && std::string_view(scenario)=="twentyfive")
        for (UserId id=5;id<=25;++id) people_.push_back({id,"Guest "+std::to_string(id),false,false,false,false,true});
      // galleryN: N remote camera senders (ids 2..N+1) for many-participant benchmarks.
      if (const auto n=gallery_count()) {
        people_.resize(std::min<size_t>(people_.size(),n+1));
        for (UserId id=static_cast<UserId>(people_.size()+1);id<=n+1;++id)
          people_.push_back({id,"Guest "+std::to_string(id),false,false,false,false,true});
      }
      change(MeetingState::Connecting, "Connecting to synthetic meeting");
      connected_at_ = Clock::now() + std::chrono::milliseconds(150);
      scenario_step_=0; scenario_at_=connected_at_+std::chrono::milliseconds(options_.step_ms);
      tick_ = 0; speaker_ = 0; meter_enabled_=true;
    });
  }
  void start_meeting(const std::string& number,const std::string& zak) override {
    JoinParams p; p.meeting_number=number; p.zak=zak; p.meeting_owned=true; join(p);
  }
  void start_meeting(const JoinParams& p) override {
    auto owned=p; owned.meeting_owned=true; join(owned);
  }
  void leave() override { post([this] {
    if (!can_leave(state_)) return;
    change(MeetingState::Leaving,"Leaving meeting");
    diagnostic("Leave SDKError=0 (fake)");
    finish("Left synthetic meeting");
  }); }
  void end_meeting_for_all() override { post([this] {
    if (!can_leave(state_) || !ready()) return;
    if (!people_[0].is_host) { error("Only the host can end the meeting for all"); return; }
    change(MeetingState::Leaving,"Leaving meeting");
    diagnostic("Leave(END_MEETING) SDKError=0 (fake)");
    finish("Meeting ended for all (fake)");
  }); }
  void set_auto_admit(bool on) override { post([this, on] {
    auto_admit_ = on; if (!on) admit_queue_.clear(); diagnostic(std::string("auto-admit waiting room ") + (on ? "on" : "off"));
    if (auto_admit_) admit_guest();
  }); }
  void admit(UserId id) override { post([this, id] { admit_queue_.add(id); }); }
  void admit_all() override { post([this] { admit_guest(); }); }
  VideoPermissionState video_permission_state() const override { return permission_.load(); }
  void request_video_permission() override { post([this] {
    if (ready()) { request_timeout_at_={}; permission_=VideoPermissionState::Granted; if (events_) events_->on_raw_recording_permission(true,true); }
  }); }
  void set_mic_muted(bool muted) override { post([this, muted] { if (ready()) { people_[0].audio_muted = muted; diagnostic(muted?"MuteAudio (self) SDKError=0 (fake)":"UnMuteAudio (self) SDKError=0 (fake)"); participants(); } }); }
  void set_video_on(bool on) override { post([this, on] { if (ready()) { people_[0].video_on = on; if (!on) remove({1, StreamKind::Video}); participants(); } }); }
  void subscribe_video(UserId id, uint32_t width, uint32_t height) override { subscribe(id, StreamKind::Video,video_resolution(width,height)); }
  void unsubscribe_video(UserId id) override { post([this, id] { remove({id ? id : 1, StreamKind::Video}); }); }
  void subscribe_share(UserId id) override { if (id && id != 1) subscribe(id, StreamKind::Share); }
  void unsubscribe_share(UserId id) override { post([this, id] { if (id && id != 1) remove({id, StreamKind::Share}); }); }
  void set_virtual_mic(std::shared_ptr<AudioSource> source) override { post([this,source] {
    mic_source_=source; mic_sample_=0; next_mic_={};
  }); }
  void set_virtual_camera(std::shared_ptr<VideoSource> source) override { post([this, source] {
    stop_camera(); camera_ = source;
    if (state_ == MeetingState::InMeeting) { if (camera_) start_camera(); else { people_[0].video_on = false; remove({1, StreamKind::Video}); } participants(); }
  }); }
  std::vector<AudioApp> list_audio_apps() const override {
    return {{"spotify:Spotify","Spotify","Mr. Blue Sky · ELO",0.72f,true},
            {"chromium:Chromium","Chromium","All Chromium tabs",0.12f,true},
            {"slack:Slack","Slack","Notification sounds",0.f,false}};
  }
  void watch_audio_apps(bool on) override { post([this,on] { watch_apps_=on; if (on && events_) events_->on_audio_apps(list_audio_apps()); }); }
  void set_share_sound(const std::vector<std::string>& keys) override { post([this,keys] { sound_keys_=keys; sound_silent_since_=Clock::now(); }); }
  void set_share_audio_level(float db) override { post([this,db] { if (std::isfinite(db)) sound_gain_=std::clamp(db,-60.f,12.f); }); }
  void set_share_audio_test_tone(bool on) override { post([this,on] { sound_tone_=on; }); }
  bool share_sound_through_mic() const override { const auto* v=zc::product_env("OMAROOM_SHARE_AUDIO_CHANNEL"); return !v || std::string_view(v)!="1"; }
  void start_share_computer_audio() override {
    post([this] { diagnostic("EnableShareComputerSound(true) SDKError=0 (fake)");
      diagnostic("StartSharePureComputerAudio SDKError=0 (fake)"); });
    start_share_audio_legacy();
  }
  void start_share_audio() override { if (share_sound_through_mic()) return; start_share_audio_legacy(); }
  void start_share_audio_legacy() { post([this] {
    if (!ready() || !share_lifecycle_.begin(false)) return;
    stop_remote_shares(); share_lifecycle_.sending(); people_[0].sharing=true;
    diagnostic("share audio onStartSendAudio (fake pure audio)"); participants();
  }); }
  ShareState share_state() const override { return share_lifecycle_.state(); }
  void start_share_screen() override { post([this] { if (ready() && share_lifecycle_.begin()) {
    stop_remote_shares();
    share_lifecycle_.captured(); share_lifecycle_.sending(); people_[0].sharing = true;
    streams_.try_emplace(Key{1, StreamKind::Share}); participants();
  } }); }
  void start_share_source(std::shared_ptr<VideoSource> source) override { post([this, source] {
    if (!ready()) return;
    if (people_[0].sharing) { error("Screen share already in progress"); return; }
    if (!source) { error("Share source is null"); return; }
    if (!share_lifecycle_.begin(false)) return;
    stop_remote_shares();
    share_lifecycle_.sending();
    share_source_ = source; share_buf_.assign(size_t(source->width()) * source->height() * 3 / 2, 0);
    share_index_ = 0; next_share_ = Clock::now(); people_[0].sharing = true;
    diagnostic("share onStartSend (fake source) " + std::to_string(source->width()) + "x" + std::to_string(source->height()));
    participants();
  }); }
  void stop_share() override { post([this] { if (ready()) { stop_share_source(); people_[0].sharing = false; remove({1, StreamKind::Share}); participants(); } }); }
  void send_chat(const std::string& text, UserId to) override { post([this, text, to] {
    if (ready() && events_) events_->on_chat({1, people_[0].name, text, milliseconds(), to == 0});
  }); }
  void raise_hand(bool up) override { post([this, up] { if (ready()) { people_[0].hand_raised = up; participants(); } }); }
  // Walks ZoomClient's smart summary flow as host: SupportedButDisabled ->
  // EnableSmartSummary -> EnabledButNotStarted -> StartSmartSummary -> Started.
  // After a stop it resumes at EnabledButNotStarted -> StartSmartSummary.
  void enable_ai_companion() override { post([this] {
    if (!ready()) { ai_report("enable_ai_companion", "", "AI Companion unavailable outside meeting"); return; }
    if (smart_ == detail::SmartSummaryState::Started) { ai_report("enable_ai_companion", "", "meeting summary is running; already on"); return; }
    std::string event = "enable_ai_companion";
    if (smart_ != detail::SmartSummaryState::EnabledButNotStarted) {
      ai_report(event, "EnableSmartSummary", "IsForRequest=false; enabling; awaiting EnabledButNotStarted (fake)");
      smart_ = detail::SmartSummaryState::EnabledButNotStarted;
      event = "onSmartSummaryStateEnabledButNotStarted";
      ai_report(event, "", "enabled but not started; IsForRequest=false (fake)");
    }
    ai_report(event, "StartSmartSummary", "IsForRequest=false; starting; awaiting Started (fake)");
    smart_ = detail::SmartSummaryState::Started; ai_ = true;
    ai_report("onSmartSummaryStateStarted", "", "meeting summary is running (fake)");
  }); }
  // Walks ZoomClient's stop as host/co-host: the Started state's stop handler
  // -> EnabledButNotStarted, not restarted. Participants make no call.
  void disable_ai_companion() override { post([this] {
    const std::string event = "disable_ai_companion";
    if (!ready()) { ai_report(event, "", "AI Companion unavailable outside meeting"); return; }
    const bool host = people_[0].is_host || people_[0].is_cohost;
    const bool running = smart_ == detail::SmartSummaryState::Started;
    if (host && !running) { ai_report(event, "", detail::smart_summary_note(smart_) + "; meeting summary is not running; nothing to stop"); return; }
    const auto plan = detail::smart_summary_stop_plan(host, running, true, host);
    if (plan.empty()) { ai_report(event, "", detail::smart_summary_stop_refusal(host)); return; }
    ai_report(event, detail::smart_stop_call_name(plan.front()), "stopping; awaiting the next smart summary state (fake)");
    smart_ = detail::SmartSummaryState::EnabledButNotStarted; ai_ = false;
    ai_report("onSmartSummaryStateEnabledButNotStarted", "",
              "enabled but not started; IsForRequest=false; no action: enable_ai_companion not requested (fake)");
  }); }
  void set_media_settings(const MediaSettings& settings) override { post([this,settings] {
    std::string selectedName;
    for (const auto& d:mics()) if (d.is_selected) selectedName=d.name;
    const auto level=microphone_noise_level(settings.noise,selectedName);
    if (level>0) fake_noise_level_=level;
    if (events_) events_->on_noise_suppression(level,fake_noise_level_,level==0?0:-1);
  }); }
  void reconnect_audio() override { post([this] { tx_recovered_=true; diagnostic("[audio-tx] reconnect requested (fake)"); }); }
  void set_sdk_mic_test(bool) override { post([this] { if (events_) events_->on_sdk_mic_test(-1,false); }); }
  void initialize_audio() override { post([this] {
    meter_enabled_=true;
    if (events_) { events_->on_phase("SDK initialized"); events_->on_phase("SDK authenticated (Ready)"); }
    if (state_!=MeetingState::InMeeting) change(MeetingState::Idle,"SDK audio settings ready");
    // "audio-starting" models the ~1 s before the SDK lists exist.
    if (options_.scenario=="audio-starting") devices_at_=Clock::now()+std::chrono::milliseconds(options_.step_ms);
    else refresh_audio_devices(true);
  }); }
  std::vector<AudioDevice> mics() const override { std::lock_guard lock(devices_mutex_); return mics_; }
  std::vector<AudioDevice> speakers() const override { std::lock_guard lock(devices_mutex_); return speakers_; }
  std::vector<CameraDevice> cameras() const override {
    if (devices_missing_) return {};
    return {{"synthetic", "Synthetic camera", true}};
  }
  void select_camera(const std::string& id) override { post([this,id] {
    if (id!="synthetic") { error("Unknown camera device"); return; }
    diagnostic("SelectCamera SDKError=0"); if (events_) events_->on_cameras(cameras());
  }); }
  void select_mic(const std::string& id) override { device(id,true); }
  void select_speaker(const std::string& id) override { device(id,false); }
  // Silent: a fake test never touches PipeWire. Ends after the chime length.
  void test_speaker(const std::string& id) override { post([this,id] {
    const auto list=speakers();
    if (std::none_of(list.begin(),list.end(),[&](const auto& d) { return d.id==id; })) {
      speaker_test_until_={}; if (events_) events_->on_speaker_test(false,"Unknown speaker"); return;
    }
    diagnostic("speaker test chime on "+id+" (fake, silent)");
    speaker_test_until_=Clock::now()+std::chrono::milliseconds(2000);
    if (events_) events_->on_speaker_test(true,"");
  }); }
  void stop_speaker_test() override { post([this] {
    if (speaker_test_until_==Clock::time_point{}) return;
    speaker_test_until_={}; if (events_) events_->on_speaker_test(false,"");
  }); }
 private:
  AudioTxMonitor tx_monitor_;
  bool tx_recovered_=false;
  int fake_noise_level_=1; // Off leaves the stored suppression level intact.
  FakeClientOptions options_;
  std::atomic<bool> devices_missing_{false};
  // Audio devices mirror this laptop (ids are PipeWire node names, as in the SDK).
  struct FakeAudio { AudioDevice device; bool input; int plug; };  // plug: 0 fixed, 1 Wave dock, 2 headset
  bool audio_ready_=false, wave_plugged_=true, headset_plugged_=false;
  Clock::time_point devices_at_{}, speaker_test_until_{};
  std::string requested_mic_, requested_speaker_;
  mutable std::mutex devices_mutex_;
  std::vector<AudioDevice> mics_, speakers_;
  static const std::vector<FakeAudio>& audio_catalog() {
    static const std::vector<FakeAudio> catalog={
      {{"alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo","Elgato Wave XLR MK.2 Analog Stereo"},true,1},
      {{"alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo","OBSBOT Meet 2 Analog Stereo"},true,0},
      {{"alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source","Core Ultra Processors (Series 3) HD Audio Microphones"},true,0},
      {{"bluez_input.FA_KE_00_00_00_01","Jabra Evolve2 65"},true,2},
      {{"alsa_output.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo","Elgato Wave XLR MK.2 Analog Stereo"},false,1},
      {{"omarchy_speaker_tuning","Laptop Speakers"},false,0},
      {{"null-sink-for-wavexlr-source","Null Sink For WaveXLR Source - do not use"},false,1},
      {{"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Speaker__sink","Core Ultra Processors (Series 3) HD Audio Speaker"},false,0},
      {{"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Headphones__sink","Core Ultra Processors (Series 3) HD Audio Headphones"},false,0},
      {{"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__HDMI1__sink","Core Ultra Processors (Series 3) HD Audio HDMI / DisplayPort 1 Output"},false,0},
      {{"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__HDMI2__sink","Core Ultra Processors (Series 3) HD Audio HDMI / DisplayPort 2 Output"},false,0},
      {{"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__HDMI3__sink","Core Ultra Processors (Series 3) HD Audio HDMI / DisplayPort 3 Output"},false,0},
      {{"bluez_output.FA_KE_00_00_00_01.1","Jabra Evolve2 65"},false,2}};
    return catalog;
  }
  // Same policy as ZoomClient: the preference wins when present, otherwise the
  // SDK keeps its selection, falling back to the system default.
  void refresh_audio_devices(bool init=false) {
    if (init) audio_ready_=true;
    if (!audio_ready_) return;
    const bool noMics=options_.scenario=="no-mics";
    std::vector<AudioDevice> mic, speaker;
    for (const auto& entry:audio_catalog()) {
      if ((entry.plug==1 && !wave_plugged_) || (entry.plug==2 && !headset_plugged_) || (entry.input && noMics)) continue;
      (entry.input?mic:speaker).push_back(entry.device);
    }
    const auto systemSource=wave_plugged_?audio_catalog()[0].device.id:audio_catalog()[2].device.id;
    const auto systemSink=wave_plugged_?audio_catalog()[4].device.id:audio_catalog()[5].device.id;
    auto choose=[](std::vector<AudioDevice>& list,const std::vector<AudioDevice>& old,std::string& preferred,const std::string& system) {
      for (auto& d:list) {
        d.is_system_default=d.id==system;
        d.is_selected=std::any_of(old.begin(),old.end(),[&](const auto& o) { return o.id==d.id && o.is_selected; });
      }
      if (std::none_of(list.begin(),list.end(),[](const auto& d) { return d.is_selected; }))
        for (auto& d:list) d.is_selected=d.is_system_default;
      const int chosen=detail::choose_device(list,preferred,[](const auto& d) { return d.is_selected; });
      for (int i=0;i<int(list.size());++i) list[size_t(i)].is_selected=i==chosen;
    };
    std::vector<AudioDevice> oldMic, oldSpeaker;
    { std::lock_guard lock(devices_mutex_); oldMic=mics_; oldSpeaker=speakers_; }
    choose(mic,oldMic,requested_mic_,systemSource); choose(speaker,oldSpeaker,requested_speaker_,systemSink);
    bool changed;
    { std::lock_guard lock(devices_mutex_); changed=mic!=mics_ || speaker!=speakers_; mics_=mic; speakers_=speaker; }
    if (changed || init) {
      auto selected=[](const auto& list) { for (const auto& d:list) if (d.is_selected) return d.name; return std::string("none"); };
      diagnostic("Audio devices changed: microphones="+std::to_string(mic.size())+" speakers="+std::to_string(speaker.size())+
        " microphone="+selected(mic)+" speaker="+selected(speaker)+" (fake)");
      if (events_) events_->on_audio_devices();
    }
  }
  int scenario_step_=0;
  Clock::time_point scenario_at_{};
  using Key = std::pair<UserId, StreamKind>;
  struct Pixels {
    std::vector<uint8_t> y, u, v;
    uint32_t requested=360, effective=0;
    bool subscribed=false;
    Clock::time_point due{};  // galleryN: next staggered delivery
    detail::RawSubscription recovery;
  };
  std::atomic<VideoPermissionState> permission_{VideoPermissionState::Unavailable};
  Clock::time_point request_timeout_at_{};  // cohost: the host never answers
  bool recording_token_ = false;
  std::atomic<MeetingState> state_{MeetingState::Idle};
  ClientEvents* events_ = nullptr;
  FrameSink* sink_ = nullptr;
  std::vector<Participant> people_;
  std::map<Key, Pixels> streams_;
  Clock::time_point connected_at_, next_frame_, next_chat_, next_speaker_;
  bool meter_enabled_=false;
  Clock::time_point next_meter_{};
  bool watch_apps_=false, sound_tone_=false, sound_mix_attached_=false;
  detail::SoundSendHealth sound_health_;
  float sound_gain_=0;
  std::vector<std::string> sound_keys_;
  Clock::time_point sound_silent_since_=Clock::now();
  uint64_t meter_tick_=0;
  uint64_t tick_ = 0;
  unsigned speaker_ = 0;
  bool ai_ = false;
  detail::SmartSummaryState smart_ = detail::SmartSummaryState::Unknown;
  // One synthetic guest enters the waiting room 5 s after InMeeting.
  bool auto_admit_ = false, guest_seen_ = false;
  std::vector<unsigned> waiting_ids_;
  detail::AdmitQueue admit_queue_;
  detail::FakeAdmitLimit admit_limit_;
  Clock::time_point guest_at_;
  // Virtual camera: paced at the source's rate, looped back as self video.
  std::shared_ptr<VideoSource> camera_;
  std::vector<uint8_t> camera_buf_;
  std::shared_ptr<AudioSource> mic_source_;
  detail::AudioRms mic_rms_;
  uint64_t mic_sample_=0;
  Clock::time_point next_mic_{};
  uint64_t camera_index_ = 0;
  bool camera_sending_ = false;
  Clock::time_point next_camera_;
  detail::ShareLifecycle share_lifecycle_{[this](ShareState state,const std::string& note,const std::string& log) {
    diagnostic(log); if (events_) events_->on_share_state(state,note);
  }};
  std::shared_ptr<VideoSource> share_source_;  // start_share_source; looped back as self share
  std::vector<uint8_t> share_buf_;
  uint64_t share_index_ = 0;
  Clock::time_point next_share_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::function<void()>> commands_;
  bool stopping_ = false;
  std::thread worker_;
  void post(std::function<void()> fn) {
    { std::lock_guard lock(mutex_); commands_.push_back(std::move(fn)); }
    wake_.notify_one();
  }
  void sync(std::function<void()> fn) {
    if (std::this_thread::get_id() == worker_.get_id()) { fn(); return; }
    auto done = std::make_shared<std::promise<void>>(); auto future = done->get_future();
    post([fn = std::move(fn), done] { fn(); done->set_value(); }); future.get();
  }
  void error(const std::string& s) { if (events_) events_->on_error(s); }
  void diagnostic(const std::string& s) { if (events_) events_->on_diagnostic(s); }
  // Same detail format as ZoomClient; fake SDK calls always return SDKERR_SUCCESS.
  void ai_report(const std::string& event, const std::string& call, const std::string& note) {
    if (!events_) return;
    events_->on_ai_companion(smart_ == detail::SmartSummaryState::Started,
      detail::format_smart_summary({smart_, event, call, 0, call.empty() ? "" : "SDKERR_SUCCESS", note}));
  }
  void start_camera() {
    camera_buf_.assign(size_t(camera_->width()) * camera_->height() * 3 / 2, 0);
    camera_sending_ = true; camera_index_ = 0; next_camera_ = Clock::now(); people_[0].video_on = true;
    diagnostic("virtual camera onStartSend (fake) " + std::to_string(camera_->width()) + "x" +
               std::to_string(camera_->height()) + "@" + std::to_string(camera_->fps()));
  }
  void stop_camera() {
    if (!camera_sending_) return;
    camera_sending_ = false; diagnostic("virtual camera onStopSend (fake) frames=" + std::to_string(camera_index_));
  }
  void finish(const std::string& detail) {
    meter_enabled_=false;
    if (events_) { events_->on_audio_level(0,0); for (const auto& p:people_) events_->on_audio_level(p.id,0); }
    sound_mix_attached_=false; sound_health_.reset();
    stop_camera(); stop_share_source(); waiting_ids_.clear(); admit_queue_.clear(); admit_limit_={}; waiting_room();
    for (const auto& [key, ignored] : streams_) { (void)ignored; end(key); }
    streams_.clear(); people_.clear(); ai_ = false;
    permission_=VideoPermissionState::Unavailable; request_timeout_at_={};
    if (events_) events_->on_raw_recording_permission(false,false);
    smart_ = detail::SmartSummaryState::Unknown;
    if (events_) { events_->on_participants(people_); events_->on_audio_connected(false); }
    ai_report("onMeetingStatusChanged", "", "meeting ended");
    change(MeetingState::Ended, detail);
  }
  void waiting_room() {
    std::vector<WaitingRoomUser> users;
    for (auto id:waiting_ids_) users.push_back({id,"Waiting guest"});
    admit_queue_.reconcile(waiting_ids_);
    if (events_) events_->on_waiting_room(users);
  }
  void admit_guest() {
    for (auto id:waiting_ids_) admit_queue_.add(id);
  }
  void pump_admits(Clock::time_point now) {
    if (state_!=MeetingState::InMeeting || people_.empty() ||
        (!people_[0].is_host && !people_[0].is_cohost)) { admit_queue_.clear(); return; }
    admit_queue_.reconcile(waiting_ids_);
    admit_queue_.tick(now,[&](unsigned id) {
      diagnostic("admitting waiting-room userID="+std::to_string(id)+" (fake)");
      const int result=admit_limit_.attempt(now,options_.admit_interval_ms);
      diagnostic("AdmitToMeeting SDKError="+std::to_string(result)+" userID="+std::to_string(id));
      if (!result) {
        std::erase(waiting_ids_,id);
        waiting_room();
        people_.push_back({id,"Waiting guest",false,false,false,true,false});
        participants();
      }
      return result;
    });
  }
  void stop_remote_shares() {
    // Model taking over the fake's initially active remote share.
    for (auto& p : people_) if (!p.is_self && p.sharing) {
      p.sharing = false; remove({p.id, StreamKind::Share});
    }
  }
  void stop_share_source() {
    const bool active = share_lifecycle_.state() != ShareState::Idle;
    const bool hadStream = streams_.contains({1, StreamKind::Share});
    remove({1, StreamKind::Share});
    if (active && !hadStream) end({1, StreamKind::Share});
    if (share_source_) diagnostic("share onStopSend (fake source) frames=" + std::to_string(share_index_));
    share_source_.reset(); std::vector<uint8_t>().swap(share_buf_);
    share_lifecycle_.idle("Screen share stopped");
  }
  void share_frame(Clock::time_point now) {
    if (!share_source_ || now < next_share_) return;
    share_source_->render(share_index_++, share_buf_.data());
    const auto period = std::chrono::microseconds(1000000 / share_source_->fps());
    next_share_ += period; if (next_share_ < now) next_share_ = now + period;
    if (!sink_) return;
    const uint32_t w = share_source_->width(), h = share_source_->height();
    const uint8_t* y = share_buf_.data();
    Frame f{w, h, y, y + size_t(w) * h, y + size_t(w) * h * 5 / 4, w, w / 2, 0,
      std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count()};
    sink_->on_frame(1, StreamKind::Share, f);
  }
  void camera_frame(Clock::time_point now) {
    if (!camera_sending_ || now < next_camera_) return;
    camera_->render(camera_index_++, camera_buf_.data());
    const auto period = std::chrono::microseconds(1000000 / camera_->fps());
    next_camera_ += period; if (next_camera_ < now) next_camera_ = now + period;
    if (!streams_.contains({1, StreamKind::Video}) || !sink_) return;
    const uint32_t w = camera_->width(), h = camera_->height();
    const uint8_t* y = camera_buf_.data();
    Frame f{w, h, y, y + size_t(w) * h, y + size_t(w) * h * 5 / 4, w, w / 2, 0,
      std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count()};
    sink_->on_frame(1, StreamKind::Video, f);
  }
  bool ready() { if (state_ == MeetingState::InMeeting) return true; error("Not in a meeting"); return false; }
  bool non_host() const { return options_.scenario == "nonhost"; }
  bool cohost() const { return options_.scenario == "cohost"; }
  bool raw_gated() const { return non_host() || cohost(); }
  void participants() { if (events_) events_->on_participants(people_); }
  void change(MeetingState s, const std::string& detail) { state_ = s; if (events_) events_->on_state(s, detail); }
  void end(Key key) { if (sink_) sink_->on_stream_end(key.first, key.second); }
  void remove(Key key) { if (streams_.erase(key)) end(key); }
  void device(const std::string& id,bool mic) { post([this,id,mic] {
    if (id.empty()) return;
    (mic?requested_mic_:requested_speaker_)=id;
    const char* kind=mic?"microphone":"speaker";
    if (!audio_ready_) { diagnostic(std::string("preferred ")+kind+" queued until SDK audio settings are ready id="+id+" (fake)"); return; }
    const auto list=mic?mics():speakers();
    if (std::none_of(list.begin(),list.end(),[&](const auto& d) { return d.id==id; }))
      diagnostic(std::string("preferred ")+kind+" not present id="+id+"; selected when it appears (fake)");
    else diagnostic(std::string(mic?"SelectMic":"SelectSpeaker")+" SDKError=0 (fake)");
    refresh_audio_devices();
    if (events_) events_->on_audio_devices();
  }); }
  void subscribe(UserId id, StreamKind kind, uint32_t height=720) { post([this, id, kind, height] {
    if (!ready()) return;
    const UserId actual = id ? id : 1;
    auto p = std::find_if(people_.begin(), people_.end(), [actual](auto& person) { return person.id == actual; });
    if (p == people_.end() || (kind == StreamKind::Share && !p->sharing)) { error("Stream unavailable"); return; }
    auto [it,created]=streams_.try_emplace({actual,kind});
    if (created) diagnostic("fake createRenderer user="+std::to_string(actual)+" kind="+(kind==StreamKind::Share?"share":"video"));
    it->second.requested=height;
    if (!it->second.recovery.failures) apply_resolution(it->first,it->second);
  }); }
  static unsigned raw_units() {
    const char* s=zc::product_env("OMAROOM_FAKE_RAW_UNITS");  // per call: tests set it per case
    return s?static_cast<unsigned>(std::max(0,std::atoi(s))):0U;
  }
  void apply_resolution(Key key,Pixels& stream) {
    auto effective=std::min(stream.requested,stream.recovery.ceiling);
    unsigned medium=0,high=0,units=0;
    for (const auto& [other,p]:streams_)
      if (other!=key && other.first!=1 && other.second==StreamKind::Video && p.subscribed) {
        medium+=p.effective>=360; high+=p.effective>360; units+=p.effective*p.effective/8100;
      }
    const bool remote=key.first!=1 && key.second==StreamKind::Video;
    if (remote && high && effective>360) effective=360;
    // Incident model, not a documented universal SDK limit: five remote
    // >=360p slots, with only one above 360p. Lower classes remain available.
    // OMAROOM_FAKE_RAW_UNITS adds the 2026-12-04 model: new subscriptions of
    // any class are refused once admitted remote video exceeds that many 90p
    // units (360p costs 16).
    const bool full=remote && !stream.subscribed && raw_units() &&
      units+effective*effective/8100>raw_units();
    if ((remote && effective>=360 && medium>=5) || full) {
      const auto delay=stream.recovery.fail(true,false,effective,Clock::now());
      diagnostic("fake Raw WRONG_USAGE user="+std::to_string(key.first)+" retry="+std::to_string(delay)+
        " units="+std::to_string(units));
      if (stream.recovery.wrong_usage>=2 && full && events_) events_->on_video_capacity_limited(key.first);
      return; // Failed live resolution updates retain the existing frames.
    }
    stream.effective=effective; stream.subscribed=true;
    diagnostic("fake Raw ready user="+std::to_string(key.first)+" effective="+std::to_string(effective)+
      " retries="+std::to_string(stream.recovery.failures));
    stream.recovery.success();
  }
  void frames() {
    static const bool pattern=zc::product_env("OMAROOM_FAKE_PATTERN")!=nullptr;
    thread_local auto source=make_test_pattern(1280,720,30);
    thread_local std::vector<uint8_t> buffer(1280*720*3/2);
    // Every stream carries the same counter for this tick. Render it once;
    // avoid generating gradients that the pattern would immediately overwrite.
    if (pattern) source->render(tick_,buffer.data());
    for (auto& [key, pixels] : streams_) {
      if (key.second==StreamKind::Video && !pixels.subscribed) continue;
      // Remote raw video needs the host's privilege; self comes from the camera tap.
      if (raw_gated() && key.first != 1 && permission_ != VideoPermissionState::Granted) continue;  // token or grant
      const auto& p = people_[key.first - 1];
      if (key.second == StreamKind::Video && (!p.video_on || (key.first == 1 && camera_sending_))) continue;
      if (key.second == StreamKind::Share && key.first == 1 && share_source_) continue;
      const uint32_t w = pattern || key.second == StreamKind::Share ? 1280 : 640, h = w * 9 / 16;
      pixels.y.resize(w*h); pixels.u.resize(w*h/4); pixels.v.resize(w*h/4);
      if (pattern) {
        std::copy_n(buffer.data(),w*h,pixels.y.data());
        std::copy_n(buffer.data()+w*h,w*h/4,pixels.u.data());
        std::copy_n(buffer.data()+w*h*5/4,w*h/4,pixels.v.data());
      } else {
        constexpr uint8_t us[] = {128, 16, 166, 54, 202, 90, 240, 128};
        constexpr uint8_t vs[] = {128, 146, 16, 34, 222, 240, 110, 128};
        for (uint32_t y = 0; y < h; ++y)
          for (uint32_t x = 0; x < w; ++x)
            pixels.y[y*w+x] = static_cast<uint8_t>(16 + (x+y+tick_*4+key.first*23)%220);
        for (uint32_t y = 0; y < h/2; ++y)
          for (uint32_t x = 0; x < w/2; ++x) {
            const auto bar = ((x*2 + tick_*2) % w) * 8 / w;
            pixels.u[y*w/2+x] = us[bar]; pixels.v[y*w/2+x] = vs[bar];
          }
      }
      Frame f{w,h,pixels.y.data(),pixels.u.data(),pixels.v.data(),w,w/2,0,
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count()};
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO");
          scenario && std::string_view(scenario)=="jitter")
        f.sender_timestamp_ms=static_cast<uint64_t>(f.timestamp_us/1000);
      if (sink_) sink_->on_frame(key.first, key.second, f);
    }
    if (!zc::product_env("OMAROOM_PERF_SNAPSHOT")) ++tick_;
  }
  // OMAROOM_PERF_SCENARIO=galleryN. Unlike the demo fake, each stream is
  // delivered at its subscribed class (as the SDK does), at OMAROOM_FAKE_FPS
  // (default 30) on its own phase, with sender timestamps so the production
  // smooth-playout path runs. Content is rendered once per class per tick.
  static unsigned gallery_count() {
    static const unsigned n=[] {
      const char* s=zc::product_env("OMAROOM_PERF_SCENARIO");
      if (!s || std::string_view(s).substr(0,7)!="gallery" || !s[7]) return 0U;
      return static_cast<unsigned>(std::clamp(std::atoi(s+7),1,200));
    }();
    return n;
  }
  static Clock::duration gallery_period() {
    static const auto fps=[] { const char* s=zc::product_env("OMAROOM_FAKE_FPS"); const int v=s?std::atoi(s):30; return std::clamp(v,1,60); }();
    return std::chrono::microseconds(1000000/fps);
  }
  struct ClassBuffer { std::vector<uint8_t> yuv; int64_t tick=-1; };
  std::map<uint32_t,ClassBuffer> class_buffers_;
  void gallery_frames(Clock::time_point now) {
    const auto period=gallery_period();
    const auto tick=static_cast<int64_t>((now-connected_at_)/period);
    for (auto& [key,pixels]:streams_) {
      if (key.second!=StreamKind::Video || !pixels.subscribed) continue;
      const auto& p=people_[key.first-1];
      if (!p.video_on || (key.first==1 && camera_sending_)) continue;
      if (pixels.due==Clock::time_point{})  // Spread phases across one period.
        pixels.due=now+period*static_cast<int>((key.first*389U)%1000U)/1000;
      if (now<pixels.due) continue;
      pixels.due+=period; if (pixels.due<now) pixels.due=now+period;
      const uint32_t h=pixels.effective?pixels.effective:360U, w=h*16/9;
      auto& buffer=class_buffers_[h];
      if (buffer.tick!=tick) {
        buffer.yuv.resize(size_t(w)*h*3/2); buffer.tick=tick;
        auto* y=buffer.yuv.data();
        for (uint32_t r=0;r<h;++r) std::memset(y+size_t(r)*w,static_cast<int>(16+(r+tick*4)%220),w);
        std::memset(y+size_t(w)*h,static_cast<int>(64+tick%128),size_t(w)*h/2);
      }
      const auto* y=buffer.yuv.data();
      Frame f{w,h,y,y+size_t(w)*h,y+size_t(w)*h*5/4,w,w/2,0,
        std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count()};
      f.sender_timestamp_ms=static_cast<uint64_t>(f.timestamp_us/1000);
      if (sink_) sink_->on_frame(key.first,key.second,f);
    }
  }
  void run() {
    pthread_setname_np(pthread_self(), "zc-fake");
    for (;;) {
      std::deque<std::function<void()>> work;
      { std::unique_lock lock(mutex_); wake_.wait_for(lock, std::chrono::milliseconds(gallery_count()?1:5), [this] { return stopping_ || !commands_.empty(); });
        if (stopping_) return;
        work.swap(commands_);
      }
      for (auto& fn : work) fn();
      const auto now = Clock::now();
      if (devices_at_!=Clock::time_point{} && now>=devices_at_) { devices_at_={}; refresh_audio_devices(true); }
      if (speaker_test_until_!=Clock::time_point{} && now>=speaker_test_until_) {
        speaker_test_until_={}; diagnostic("speaker test finished (fake)"); if (events_) events_->on_speaker_test(false,"");
      }
      if (state_ == MeetingState::Connecting && now >= connected_at_) {
        next_frame_ = next_speaker_ = now; next_chat_ = now + std::chrono::seconds(3);
        // A local-recording join token grants raw data at join, no host prompt.
        const bool gated=raw_gated() && !recording_token_;
        permission_=gated?VideoPermissionState::NeedsHostPermission:VideoPermissionState::Granted;
        if (events_) events_->on_raw_recording_permission(!gated, !gated);
        // Walks ZoomClient's co-host path: WRONG_USAGE -> automatic request ->
        // Requested; the host then lets it time out (Denied) so a retry is needed.
        if (gated && cohost() && detail::host_should_auto_request(detail::RawGate::WrongUsage, true, false)) {
          const auto step = detail::raw_gate_step(detail::RawGate::WrongUsage, true, true);
          diagnostic(std::string("CanStartRawRecording SDKError=2 (SDKERR_WRONG_USAGE) role=host/cohost may_request=true step=") +
                     detail::raw_gate_step_name(step) + " (fake)");
          permission_ = detail::raw_request_outcome(true, true, "SDKERR_WRONG_USAGE", "SDKERR_SUCCESS").state;
          diagnostic("RequestLocalRecordingPrivilege SDKError=0 (SDKERR_SUCCESS) role=host/cohost -> Requested (fake)");
          if (events_) events_->on_raw_recording_permission(false, false);
          request_timeout_at_ = now + std::chrono::milliseconds(options_.step_ms);
        }
        if (camera_) start_camera();
        guest_seen_ = false; guest_at_ = now + std::chrono::seconds(5);
        change(MeetingState::InMeeting, "Synthetic meeting ready (no recording permission required)"); participants();
        if (mic_source_) diagnostic("virtual mic onMicInitialize (fake)");
        if (events_) { events_->on_audio_level(0,0); events_->on_audio_connected(true); }
        smart_ = detail::SmartSummaryState::SupportedButDisabled;
        ai_report("onSmartSummaryStateSupportedButDisabled", "", "supported but disabled for this meeting; IsForRequest=false; no action: enable_ai_companion not requested (fake)");
      }
      if (request_timeout_at_ != Clock::time_point{} && now >= request_timeout_at_) {
        request_timeout_at_ = {};
        if (permission_ == VideoPermissionState::Requested) {
          permission_ = VideoPermissionState::Denied;
          diagnostic("onLocalRecordingPrivilegeRequestStatus status=2 RequestLocalRecording_Timeout (fake)");
          if (events_) events_->on_raw_recording_permission(false, false);
        }
      }
      if (!options_.scenario.empty() && options_.scenario!="share-audio-failure" && !raw_gated() && now>=scenario_at_ && scenario_step_<3 &&
          state_!=MeetingState::Ended && state_!=MeetingState::Failed && state_!=MeetingState::Idle && state_!=MeetingState::Leaving) {
        if (options_.scenario=="devices") {
          // 0: Wave XLR + OBSBOT camera unplugged; 1: both return; 2: a new headset.
          devices_missing_=scenario_step_==0;
          wave_plugged_=scenario_step_!=0; headset_plugged_=scenario_step_==2;
          refresh_audio_devices();  // Lists are current before the step is announced.
          diagnostic(scenario_step_==0?"Fake preferred devices removed; using laptop audio":
                     scenario_step_==1?"Fake preferred devices restored":"Fake headset connected");
          if (events_) events_->on_cameras(cameras());
        }
        int status=3, reason=0;
        if (options_.scenario=="reconnect" || options_.scenario=="reconnect-fail") {
          status=scenario_step_==0?5:3;
          if (scenario_step_==1 && options_.scenario=="reconnect-fail") { status=6; reason=2; }
        } else if (options_.scenario=="waiting") status=scenario_step_==0?2:scenario_step_==1?11:3;
        else if (options_.scenario=="locked") status=scenario_step_==0?9:scenario_step_==1?10:3;
        const auto info=meeting_status(status,reason,state_);
        if (events_) { events_->on_meeting_action(info.action); events_->on_meeting_notice(info.announce?info.message:""); }
        change(info.state,info.message);
        ++scenario_step_; scenario_at_=now+std::chrono::milliseconds(options_.step_ms);
      }
      if (meter_enabled_ && now>=next_meter_) {
        next_meter_=now+std::chrono::milliseconds(100);
        const float level=zc::product_env("OMAROOM_PERF_SILENT") ? 0.0f : zc::product_env("OMAROOM_PERF_SNAPSHOT") ? 0.5f : 0.35f+0.3f*std::sin(static_cast<float>(meter_tick_++)*0.25f);
        if (events_) {
          if (watch_apps_ || share_state()!=ShareState::Idle || sound_mix_attached_ || !sound_keys_.empty() || sound_tone_) {
            if (share_sound_through_mic() && state_==MeetingState::InMeeting && !sound_mix_attached_ && (!sound_keys_.empty() || sound_tone_)) {
              sound_mix_attached_=true; diagnostic("virtual mic onMicInitialize (fake mic mix)");
            }
            const auto apps=list_audio_apps(); events_->on_audio_apps(apps);
            float mix=0; bool found=false;
            for (const auto& a:apps) if (std::find(sound_keys_.begin(),sound_keys_.end(),a.key)!=sound_keys_.end()) {
              found=true; mix+=a.level;
            }
            if (sound_tone_) mix=0.65f;
            const bool permitted=share_sound_through_mic()?state_==MeetingState::InMeeting && !people_[0].audio_muted:
              share_state()==ShareState::Sending;
            const bool selected=!sound_keys_.empty() || sound_tone_;
            if (permitted && selected) sound_health_.record(options_.scenario=="share-audio-failure"?3:0);
            const bool sending=permitted && selected && sound_health_.healthy();
            if (sending && share_sound_through_mic()) { diagnostic("virtual mic onMicStartSend (fake mic mix)"); diagnostic("virtual mic tone streaming (fake mic mix)"); }
            mix=sending && mix>0?std::clamp(mix+sound_gain_/60.f,0.f,1.f):0.f;
            if (mix>0) sound_silent_since_=now;
            ShareAudioState sound{sound_keys_,sending,!sound_keys_.empty()&&!found,mix,mix*.96f,sound_gain_,
              static_cast<unsigned>(std::chrono::duration_cast<std::chrono::seconds>(now-sound_silent_since_).count()),{}};
            sound.through_mic=share_sound_through_mic(); sound.retained_mic=sound_mix_attached_;
            sound.muted=share_sound_through_mic() && state_==MeetingState::InMeeting && people_[0].audio_muted;
            sound.error=selected?sound_health_.error():"";
            events_->on_share_audio_state(sound);
          }
          if (state_==MeetingState::InMeeting) {
            AudioTxSample s; s.local_dbfs=-25; s.sdk_muted=people_[0].audio_muted;
            s.mute_intent=s.sdk_muted; s.join=AudioJoin::Voip;
            s.sdk_level=s.sdk_muted || (options_.scenario=="audio-not-reaching" && !tx_recovered_)?0:50;
            s.verdict=tx_monitor_.update(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count(),true,s);
            events_->on_audio_tx(s);
          }
          events_->on_microphone_levels(state_==MeetingState::InMeeting?1:0,level,level,
            zc::product_env("OMAROOM_PERF_CLIP") ? -2.0f : -50.0f + 44.0f * level);
          if (state_==MeetingState::InMeeting) for (const auto& p:people_) {
            if (!p.is_self) events_->on_audio_level(p.id,p.talking && !p.audio_muted?level:0);
            const float amplitude=p.talking && !p.audio_muted?level*0.1f:0;
            const float db=amplitude>0?20*std::log10(amplitude):-120.0f;
            if (!p.is_self || !mic_source_) events_->on_raw_audio_level(p.id,db,db);
          }
        }
      }
      if (state_ != MeetingState::InMeeting) continue;
      if (mic_source_ && !people_[0].audio_muted && now>=next_mic_) {
        if (!mic_sample_) diagnostic("virtual mic onMicStartSend (fake)");
        AudioBlock pcm; mic_source_->render(mic_sample_,pcm); mic_sample_+=pcm.size();
        mic_rms_.pcm16(reinterpret_cast<const char*>(pcm.data()),sizeof(pcm),48000,1,[&](float) {
          if (events_) { const auto r=mic_rms_.reading(); events_->on_raw_audio_level(1,r.rms_db,r.peak_db); }
        });
        if (mic_sample_==480) diagnostic("virtual mic tone streaming (fake)");
        if (mic_sample_==480 || mic_sample_%48000==0) diagnostic("virtual mic send SDKError=0 sent="+std::to_string(mic_sample_/480)+" (fake)");
        next_mic_=next_mic_==Clock::time_point{}?now+std::chrono::milliseconds(10):next_mic_+std::chrono::milliseconds(10);
        if (now-next_mic_>std::chrono::milliseconds(100)) next_mic_=now+std::chrono::milliseconds(10);
      }
      for (auto& [key,stream]:streams_)
        if (stream.recovery.due(now)) apply_resolution(key,stream);
        else if (stream.subscribed && stream.recovery.raise_due(stream.requested,now)) {
          stream.recovery.raise(now);
          diagnostic("fake Raw ceiling user="+std::to_string(key.first)+" raised to "+std::to_string(stream.recovery.ceiling));
          apply_resolution(key,stream);
        }
      camera_frame(now); share_frame(now);
      pump_admits(now);
      if (!zc::product_env("OMAROOM_PERF_SCENARIO") && !guest_seen_ && now >= guest_at_) {
        guest_seen_ = true;
        for (unsigned i=0;i<options_.waiting_guests;++i) waiting_ids_.push_back(5+i);
        diagnostic("onWaitingRoomUserJoin userID=5 name=Waiting guest (fake)");
        waiting_room();
        if (auto_admit_) admit_guest();
      }
      if (const auto* scenario=zc::product_env("OMAROOM_PERF_SCENARIO");
          scenario && std::string_view(scenario)=="jitter") {
        const auto phase=std::chrono::duration_cast<std::chrono::seconds>(now-connected_at_).count()/10;
        const UserId sharing=phase%3==1 ? 2 : phase%3==2 ? 1 : 0;
        if (people_[0].sharing!=(sharing==1) || people_[1].sharing!=(sharing==2)) {
          for (auto& p:people_) {
            if (p.sharing && p.id!=sharing) remove({p.id,StreamKind::Share});
            p.sharing=p.id==sharing;
          }
          if (sharing==1) {
            streams_.try_emplace(Key{1,StreamKind::Share});
            if (share_lifecycle_.begin(false)) share_lifecycle_.sending();
          } else stop_share_source();
          diagnostic("fake jitter share phase="+std::to_string(phase)+" source="+std::to_string(sharing));
          participants();
        }
      }
      if (now >= next_speaker_) {
        const bool guiStress=zc::product_env("OMAROOM_GUI_STRESS") != nullptr;
        const UserId id = guiStress ? 1 + (speaker_++ % people_.size()) : zc::product_env("OMAROOM_PERF_SNAPSHOT") ? 2 : 2 + (speaker_++ % (people_.size()-1));
        for (auto& p : people_) p.talking = p.id == id;
        participants(); if (events_) events_->on_active_speaker(id);
        next_speaker_ = now + std::chrono::milliseconds(guiStress ? 700 : 2000);
      }
      if (now >= next_chat_) {
        if (events_) events_->on_chat({2, "Ada", "Synthetic chat: the video and share are live.", milliseconds(), true});
        next_chat_ = now + std::chrono::seconds(3);
      }
      if (gallery_count()) gallery_frames(now);
      else if (now >= next_frame_) { frames(); next_frame_ += std::chrono::microseconds(zc::product_env("OMAROOM_FAKE_PATTERN")?33333:66667); if (next_frame_ < now) next_frame_ = now + std::chrono::microseconds(zc::product_env("OMAROOM_FAKE_PATTERN")?33333:66667); }
    }
  }
};
}
std::unique_ptr<Client> make_fake_client(const FakeClientOptions& options) { return std::make_unique<FakeClient>(options); }
std::unique_ptr<Client> make_fake_client() { return std::make_unique<FakeClient>(FakeClientOptions{}); }
}
