#include "admit_queue.h"
#include "raw_subscription.h"
#include "zc/video_resolution.h"
#include <pthread.h>
// Written against the public Linux SDK reference; see docs/ARCHITECTURE.md.
#include "zc/auth.h"
#include "zoom_sdk.h"
#include "auth_service_interface.h"
#include "meeting_service_interface.h"
#include "setting_service_interface.h"
#include "meeting_service_components/meeting_audio_interface.h"
#include "meeting_service_components/meeting_participants_ctrl_interface.h"
#include "meeting_service_components/meeting_video_interface.h"
#include "meeting_service_components/meeting_sharing_interface.h"
#include "meeting_service_components/meeting_chat_interface.h"
#include "meeting_service_components/meeting_recording_interface.h"
#include "meeting_service_components/meeting_ai_companion_interface.h"
#include "meeting_service_components/meeting_waiting_room_interface.h"
#include "rawdata/rawdata_renderer_interface.h"
#include "zoom_sdk_raw_data_def.h"
#include "rawdata/zoom_rawdata_api.h"
#include "rawdata/rawdata_share_source_helper_interface.h"
#include "rawdata/rawdata_video_source_helper_interface.h"
#include "camera_frame.h"
#include "perf_options.h"
#include "noise_settings.h"
#include "connect_watchdog.h"
#include "zc/meeting_status.h"
#include "mic_meter.h"
#include "device_choice.h"
#include "audio_device_list.h"
#include "pipewire_audio.h"
#include "raw_audio_meter.h"
#include "virtual_audio_mic.h"
#include "sdk_audio_setup.h"
#include "portal_capture.h"
#include "share_lifecycle.h"
#include "share_send.h"
#include "share_audio.h"
#include "mic_mix_source.h"
#include "music_settings.h"
#include "computer_audio_probe.h"
#include "engine_computer_sound.h"
#include "pipewire_graph_probe.h"
#include <future>
#include <cstdlib>
#include "app_audio_tap.h"
#include <cmath>
#include "self_preview_tap.h"
#include "smart_summary.h"
#include "raw_permission.h"
#include "zoom_events.h"
#include "zoom_runtime.h"
#include <glib.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace zc {
namespace {
using namespace ZOOM_SDK_NAMESPACE;
using Clock = std::chrono::steady_clock;
using sdk_detail::sdk_in_use;
std::string text(const zchar_t* value) { return value ? value : ""; }
std::string share_locked_reason(CannotShareReasonType reason) {
  std::string why;
  switch (reason) {
    case CannotShareReasonType_Locked: why="Only the host can share in this meeting"; break;
    case CannotShareReasonType_Disabled: why="Sharing is disabled in this meeting"; break;
    case CannotShareReasonType_Reach_Maximum: why="This meeting has reached its sharing limit"; break;
    default: why="Another share is active or the meeting does not allow sharing"; break;
  }
  return "Sharing locked: "+why+" (CannotShareReasonType="+std::to_string(static_cast<int>(reason))+")";
}
std::string error_name(SDKError e) {
  switch (e) {
    case SDKERR_SUCCESS: return "SDKERR_SUCCESS";
    case SDKERR_NO_IMPL: return "SDKERR_NO_IMPL";
    case SDKERR_WRONG_USAGE: return "SDKERR_WRONG_USAGE";
    case SDKERR_INVALID_PARAMETER: return "SDKERR_INVALID_PARAMETER";
    case SDKERR_MODULE_LOAD_FAILED: return "SDKERR_MODULE_LOAD_FAILED";
    case SDKERR_MEMORY_FAILED: return "SDKERR_MEMORY_FAILED";
    case SDKERR_SERVICE_FAILED: return "SDKERR_SERVICE_FAILED";
    case SDKERR_UNINITIALIZE: return "SDKERR_UNINITIALIZE";
    case SDKERR_UNAUTHENTICATION: return "SDKERR_UNAUTHENTICATION";
    case SDKERR_NORECORDINGINPROCESS: return "SDKERR_NORECORDINGINPROCESS";
    case SDKERR_TRANSCODER_NOFOUND: return "SDKERR_TRANSCODER_NOFOUND";
    case SDKERR_VIDEO_NOTREADY: return "SDKERR_VIDEO_NOTREADY";
    case SDKERR_NO_PERMISSION: return "SDKERR_NO_PERMISSION";
    case SDKERR_UNKNOWN: return "SDKERR_UNKNOWN";
    case SDKERR_OTHER_SDK_INSTANCE_RUNNING: return "SDKERR_OTHER_SDK_INSTANCE_RUNNING";
    case SDKERR_INTERNAL_ERROR: return "SDKERR_INTERNAL_ERROR";
    case SDKERR_NO_AUDIODEVICE_ISFOUND: return "SDKERR_NO_AUDIODEVICE_ISFOUND";
    case SDKERR_NO_VIDEODEVICE_ISFOUND: return "SDKERR_NO_VIDEODEVICE_ISFOUND";
    case SDKERR_TOO_FREQUENT_CALL: return "SDKERR_TOO_FREQUENT_CALL";
    case SDKERR_FAIL_ASSIGN_USER_PRIVILEGE: return "SDKERR_FAIL_ASSIGN_USER_PRIVILEGE";
    case SDKERR_MEETING_DONT_SUPPORT_FEATURE: return "SDKERR_MEETING_DONT_SUPPORT_FEATURE";
    case SDKERR_MEETING_NOT_SHARE_SENDER: return "SDKERR_MEETING_NOT_SHARE_SENDER";
    case SDKERR_MEETING_YOU_HAVE_NO_SHARE: return "SDKERR_MEETING_YOU_HAVE_NO_SHARE";
    case SDKERR_MEETING_VIEWTYPE_PARAMETER_IS_WRONG: return "SDKERR_MEETING_VIEWTYPE_PARAMETER_IS_WRONG";
    case SDKERR_MEETING_ANNOTATION_IS_OFF: return "SDKERR_MEETING_ANNOTATION_IS_OFF";
    case SDKERR_SETTING_OS_DONT_SUPPORT: return "SDKERR_SETTING_OS_DONT_SUPPORT";
    case SDKERR_EMAIL_LOGIN_IS_DISABLED: return "SDKERR_EMAIL_LOGIN_IS_DISABLED";
    case SDKERR_HARDWARE_NOT_MEET_FOR_VB: return "SDKERR_HARDWARE_NOT_MEET_FOR_VB";
    case SDKERR_NEED_USER_CONFIRM_RECORD_DISCLAIMER: return "SDKERR_NEED_USER_CONFIRM_RECORD_DISCLAIMER";
    case SDKERR_NO_SHARE_DATA: return "SDKERR_NO_SHARE_DATA";
    case SDKERR_SHARE_CANNOT_SUBSCRIBE_MYSELF: return "SDKERR_SHARE_CANNOT_SUBSCRIBE_MYSELF";
    case SDKERR_NOT_IN_MEETING: return "SDKERR_NOT_IN_MEETING";
    case SDKERR_NOT_JOIN_AUDIO: return "SDKERR_NOT_JOIN_AUDIO";
    case SDKERR_HARDWARE_DONT_SUPPORT: return "SDKERR_HARDWARE_DONT_SUPPORT";
    case SDKERR_DOMAIN_DONT_SUPPORT: return "SDKERR_DOMAIN_DONT_SUPPORT";
    case SDKERR_MEETING_REMOTE_CONTROL_IS_OFF: return "SDKERR_MEETING_REMOTE_CONTROL_IS_OFF";
    case SDKERR_FILETRANSFER_ERROR: return "SDKERR_FILETRANSFER_ERROR";
    case SDKERR_BREAKOUT_ROOM_NOT_CREATED: return "SDKERR_BREAKOUT_ROOM_NOT_CREATED";
    default: return "SDKError#"+std::to_string(static_cast<int>(e));
  }
}
// Calls tick at a fixed rate on its own thread until stopped. Not re-entrant:
// never start/stop from inside tick.
class Pump {
 public:
  ~Pump() { stop(); }
  void start(unsigned fps, std::function<void()> tick) {
    stop(); halt_ = false;
    thread_ = std::thread([this, period = std::chrono::microseconds(1000000 / fps), tick = std::move(tick)] {
      auto next = Clock::now();
      std::unique_lock lock(mutex_);
      while (!halt_) {
        lock.unlock(); tick(); lock.lock();
        next += period; if (next < Clock::now()) next = Clock::now() + period;
        wake_.wait_until(lock, next, [this] { return halt_; });
      }
    });
  }
  void stop() {
    { std::lock_guard lock(mutex_); halt_ = true; }
    wake_.notify_all(); if (thread_.joinable()) thread_.join();
  }
 private:
  std::mutex mutex_; std::condition_variable wake_; bool halt_ = true; std::thread thread_;
};
std::string capability(const VideoSourceCapability& c) {
  return std::to_string(c.width)+"x"+std::to_string(c.height)+"@"+std::to_string(c.frame);
}
class ZoomClient final : public Client, public sdk_detail::AuthEvents,
    public sdk_detail::MeetingEvents, public sdk_detail::ParticipantEvents,
    public sdk_detail::AudioEvents, public sdk_detail::VideoEvents,
    public sdk_detail::ShareEvents, public sdk_detail::ChatEvents,
    public sdk_detail::RecordingEvents, public sdk_detail::AIEvents,
    public sdk_detail::WaitingRoomEvents, public sdk_detail::SmartSummaryEvents,
    public IAudioSettingContextEvent, public IVideoSettingContextEvent {
 public:
  ZoomClient(SdkCredentials c,ZoomClientOptions o) : credentials_(std::move(c)), options_(std::move(o)), worker_([this] { run(); }) {}
  ~ZoomClient() override {
    camera_.pump.stop(); screen_.pump.stop();
    set_events(nullptr); set_frame_sink(nullptr);
    { std::lock_guard lock(queue_mutex_); stopping_ = true; }
    wake_.notify_one(); worker_.join(); sdk_in_use = false;
  }
  void set_events(ClientEvents* ev) override {
    std::lock_guard lock(observer_mutex_); events_ = ev;
  }
  void set_frame_sink(FrameSink* sink) override {
    std::lock_guard lock(observer_mutex_); sink_ = sink;
  }
  MeetingState state() const override { return state_.load(); }
  void join(const JoinParams& p) override { begin(p,false); }
  void start_meeting(const std::string& number,const std::string& zak) override {
    JoinParams p; p.meeting_number=number; p.zak=zak; p.meeting_owned=true; begin(p,true);
  }
  void start_meeting(const JoinParams& p) override {
    auto owned=p; owned.meeting_owned=true; begin(owned,true);
  }
  void set_sdk_mic_test(bool enabled) override { post([this,enabled] {
    if (enabled) diagnostic("[audio-tx] warning SDK mic test unavailable: ITestAudioDeviceHelper is Windows-only in this SDK");
    emit([](auto& e) { e.on_sdk_mic_test(-1,false); });
  }); }
  void reconnect_audio() override { post([this] {
    if (!ready() || !audio_ || reconnect_audio_phase_) return;
    diagnostic("[audio-tx] reconnect requested");
    reconnect_audio_phase_=1;
    auto* self=participants_?participants_->GetMySelfUser():nullptr;
    if (!self || self->GetAudioJoinType()==AUDIOTYPE_NONE) refresh_audio_connection();
    else if (check(audio_->LeaveVoip(),"LeaveVoip")) refresh_audio_connection();
    else reconnect_audio_phase_=0;
  }); }
  void initialize_audio() override { begin({},false,true); }
  void begin(const JoinParams& p,bool start,bool audio_only=false) { post([this,p,start,audio_only] {
    if (state_!=MeetingState::Idle && state_!=MeetingState::Ended && state_!=MeetingState::Failed) { error("Already joining or in a meeting"); return; }
    // The launch auth uses a native JWT (no meeting/role claims). Reuse it
    // only for the first meeting, while valid; subsequent sessions keep the
    // established cleanup path. All of this runs on the SDK worker.
    const bool warm = !audio_only && audio_only_ && authenticated_ && initialized_ &&
        Clock::now() < authenticated_until_;
    if (!warm) cleanup();
    tx_intent_=p.start_muted; tx_monitor_.reset(); tx_previous_.reset();
    tx_active_self_=false; tx_summary_.clear(); tx_max_=-1; reconnect_audio_phase_=0;
    params_ = p; starting_=start; audio_only_=audio_only;
    if (p.meeting_owned && p.zak.empty()) { fail("Owned meeting requires a ZAK"); return; }
    if (params_.display_name.empty()) params_.display_name = "Omaroom";
    leave_requested_ = false; requested_permission_ = false;
    host_request_attempted_ = false; host_role_seen_ = false; permission_reason({});
    ai_requested_ = false; smart_enter_state(SmartState::Unknown);
    raw_started_ = false; permission_ = false; saw_video_ = false;
    if (!audio_only && (p.meeting_number.empty() || p.meeting_number.find_first_not_of("0123456789")!=std::string::npos)) { fail("Invalid meeting number"); return; }
    try {
      meeting_number_ = audio_only?0:std::stoull(p.meeting_number);
      auto iat = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()-30;
      jwt_ = sign_sdk_jwt(credentials_,p.meeting_number,p.meeting_owned?1:0,iat,iat+7200);
    } catch (const std::exception&) { fail("Invalid join parameters or SDK credentials"); return; }
    change(MeetingState::Connecting,"Initializing and authenticating SDK");
    watchdog_.start(Clock::now(),std::chrono::seconds(std::max(0,options_.connect_timeout_seconds)));
    if (warm) { send_meeting_request(); return; }
    if (!default_context_available()) {
      fail("The GLib default main context is owned by another thread, so SDK callbacks would never run; "
           "in a Qt application set QT_NO_GLIB=1 before creating it"); return;
    }
    InitParam init{}; init.strWebDomain = "https://zoom.us"; init.strSupportUrl = "https://zoom.us";
    init.emLanguageID = LANGUAGE_English; init.enableLogByDefault = false; init.enableGenerateDump = false;
    if (!options_.sdk_data_dir.empty()) {
      try { diagnostic("SDK data dir "+sdk_detail::prepare_sdk_data_dir(options_.sdk_data_dir).string()+" (sdkPathPostfix)"); }
      catch (const std::exception& e) { fail(std::string("SDK data dir: ")+e.what()); return; }
      init.obConfigOpts.sdkPathPostfix=options_.sdk_data_dir.c_str();
    }
    init.rawdataOpts.videoRawdataMemoryMode=media_.raw_video_memory?ZoomSDKRawDataMemoryModeHeap:ZoomSDKRawDataMemoryModeStack;
    init.rawdataOpts.shareRawdataMemoryMode=media_.raw_share_memory?ZoomSDKRawDataMemoryModeHeap:ZoomSDKRawDataMemoryModeStack;
    init.rawdataOpts.audioRawdataMemoryMode=media_.raw_audio_memory?ZoomSDKRawDataMemoryModeHeap:ZoomSDKRawDataMemoryModeStack;
    diagnostic("settings raw memory video="+std::to_string(media_.raw_video_memory)+" share="+std::to_string(media_.raw_share_memory)+" audio="+std::to_string(media_.raw_audio_memory)+" (0=stack,1=heap)");
    auto logPerf = [this](const std::string& message) { diagnostic("perf " + message); };
    for (auto [name, mode] : {std::pair{"OMAROOM_RAW_VIDEO_MEMORY", &init.rawdataOpts.videoRawdataMemoryMode},
                             {"OMAROOM_RAW_SHARE_MEMORY", &init.rawdataOpts.shareRawdataMemoryMode},
                             {"OMAROOM_RAW_AUDIO_MEMORY", &init.rawdataOpts.audioRawdataMemoryMode}})
      if (auto choice=detail::perf_choice(name,{"stack","heap"},logPerf))
        *mode=*choice?ZoomSDKRawDataMemoryModeHeap:ZoomSDKRawDataMemoryModeStack;
    if (auto choice=detail::perf_choice("OMAROOM_RAW_INTERMEDIATE",{"0","1"},logPerf); choice && *choice)
      diagnostic("perf intermediate mode unsupported by I420 consumer; retaining false");
    if (!check(InitSDK(init),"InitSDK",true)) return;
    initialized_ = true;
    emit([](auto& e) { e.on_phase("SDK initialized"); });
    share_hardware_default_.reset(); annotation_hardware_default_.reset();
    wave_noise_restore_.reset();
    if (!check(CreateAuthService(&auth_),"CreateAuthService",true) ||
        !check(CreateMeetingService(&meeting_),"CreateMeetingService",true) ||
        !check(CreateSettingService(&settings_),"CreateSettingService",true)) return;
    if (!check(auth_->SetEvent(this),"Auth SetEvent",true) || !check(meeting_->SetEvent(this),"Meeting SetEvent",true)) return;
    if (auto* audio = settings_->GetAudioSettings()) check(audio->EnableAutoJoinAudio(true),"EnableAutoJoinAudio");
    if (auto* audio=settings_->GetAudioSettings()) check(audio->SetAudioDeviceEvent(this),"Audio device SetEvent");
    if (auto* video=settings_->GetVideoSettings()) check(video->SetVideoDeviceEvent(this),"Camera device SetEvent");
    apply_perf_settings();
    refresh_devices();
    AuthContext context{}; context.jwt_token = jwt_.c_str();
    if (check(auth_->SDKAuth(context),"SDKAuth",true)) watchdog_.waiting_for(Clock::now(),"onAuthenticationReturn");
  }); }
  bool setting_result(SDKError result, const std::string& operation) {
    diagnostic(operation+" SDKError="+std::to_string(static_cast<int>(result))+" ("+error_name(result)+")");
    return result==SDKERR_SUCCESS;
  }
  void set_media_settings(const MediaSettings& settings) override { post([this,settings] {
    if (initialized_ && (media_.raw_video_memory!=settings.raw_video_memory || media_.raw_share_memory!=settings.raw_share_memory || media_.raw_audio_memory!=settings.raw_audio_memory))
      diagnostic("settings raw memory change saved for next SDK initialization");
    media_=settings;
    if (settings_) { apply_perf_settings(); refresh_devices(); apply_video_preference(); }
    reset_self_preview();
  }); }
  void reset_self_preview() {
    self_observed_height_=0; self_probe_failed_=false;
    const Key key{self_id(),StreamKind::Video};
    if (self_requested_height_ && renderers_.contains(key)) subscribe(key,self_requested_height_);
  }
  void apply_video_preference() {
    if (!video_ || !send_fps_) return;
    SDKVideoPreferenceSetting preference;
    constexpr unsigned rates[]={0,10,15,24,30};
    if (*send_fps_) {
      preference.mode=SDKVideoPreferenceMode_Custom;
      preference.minimumFrameRate=1;
      preference.maximumFrameRate=rates[*send_fps_];
    }
    setting_result(video_->SetVideoQualityPreference(preference),"perf SetVideoQualityPreference max="+std::to_string(preference.maximumFrameRate));
  }
  void set_self_video_large(bool large) override { post([this,large] {
    if (self_large_==large) return;
    self_large_=large;
    apply_send_hd();
  }); }
  void apply_send_hd() {
    if (!settings_ || !send_hd_) return;
    if (auto* video=settings_->GetVideoSettings()) {
      const bool hd=*send_hd_==1 || (*send_hd_==2 && self_large_);
      setting_result(video->EnableHDVideo(hd),hd?"perf EnableHDVideo(1)":"perf EnableHDVideo(0)");
      diagnostic(std::string("perf HD effective=")+(video->IsHDVideoEnabled()?"1":"0"));
    }
  }
  void apply_perf_settings() {
    auto log = [this](const std::string& message) { diagnostic("perf " + message); };
    send_hd_=detail::perf_choice("OMAROOM_SEND_HD",{"0","1","adaptive"},log).value_or(media_.hd?1:0);
    apply_send_hd();
    auto boolean = [&](const char* name, bool fallback, auto call) {
      const bool value=detail::perf_choice(name,{"0","1"},log).value_or(fallback?1:0)!=0;
      setting_result(call(value),std::string(name)+"="+(value?"1":"0"));
    };
    if (auto* video=settings_->GetVideoSettings()) {
      boolean("OMAROOM_VIDEO_DENOISE",media_.video_denoise,[&](bool value) { return video->EnableTemporalDeNoise(value); });
      boolean("OMAROOM_VIDEO_ORIGINAL_SIZE",media_.original_size,[&](bool value) { return video->EnableAlwaysUseOriginalSizeVideo(value); });
      if (media_.send_resolution) diagnostic("settings requested send resolution="+std::to_string(media_.send_resolution)+
          "p; exact physical-camera size unsupported by Linux SDK (external sources only); retaining SDK negotiation");
    }
    if (auto* audio=settings_->GetAudioSettings()) {
      const bool original=detail::perf_choice("OMAROOM_AUDIO_ORIGINAL",{"0","1"},log).value_or(media_.original_sound?1:0)!=0;
      original_preference_=original;
      setting_result(audio->EnableMicOriginalInput(original),std::string("settings original sound=")+(original?"1":"0"));
      if (original) boolean("OMAROOM_AUDIO_DISABLE_ECHO",media_.echo==3,[&](bool value) { return audio->DisableEchoCancellation(value); });
      const auto echo=detail::perf_choice("OMAROOM_AUDIO_ECHO",{"auto","low","high"},log).value_or(media_.echo==3?0:media_.echo);
      setting_result(audio->SetEchoCancellationLevel(static_cast<SDK_ECHO_CANCELLATION_LEVEL>(echo)),"settings echo level="+std::to_string(echo));
      noise_=detail::perf_choice("OMAROOM_AUDIO_NOISE",{"none","auto","low","medium","high","wave"},log).value_or(media_.noise<0?5:media_.noise);
      wave_noise_restore_.reset();
      diagnostic("settings dedicated high-fidelity music mode unavailable in installed Linux SDK; original input requested");
    }
    if (auto* share=settings_->GetShareSettings()) {
      auto hardware=[&](const char* name, int fallback, std::optional<bool>& initial, auto get, auto set) {
        if (!initial) {
          bool enabled=false;
          if (setting_result(get(enabled),std::string(name)+" query startup")) initial=enabled;
        }
        const int choice=detail::perf_choice(name,{"0","1"},log).value_or(fallback);
        if (choice>=0 || initial) {
          const bool enabled=choice<0?*initial:choice!=0;
          setting_result(set(enabled),std::string(name)+"="+(enabled?"1":"0")+(choice<0?" (SDK startup value)":""));
        } else diagnostic(std::string(name)+" retaining unavailable SDK default");
      };
      hardware("OMAROOM_SHARE_HW_ACCEL",media_.share_hardware,share_hardware_default_,
          [&](bool& enabled) { return share->IsVideoSharingHardwareAccelerated(enabled); },
          [&](bool enabled) { return share->EnableHardwareAcceleratedVideoSharing(enabled); });
      hardware("OMAROOM_ANNOTATION_HW_ACCEL",media_.annotation_hardware,annotation_hardware_default_,
          [&](bool& enabled) { return share->IsAnnotationHardwareAccelerated(enabled); },
          [&](bool enabled) { return share->EnableHardwareAcceleratedAnnotation(enabled); });
    }
    const int fps=media_.send_fps==10?1:media_.send_fps==15?2:media_.send_fps==24?3:media_.send_fps==30?4:0;
    send_fps_=detail::perf_choice("OMAROOM_SEND_FPS",{"0","10","15","24","30"},log).value_or(fps);
    diagnostic("settings send fps="+std::to_string(media_.send_fps)+" (0=SDK full rate); requested send resolution="+std::to_string(media_.send_resolution));
    camera_.pump.stop();
    constexpr unsigned rates[]={0,10,15,24,30};
    camera_fps_cap_=send_fps_?rates[*send_fps_]:0;
    { std::lock_guard lock(camera_.mutex); camera_.preferred_height=media_.send_resolution; }
    if (camera_.source) camera_.pump.start(camera_fps_cap_?std::min(camera_.source->fps(),camera_fps_cap_):camera_.source->fps(),[this] { camera_.tick(); });
    diagnostic("perf Linux SDK has no hardware-encode/mirror setting or exact physical-camera size cap; HD off is a hint, not a 360p guarantee");
  }
  void leave() override { post([this] { leave_meeting(false); }); }
  void end_meeting_for_all() override { post([this] { leave_meeting(true); }); }
  void leave_meeting(bool everyone) {
    if (leave_requested_ || !can_leave(state_)) return;
    if (everyone) {
      auto* self=participants_?participants_->GetMySelfUser():nullptr;
      if (!self || !self->IsHost()) { error("Only the host can end the meeting for all"); return; }
    }
    leave_requested_=true;
    watchdog_.stop();
    change(MeetingState::Leaving,"Leaving meeting");
    stop_audio_meters(); clear_streams(); refresh_waiting();
    if (raw_started_ && recording_) check(recording_->StopRawRecording(),"StopRawRecording");
    raw_started_=false;
    const auto status=meeting_?meeting_->GetMeetingStatus():MEETING_STATUS_IDLE;
    if (status==MEETING_STATUS_IDLE || status==MEETING_STATUS_ENDED) {
      change(MeetingState::Ended,"Left meeting"); return;
    }
    if (status==MEETING_STATUS_DISCONNECTING) return;
    const auto result=meeting_->Leave(everyone?END_MEETING:LEAVE_MEETING);
    diagnostic(std::string(everyone?"Leave(END_MEETING)":"Leave")+" SDKError="+std::to_string(static_cast<int>(result)));
    // SDK status can advance before its queued callback reaches us.
    const auto after=meeting_->GetMeetingStatus();
    if (result!=SDKERR_SUCCESS && after!=MEETING_STATUS_DISCONNECTING &&
        after!=MEETING_STATUS_ENDED && after!=MEETING_STATUS_IDLE)
      fail("Leave SDK error="+std::to_string(static_cast<int>(result)));
    else if (after==MEETING_STATUS_ENDED || after==MEETING_STATUS_IDLE)
      change(MeetingState::Ended,"Left meeting");
  }
  void set_auto_admit(bool on) override { post([this,on] {
    auto_admit_=on; if (!on) admit_queue_.clear(); diagnostic(std::string("auto-admit waiting room ")+(on?"on":"off"));
    admit_waiting();
  }); }
  void admit(UserId id) override { post([this,id] {
    if (waiting_ && state_==MeetingState::InMeeting && !leave_requested_ && host_role()) admit_queue_.add(id);
  }); }
  void admit_all() override { post([this] { admit_waiting(true); }); }
  VideoPermissionState video_permission_state() const override { return video_permission_.load(); }
  std::string video_permission_reason() const override { std::lock_guard lock(permission_reason_mutex_); return permission_reason_; }
  void request_video_permission() override { post([this] {
    if (!ready()) return;
    if (video_permission_==VideoPermissionState::Requested || raw_started_) return;
    requested_permission_=true; start_raw(true);
  }); }
  void set_mic_muted(bool muted) override { post([this,muted] {
    tx_intent_=muted;
    if (!muted && mic_mix_) music_settings_.reapply_next();
    if (ready() && audio_) check(muted?audio_->MuteAudio(self_id()):audio_->UnMuteAudio(self_id()),muted?"MuteAudio (self)":"UnMuteAudio (self)");
  }); }
  void set_video_on(bool on) override { post([this,on] {
    if (!ready()) return;
    if (!video_) { error("Video controller unavailable"); return; }
    if (on) refresh_cameras(true);
    const auto result=on?video_->UnmuteVideo():video_->MuteVideo();
    diagnostic(std::string(on?"UnmuteVideo":"MuteVideo")+" SDKError="+std::to_string(result));
    if (result!=SDKERR_SUCCESS) error(std::string(on?"UnmuteVideo":"MuteVideo")+
      " failed: "+error_name(result)+" (SDKError="+std::to_string(result)+
      "). Check the selected camera; it may be missing or busy.");
  }); }
  void subscribe_video(UserId id,uint32_t width,uint32_t height) override { post([this,id,width,height] {
    if (!ready()) return;
    const auto user=id?id:self_id();
    const auto heightClass=video_resolution(width,height);
    if (user==self_id()) self_requested_height_=heightClass;
    subscribe({user,StreamKind::Video},heightClass);
  }); }
  void unsubscribe_video(UserId id) override { post([this,id] { remove({id?id:self_id(),StreamKind::Video}); }); }
  void subscribe_share(UserId id) override { post([this,id] { if (ready() && id && id!=self_id()) subscribe({id,StreamKind::Share},720); }); }
  void unsubscribe_share(UserId id) override { post([this,id] { if (id && id!=self_id()) remove({id,StreamKind::Share}); }); }
  void set_virtual_mic(std::shared_ptr<AudioSource> source) override { post([this,source] {
    if (mic_mix_ && !source && state_==MeetingState::InMeeting) { diagnostic("mic mix retaining real microphone until leave (no verified device-mic restore)"); return; }
    virtual_mic_.source(source);
    if (state_==MeetingState::InMeeting && !leave_requested_) virtual_mic_.attach(settings_?settings_->GetAudioSettings():nullptr,!mic_mix_);
  }); }
  void set_virtual_camera(std::shared_ptr<VideoSource> source) override { post([this,source] {
    camera_.pump.stop();
    self_observed_height_=0;
    const Key previewKey{self_id(),StreamKind::Video};
    const auto previous=renderers_.find(previewKey);
    const auto previewHeight=previous==renderers_.end()?0:previous->second->height.load();
    if (previewHeight) remove(previewKey);
    { std::lock_guard lock(camera_.mutex); camera_.source=source; camera_.index=0; camera_.sent=0; camera_.last_result=-1;
      camera_.last_width=0; camera_.last_height=0; }
    if (previewHeight) subscribe(previewKey,previewHeight);
    if (source) camera_.pump.start(camera_fps_cap_?std::min(source->fps(),camera_fps_cap_):source->fps(),[this] { camera_.tick(); });
    if (state_==MeetingState::InMeeting && !leave_requested_) apply_camera();
  }); }
  void scan_audio_apps() override { post([this] { app_audio_.start(); }); }
  void watch_audio_apps(bool on) override { post([this,on] {
    watch_apps_=on; app_audio_.meter_all(on);
    if (on) app_audio_.start();
    else if (share_state()==ShareState::Idle && (!mic_mix_ || (sound_keys_.empty() && !sound_tone_))) app_audio_.stop();
  }); }
  std::vector<AudioApp> list_audio_apps() const override { return app_audio_.apps(); }
  void set_share_sound(const std::vector<std::string>& keys) override { post([this,keys] {
    sound_keys_=keys; app_audio_.select(keys); update_mic_mix();
  }); }
  void set_share_audio_level(float db) override { post([this,db] { if (std::isfinite(db)) app_audio_.gain(db); }); }
  void start_share_computer_audio() override { post([this] {
    if (!ready() || !share_ || share_state()!=ShareState::Idle) return;
    computer_sound_before_=share_->IsEnableShareComputerSoundOn();
    if (!check(share_->EnableShareComputerSound(true),"EnableShareComputerSound(true)")) return;
    const auto result=detail::start_computer_audio_probe(share_,[this](std::string d) { diagnostic(d); });
    if (result!=SDKERR_SUCCESS) {
      check(share_->EnableShareComputerSound(computer_sound_before_),"Restore EnableShareComputerSound");
      error("Built-in pure computer-audio start unavailable or failed (SDKError="+std::to_string(result)+")"); return;
    }
    computer_audio_probe_=true;
    share_lifecycle_.begin(false); screen_.source_set=true;
  }); }
  bool engine_computer_sound() const override { return engine_computer_sound_; }
  bool share_sound_through_mic() const override { return !share_audio_channel_; }
  void set_share_audio_test_tone(bool on) override { post([this,on] { sound_tone_=on; tone_sample_=0; update_mic_mix(); }); }
  void start_share_audio() override { post([this] {
    if (!share_audio_channel_) { update_mic_mix(); return; }
    if (!ready() || !share_ || share_state()!=ShareState::Idle) return;
    CannotShareReasonType reason=CannotShareReasonType_None;
    if (!share_->CanStartShare(reason)) { error(share_locked_reason(reason)); return; }
    auto* helper=GetRawdataShareSourceHelper();
    if (!helper) { error("Raw share source helper unavailable"); return; }
    if (!share_lifecycle_.begin(false)) return;
    app_audio_.start(); share_audio_.prepare();
    screen_.source_set=check(helper->setSharePureAudioSource(&share_audio_),"setSharePureAudioSource");
    if (!screen_.source_set) stop_screen("Could not start sound share");
  }); }
  ShareState share_state() const override { return share_lifecycle_.state(); }
  void start_share_screen() override { post([this] {
    if (!ready() || !share_) return;
    if (share_state()!=ShareState::Idle) return;
    CannotShareReasonType reason=CannotShareReasonType_None;
    if (!share_->CanStartShare(reason)) { error(share_locked_reason(reason)); return; }
    PortalCaptureOptions options;
    try { options=capture_detail::share_capture_options(); }
    catch (const std::exception& e) { error(e.what()); return; }
    if (!share_lifecycle_.begin()) return;
    screen_.preview_user=self_id();
    { std::lock_guard lock(screen_.mutex); screen_.reset_send(); }
    ++screen_.generation; screen_.capture=std::make_unique<PortalCapture>(screen_,options); screen_.capture->start();
  }); }
  void start_share_source(std::shared_ptr<VideoSource> source) override { post([this,source] {
    if (!ready() || !share_) return;
    if (!source) { error("Share source is null"); return; }
    if (share_state()!=ShareState::Idle) return;
    CannotShareReasonType reason=CannotShareReasonType_None;
    if (!share_->CanStartShare(reason)) { error(share_locked_reason(reason)); return; }
    auto* helper=GetRawdataShareSourceHelper();
    if (!helper) { error("Raw share source helper unavailable"); return; }
    if (!share_lifecycle_.begin(false)) return;
    screen_.preview_user=self_id();
    ++screen_.generation;
    { std::lock_guard lock(screen_.mutex); screen_.synthetic=source; screen_.index=0; screen_.reset_send();
      screen_.buffer.assign(size_t(source->width())*source->height()*3/2,0); }
    diagnostic("share test source "+std::to_string(source->width())+"x"+std::to_string(source->height())+"@"+std::to_string(source->fps())+" (no portal)");
    app_audio_.start(); if (share_audio_channel_ && !engine_computer_sound_) share_audio_.prepare();
    screen_.source_set=check(engine_computer_sound_?detail::start_engine_picture(engine_sound_,share_,helper,&screen_,[this](std::string d) { diagnostic(d); }):helper->setExternalShareSource(&screen_, share_audio_channel_?&share_audio_:nullptr),"setExternalShareSource");
    if (!screen_.source_set) { stop_screen("Could not start screen share"); return; }
    screen_.pump.start(std::min(15u,source->fps()),[this] { screen_.tick(); });
  }); }
  void set_share_picture(bool picture) override { post([this,picture] {
    if (!share_audio_channel_) { if (picture) start_share_screen(); else finish_share("Picture stopped; mic mix continues"); return; }
    if (share_state()==ShareState::Idle) { if (picture) start_share_screen(); else start_share_audio(); return; }
    const bool registered=screen_.source_set;
    pending_share_picture_=picture;
    if (!finish_share("Switching picture…")) { pending_share_picture_.reset(); return; }
    if (!registered) {
      pending_share_picture_.reset();
      if (picture) start_share_screen(); else start_share_audio();
    }
  }); }
  void stop_share() override { post([this] {
    pending_share_picture_.reset();
    const auto note=share_state()==ShareState::PickerOpen ? "Screen share cancelled" : "Screen share stopped";
    finish_share(note);
  }); }
  void send_chat(const std::string& message,UserId to) override { post([this,message,to] {
    if (!ready() || !chat_) return;
    auto* builder = chat_->GetChatMessageBuilder();
    if (!builder) { error("Chat builder unavailable"); return; }
    builder->Clear(); builder->SetContent(message.c_str()); builder->SetReceiver(to);
    builder->SetMessageType(to?SDKChatMessageType_To_Individual:SDKChatMessageType_To_All);
    auto* msg = builder->Build();
    if (msg) check(chat_->SendChatMsgTo(msg),"SendChatMsgTo"); else error("Chat message build failed");
  }); }
  void raise_hand(bool up) override { post([this,up] {
    if (ready() && participants_) check(up?participants_->RaiseHand():participants_->LowerHand(self_id()),"Raise/lower hand");
  }); }
  void enable_ai_companion() override { post([this] {
    const std::string event="enable_ai_companion";
    if (!ready()) { ai_note(event,"AI Companion unavailable outside meeting"); return; }
    if (!ai_) { ai_note(event,"GetMeetingAICompanionController returned null"); return; }
    ai_requested_=true;
    if (smart_) { smart_act(event,true); return; }
    // Fallback only without the smart summary helper: the generic gate.
    if (host_role()) {
      if (!ai_->CanTurnOnAllAICompanions()) { ai_note(event,"smart summary helper null; CanTurnOnAllAICompanions=false (host/co-host)"); return; }
      const auto result=ai_->TurnOnAllAICompanions();
      check(result,"TurnOnAllAICompanions");
      ai_call(event,"TurnOnAllAICompanions",result,std::string("smart summary helper null; ")+(result==SDKERR_SUCCESS?"awaiting activation":"enable failed"));
    } else {
      if (!ai_->CanRequestTurnOnAllAICompanions()) { ai_note(event,"smart summary helper null; CanRequestTurnOnAllAICompanions=false (participant)"); return; }
      const auto result=ai_->RequestTurnOnAllAICompanions();
      check(result,"RequestTurnOnAllAICompanions");
      ai_call(event,"RequestTurnOnAllAICompanions",result,std::string("smart summary helper null; ")+(result==SDKERR_SUCCESS?"awaiting host response":"request failed"));
    }
  }); }
  void disable_ai_companion() override { post([this] {
    const std::string event="disable_ai_companion";
    if (!ready()) { ai_note(event,"AI Companion unavailable outside meeting"); return; }
    if (!ai_) { ai_note(event,"GetMeetingAICompanionController returned null"); return; }
    const bool host=host_role();
    const auto s=smart_state_.load();
    if (host && smart_ && s!=SmartState::Started && s!=SmartState::Unknown) {
      ai_note(event,detail::smart_summary_note(s)+"; meeting summary is not running; nothing to stop"); return;
    }
    // Never queried for participants. IMeetingSmartSummaryHelper is deprecated
    // but is the only helper with StopSmartSummary; used only as a fallback.
    auto* legacy=host?ai_->GetMeetingSmartSummaryHelper():nullptr;
    const bool can_off=host && ai_->CanTurnOffAllAICompanions();
    const auto plan=detail::smart_summary_stop_plan(host,stop_handler_!=nullptr,legacy!=nullptr,can_off);
    diagnostic(std::string("disable_ai_companion role=")+(host?"host/cohost":"participant")+" stop_handler="+(stop_handler_?"yes":"no")+
      " smart_summary_helper(deprecated)="+(legacy?"yes":"no")+" CanTurnOffAllAICompanions="+(can_off?"true":"false"));
    if (plan.empty()) { ai_note(event,detail::smart_summary_stop_refusal(host)); return; }
    // Cleared first so the states that follow a stop never auto-start or auto-approve.
    ai_requested_=false;
    for (size_t i=0;i<plan.size();++i) {
      const auto call=plan[i]; const char* name=detail::smart_stop_call_name(call);
      // Handlers are valid only for the current state; a failed call may have changed it.
      SDKError result=SDKERR_UNINITIALIZE;
      if (call==detail::SmartStopCall::StopHandler) { if (stop_handler_) result=stop_handler_->StopSmartSummary(); }
      else if (call==detail::SmartStopCall::HelperStop) result=legacy->StopSmartSummary();
      else result=ai_->TurnOffAllAICompanions(false);
      diagnostic(std::string(name)+" SDKError="+std::to_string(static_cast<int>(result))+" ("+error_name(result)+")");
      const bool ok=result==SDKERR_SUCCESS, last=i+1==plan.size();
      ai_call(event,name,result,ok?"stopping; awaiting the next smart summary state":last?"stop failed":"stop failed; trying the next stop path");
      if (ok) return;
    }
  }); }
  std::vector<AudioDevice> mics() const override { std::lock_guard lock(devices_mutex_); return mics_; }
  std::vector<AudioDevice> speakers() const override { std::lock_guard lock(devices_mutex_); return speakers_; }
  std::vector<CameraDevice> cameras() const override { std::lock_guard lock(devices_mutex_); return cameras_; }
  void select_camera(const std::string& id) override { post([this,id] {
    requested_camera_=id;
    if (settings_) refresh_cameras(true);
    reset_self_preview();
  }); }
  void select_mic(const std::string& id) override { select_device(id,true); }
  void select_speaker(const std::string& id) override { select_device(id,false); }
  void test_speaker(const std::string& id) override { post([this,id] {
    const auto list=speakers();
    const bool known=std::any_of(list.begin(),list.end(),[&](const auto& d) { return d.id==id; });
    const bool started=known && speaker_chime_.start(id,[this](const std::string& failure) {
      post([this,failure] {
        diagnostic(failure.empty()?"speaker test finished":"speaker test failed: "+failure);
        emit([&](auto& e) { e.on_speaker_test(false,failure); });
      });
    });
    const std::string failure=!known?"Unknown speaker":started?"":speaker_chime_.error();
    diagnostic(started?"speaker test chime on "+id+" (local PipeWire playback, not Zoom routing)":"speaker test failed: "+failure);
    emit([&](auto& e) { e.on_speaker_test(started,failure); });
  }); }
  void stop_speaker_test() override { post([this] {
    if (!speaker_chime_.playing()) return;
    speaker_chime_.stop(); diagnostic("speaker test stopped");
    emit([](auto& e) { e.on_speaker_test(false,""); });
  }); }
 private:
  using Key = std::pair<UserId,StreamKind>;
  struct Renderer final : IZoomSDKRendererDelegate {
    ZoomClient& owner; Key key; std::atomic<uint32_t> height;
    detail::RawSubscription recovery;
    std::atomic<IZoomSDKRenderer*> renderer{nullptr};
    bool subscribed = false;
    uint32_t effective_height = 0;  // resolution actually requested from the SDK
    const bool local;
    bool local_source=false;
    bool local_tap=false;  // self frames from the SDK camera pre-processor
    const uint64_t generation;
    std::atomic<uint64_t> logged_size{0};
    std::atomic<bool> received{false};
    Renderer(ZoomClient& client,Key stream,uint32_t h) : owner(client),key(stream),height(h),local(stream.second==StreamKind::Video && stream.first==client.self_id()),generation(++client.renderer_generation_) {}
    void onRendererBeDestroyed() override { renderer = nullptr; }
    void onRawDataStatusChanged(RawDataStatus status) override { if (status==RawData_Off) owner.stream_end(key); }
    void onRawDataFrameReceived(YUVRawDataI420* data) override {
      if (!data) return;
      const auto w=data->GetStreamWidth(), h=data->GetStreamHeight();
      if (!w || !h || w%2 || h%2 || !data->GetYBuffer() || !data->GetUBuffer() || !data->GetVBuffer()) return;
      Frame frame{w,h,reinterpret_cast<uint8_t*>(data->GetYBuffer()),reinterpret_cast<uint8_t*>(data->GetUBuffer()),
        reinterpret_cast<uint8_t*>(data->GetVBuffer()),w,w/2,static_cast<int>(data->GetRotation()),
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count()};
      frame.sender_timestamp_ms = data->GetTimeStamp();
      received = true;
      if (logged_size.exchange((uint64_t(w)<<32)|h)!=((uint64_t(w)<<32)|h)) owner.post([client=&owner,w,h,streamKey=key,requested=height.load(),isSelf=local,epoch=generation] {
        client->diagnostic("Raw delivered userID="+std::to_string(streamKey.first)+(isSelf?" (self)":"")+
          " requested="+std::to_string(requested)+"p size="+std::to_string(w)+"x"+std::to_string(h));
        const auto current=client->renderers_.find(streamKey);
        if (current==client->renderers_.end() || current->second->generation!=epoch) return;
        // Only a maximum-class self observation permits the 720p trial. Never use a
        // small requested stream to cap a later enlargement or any remote stream.
        if (isSelf && requested==1080 && w==1280 && h==720 && !client->self_probe_failed_ && zc::receive_optimization()) {
          auto it=client->renderers_.find(streamKey);
          if (it!=client->renderers_.end() && it->second->height==requested) {
            client->self_observed_height_=720;
            client->subscribe(streamKey,720);
          }
        } else if (isSelf && requested==720 && client->self_observed_height_ && (w<1280 || h<720)) {
          // A hint must not make the previously delivered self preview smaller.
          client->self_probe_failed_=true;
          client->self_observed_height_=0;
          if (client->renderers_.contains(streamKey)) client->subscribe(streamKey,client->self_requested_height_);
        }
      });
      if (key.second==StreamKind::Video) owner.saw_video_ = true;
      std::lock_guard lock(owner.observer_mutex_);
      if (owner.sink_) owner.sink_->on_frame(key.first,key.second,frame);
    }
  };
  // Portal capture feeding the SDK raw share source. Kept for the client's
  // lifetime because the SDK may still call onStopSend after StopShare.
  // Also sends a synthetic VideoSource instead of the portal (start_share_source).
  struct ScreenShare final : IZoomSDKShareSource, CaptureSink {
    ZoomClient& owner;
    std::mutex mutex; IZoomSDKShareSender* sender = nullptr;  // guarded by mutex
    std::shared_ptr<VideoSource> synthetic; std::vector<uint8_t> buffer;  // guarded by mutex
    uint64_t index = 0, sent = 0; int last_result = -1;                   // guarded by mutex
    std::unique_ptr<PortalCapture> capture; bool source_set = false;  // worker thread
    Pump pump;  // synthetic source pacing; started/stopped on the worker
    UserId preview_user = 0; // set before starting capture/pump; reset after joining
    std::atomic<unsigned> generation{0};
    detail::ShareSendFailure failure;  // guarded by mutex
    explicit ScreenShare(ZoomClient& client) : owner(client) {}
    void reset_send() { sent=0; last_result=-1; failure={}; } // caller holds mutex
    // Caller holds mutex. Logs every error, changed result, or 75 successful sends.
    std::string send(const uint8_t* i420,uint32_t w,uint32_t h) {
      if (!sender || failure.stopped()) return {};
      const int result=static_cast<int>(sender->sendShareFrame(reinterpret_cast<char*>(const_cast<uint8_t*>(i420)),static_cast<int>(w),
        static_cast<int>(h),static_cast<int>(size_t(w)*h*3/2),FrameDataFormat_I420_LIMITED));
      if (result==SDKERR_SUCCESS) ++sent;
      std::string message;
      if (result!=SDKERR_SUCCESS || result!=last_result || (sent && sent%75==0))
        message="share sendShareFrame SDKError="+std::to_string(result)+" ("+error_name(static_cast<SDKError>(result))+") "+std::to_string(w)+"x"+std::to_string(h)+" sent="+std::to_string(sent);
      failure.observe(result,error_name(static_cast<SDKError>(result)),w,h,[this](const std::string& reason) {
        owner.post([this,g=generation.load(),reason] {
          if (g!=generation) return;
          owner.finish_share(reason);
          owner.error(reason);
          owner.refresh_participants();
        });
      });
      last_result=result; return message;
    }
    void preview(const Frame& f) {
      std::lock_guard lock(owner.observer_mutex_);
      if (owner.sink_) owner.sink_->on_frame(preview_user,StreamKind::Share,f);
    }
    void tick() {  // Pump thread
      std::string message;
      { std::lock_guard lock(mutex);
        if (!sender || !synthetic || failure.stopped()) return;
        synthetic->render(index++,buffer.data());
        const auto w=synthetic->width(), h=synthetic->height();
        const auto* y=buffer.data();
        preview({w,h,y,y+size_t(w)*h,y+size_t(w)*h*5/4,w,w/2,0,
          std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count()});
        message=send(y,w,h);
      }
      if (!message.empty()) owner.post([this,message] { owner.diagnostic(message); });
    }
    void onStartSend(IZoomSDKShareSender* s) override { { std::lock_guard lock(mutex); sender=s; } owner.post([this,g=generation.load()] { if (g!=generation) return; owner.diagnostic("share onStartSend"); owner.share_lifecycle_.sending(); }); }
    void onStopSend() override { { std::lock_guard lock(mutex); sender=nullptr; } owner.post([this,g=generation.load()] { if (g!=generation) return; owner.diagnostic("share onStopSend"); owner.finish_share("Screen share stopped by SDK", false); }); }
    void on_capture_status(const std::string& d) override { owner.post([this,d] { owner.diagnostic("share capture: "+d); }); }
    void on_capture_format(const CaptureInfo& i) override { owner.post([this,g=generation.load(),i] { owner.share_ready(g,i); }); }
    void on_capture_stopped(const std::string& r,bool failed) override { owner.post([this,g=generation.load(),r,failed] { owner.share_stopped(g,r,failed); }); }
    void on_capture_frame(const Frame& f) override {  // contiguous I420, capped at 15 fps by PortalCapture
      std::string message;
      preview(f);
      { std::lock_guard lock(mutex); message=send(f.y,f.width,f.height); }
      if (!message.empty()) owner.post([this,message] { owner.diagnostic(message); });
    }
  };
  // Virtual camera. The SDK drives it through IZoomSDKVideoSource; a Pump sends
  // at the source's rate once onStartSend arrives. Lives as long as the client.
  struct VirtualCamera final : IZoomSDKVideoSource {
    ZoomClient& owner;
    std::mutex mutex;  // guards everything below except registered and pump
    IZoomSDKVideoSender* sender = nullptr; bool sending = false;
    std::shared_ptr<VideoSource> source; detail::CameraFrame frame;
    unsigned preferred_height=0;
    unsigned last_width=0, last_height=0;
    uint64_t index = 0, sent = 0; int last_result = -1;
    bool registered = false;  // worker thread
    std::atomic<UserId> preview_user{0};
    Pump pump;
    explicit VirtualCamera(ZoomClient& client) : owner(client) {}
    void report(const std::string& d) { owner.post([this,d] { owner.diagnostic("virtual camera "+d); }); }
    VideoSourceCapability choose(IList<VideoSourceCapability>* caps, VideoSourceCapability suggest) {
      if (!preferred_height || !caps) return suggest;
      for (int i=0;i<caps->GetCount();++i) {
        const auto candidate=caps->GetItem(i);
        if (candidate.height==preferred_height) return candidate;
      }
      report("requested resolution not in SDK capabilities; using suggestion");
      return suggest;
    }
    void onInitialize(IZoomSDKVideoSender* s,IList<VideoSourceCapability>* caps,VideoSourceCapability& suggest) override {
      std::string list; if (caps) for (int i=0;i<caps->GetCount();++i) list+=" "+capability(caps->GetItem(i));
      { std::lock_guard lock(mutex); sender=s; const auto selected=choose(caps,suggest); frame.set_size(selected.width,selected.height); }
      report("onInitialize suggest="+capability(suggest)+" caps="+(list.empty()?" (none)":list));
    }
    void onPropertyChange(IList<VideoSourceCapability>* caps,VideoSourceCapability suggest) override {
      { std::lock_guard lock(mutex); const auto selected=choose(caps,suggest); frame.set_size(selected.width,selected.height); }
      report("onPropertyChange suggest="+capability(suggest));
    }
    void onStartSend() override { { std::lock_guard lock(mutex); sending=true; } report("onStartSend"); }
    void onStopSend() override { { std::lock_guard lock(mutex); sending=false; } report("onStopSend"); }
    void onUninitialized() override { { std::lock_guard lock(mutex); sender=nullptr; sending=false; frame.clear(); } report("onUninitialized"); }
    void tick() {  // Pump thread
      std::string message;
      { std::lock_guard lock(mutex);
        if (!sender || !sending || !source || !frame.ready()) return;
        const auto output=frame.render(*source,index++);
        if (!output.y) return;
        const int result=static_cast<int>(sender->sendVideoFrame(reinterpret_cast<char*>(const_cast<uint8_t*>(output.y)),static_cast<int>(output.width),
          static_cast<int>(output.height),static_cast<int>(size_t(output.width)*output.height*3/2),0));
        if (result==SDKERR_SUCCESS) ++sent;
        // Deliver preview after the unchanged SDK send; never resize the sender's buffer.
        if (const auto user=preview_user.load()) {
          std::lock_guard observerLock(owner.observer_mutex_);
          if (owner.sink_) owner.sink_->on_frame(user,StreamKind::Video,output);
        }
        if (result!=last_result || output.width!=last_width || output.height!=last_height || (sent && sent%(uint64_t(source->fps())*5)==0))
          message="sendVideoFrame SDKError="+std::to_string(result)+" sent="+std::to_string(sent)+" attempted="+std::to_string(index)+" size="+std::to_string(output.width)+"x"+std::to_string(output.height)+
            " source="+std::to_string(source->width())+"x"+std::to_string(source->height());
        last_result=result; last_width=output.width; last_height=output.height;
      }
      if (!message.empty()) report(message);
    }
  };
  uint64_t renderer_generation_=0;
  uint32_t self_observed_height_=0, self_requested_height_=0;
  bool self_probe_failed_=false;
  SdkCredentials credentials_;
  ZoomClientOptions options_;
  JoinParams params_;
  MediaSettings media_;
  std::optional<int> send_hd_, send_fps_, noise_;
  std::optional<bool> share_hardware_default_, annotation_hardware_default_;
  bool self_large_=false;
  unsigned camera_fps_cap_=0;
  std::optional<int> wave_noise_restore_;
  bool noise_audio_connected_=false;
  uint64_t meeting_number_ = 0;
  std::string jwt_;
  std::atomic<MeetingState> state_{MeetingState::Idle};
  std::recursive_mutex observer_mutex_;
  ClientEvents* events_ = nullptr; FrameSink* sink_ = nullptr;
  std::mutex queue_mutex_; std::condition_variable wake_;
  std::deque<std::function<void()>> commands_; bool stopping_ = false;
  mutable std::mutex devices_mutex_; std::vector<AudioDevice> mics_,speakers_;
  std::vector<CameraDevice> cameras_; std::string requested_camera_, requested_mic_, requested_speaker_;
  std::atomic<bool> audio_devices_dirty_{false}, camera_devices_dirty_{false};
  Clock::time_point next_meter_retry_{};
  std::optional<bool> self_video_on_;
  IAuthService* auth_ = nullptr; IMeetingService* meeting_ = nullptr; ISettingService* settings_ = nullptr;
  IMeetingParticipantsController* participants_ = nullptr;
  IMeetingAudioController* audio_ = nullptr; IMeetingVideoController* video_ = nullptr;
  IMeetingShareController* share_ = nullptr; IMeetingChatController* chat_ = nullptr;
  IMeetingRecordingController* recording_ = nullptr; IMeetingAICompanionController* ai_ = nullptr;
  detail::AdmitQueue admit_queue_;
  Clock::time_point admit_poll_{};
  IMeetingWaitingRoomController* waiting_ = nullptr; bool auto_admit_ = false;
  // Smart summary (worker thread). Handlers are valid for the current state only.
  using SmartState = detail::SmartSummaryState;
  IMeetingAICompanionSmartSummaryHelper* smart_ = nullptr; bool ai_requested_ = false;
  std::atomic<SmartState> smart_state_{SmartState::Unknown};
  IMeetingEnableSmartSummaryHandler* enable_handler_ = nullptr; IMeetingStartSmartSummaryHandler* start_handler_ = nullptr;
  IMeetingStopSmartSummaryHandler* stop_handler_ = nullptr;  // Started only; cleared on any other state and on leave
  bool starting_ = false, audio_only_ = false;
  bool authenticated_ = false;
  Clock::time_point authenticated_until_{};
  detail::ConnectWatchdog watchdog_;  // worker thread
  bool initialized_ = false, leave_requested_ = false, permission_ = false, raw_started_ = false, requested_permission_ = false;
  std::atomic<bool> saw_video_{false};
  std::atomic<VideoPermissionState> video_permission_{VideoPermissionState::Unavailable};
  // Host/co-host auto-request: once per role gain (worker thread).
  bool host_request_attempted_ = false, host_role_seen_ = false;
  mutable std::mutex permission_reason_mutex_; std::string permission_reason_;
  std::map<Key,std::unique_ptr<Renderer>> renderers_;
  std::map<UserId,uint32_t> share_sources_;
  const bool share_audio_channel_=[] { const auto* v=std::getenv("OMAROOM_SHARE_AUDIO_CHANNEL"); return v && std::string_view(v)=="1"; }();
  const bool engine_computer_sound_=[] { const auto* v=std::getenv("OMAROOM_ENGINE_COMPUTER_SOUND"); return v && std::string_view(v)=="1"; }();
  detail::EngineComputerSound engine_sound_;
  std::optional<Clock::time_point> engine_sound_begin_;
  unsigned engine_graph_index_=0;
  std::future<std::vector<std::string>> engine_graph_;
  void engine_sound_tick() {
    if (engine_graph_.valid() && engine_graph_.wait_for(std::chrono::seconds(0))==std::future_status::ready)
      for (const auto& line:engine_graph_.get()) diagnostic(line);
    if (!engine_sound_begin_ || engine_graph_index_>=2 || engine_graph_.valid()) return;
    const unsigned delay=engine_graph_index_==0?3:10;
    if (Clock::now()-*engine_sound_begin_<std::chrono::seconds(delay)) return;
    ++engine_graph_index_;
    diagnostic("engine PipeWire own graph +"+std::to_string(delay)+"s after Sharing_Self_Send_Begin");
    engine_graph_=std::async(std::launch::async,[] { return probe_own_pipewire_graph(); });
  }
  detail::AppAudioTap app_audio_;
  std::shared_ptr<detail::MicMixSource> mic_mix_;
  detail::MusicSettings music_settings_;
  bool music_original_restore_=false;
  bool original_preference_=false,computer_audio_probe_=false,computer_sound_before_=false;
  bool watch_apps_=false, sound_tone_=false;
  std::optional<bool> pending_share_picture_;
  uint64_t tone_sample_=0;
  std::vector<std::string> sound_keys_;
  Clock::time_point next_sound_update_{},mic_mix_wait_{};
  detail::ShareAudio share_audio_{[this](ShareAudioBlock& block) {
    if (sound_tone_) {
      for (size_t f=0;f<480;++f,++tone_sample_) {
        block[2*f]=static_cast<int16_t>(3276*std::sin(2*3.141592653589793*440*tone_sample_/48000));
        block[2*f+1]=static_cast<int16_t>(3276*std::sin(2*3.141592653589793*660*tone_sample_/48000));
      }
      return true;
    }
    if (sound_keys_.empty()) return false;
    block=app_audio_.read(); return true;
  },[this](std::string d) { post([this,d] { diagnostic(d); }); }};
  ScreenShare screen_{*this}; bool self_sharing_ = false;
  detail::ShareLifecycle share_lifecycle_{[this](ShareState state,const std::string& note,const std::string& log) {
    diagnostic(log); emit([&](auto& e) { e.on_share_state(state,note); });
  }};
  detail::VirtualAudioMic virtual_mic_{[this](std::string d) { post([this,d] { diagnostic(d); }); }};
  VirtualCamera camera_{*this};
  // Self preview when the SDK refuses a raw renderer on our own user ID
  // (non-host without recording privilege). Lives as long as the client.
  detail::SelfPreviewTap self_tap_{
    [this](UserId user,const Frame& frame) {
      std::lock_guard lock(observer_mutex_);
      if (sink_) sink_->on_frame(user,StreamKind::Video,frame);
    },
    [this](UserId user,uint32_t w,uint32_t h) {
      post([this,user,w,h] { diagnostic("Self preview tap delivered userID="+std::to_string(user)+" (self) size="+
        std::to_string(w)+"x"+std::to_string(h)+" (SDK camera pre-processor; no recording permission needed)"); });
    }};
  bool self_tap_failed_=false;  // setPreProcessor refused; retried after clear_streams
  detail::MicMeter mic_meter_;
  detail::SpeakerChime speaker_chime_;
  AudioTxMonitor tx_monitor_;
  std::optional<AudioTxSample> tx_previous_;
  bool tx_intent_=true, tx_active_self_=false;
  Clock::time_point next_tx_{}, next_tx_summary_{};
  std::vector<float> tx_summary_;
  int tx_max_=-1;
  void tx_tick(bool force=false) {
    if (state_!=MeetingState::InMeeting || leave_requested_) { tx_monitor_.reset(); return; }
    auto now=Clock::now();
    if (!force && now<next_tx_) return;
    next_tx_=now+std::chrono::milliseconds(200);
    if (!tx_previous_) next_tx_summary_=now+std::chrono::seconds(5);
    if (reconnect_audio_phase_) refresh_audio_connection();
    AudioTxSample s; s.mute_intent=tx_intent_;
    s.local_dbfs=mic_meter_started_?mic_meter_.reading().rms_db:-120;
    if (auto* self=participants_?participants_->GetMySelfUser():nullptr) {
      s.sdk_level=self->GetAudioVoiceLevel(); s.sdk_muted=self->IsAudioMuted();
      auto type=self->GetAudioJoinType();
      s.join=type==AUDIOTYPE_VOIP?AudioJoin::Voip:type==AUDIOTYPE_PHONE?AudioJoin::Phone:type==AUDIOTYPE_NONE?AudioJoin::None:AudioJoin::Unknown;
    }
    s.verdict=tx_monitor_.update(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count(),true,s);
    if (!tx_previous_ || tx_previous_->sdk_muted!=s.sdk_muted || tx_previous_->join!=s.join)
      diagnostic(std::string("[audio-tx] self join=")+audio_join_name(s.join)+" muted="+std::to_string(s.sdk_muted));
    const auto warning=[](AudioTxVerdict v) { return v==AudioTxVerdict::NotReaching || v==AudioTxVerdict::NoAudio || v==AudioTxVerdict::MuteMismatch; };
    if ((!tx_previous_ && warning(s.verdict)) || (tx_previous_ && tx_previous_->verdict!=s.verdict &&
        (warning(tx_previous_->verdict) || warning(s.verdict))))
      diagnostic(std::string("[audio-tx] verdict=")+audio_tx_name(s.verdict));
    tx_previous_=s;
    tx_summary_.push_back(s.local_dbfs); tx_max_=std::max(tx_max_,s.sdk_level);
    if (now>=next_tx_summary_) {
      std::sort(tx_summary_.begin(),tx_summary_.end());
      diagnostic(std::string("[audio-tx] summary local_dbfs_p95=")+std::to_string(tx_summary_[static_cast<size_t>(0.95 * (tx_summary_.size()-1))])+" sdk_level_max="+std::to_string(tx_max_)+
        " verdict="+audio_tx_name(s.verdict)+" muted="+std::to_string(s.sdk_muted)+" join="+audio_join_name(s.join)+" active_self_ever="+std::to_string(tx_active_self_));
      tx_summary_.clear(); tx_max_=-1; next_tx_summary_=now+std::chrono::seconds(5);
    }
    emit([&](auto& e) { e.on_audio_tx(s); });
  }
  detail::RawAudioMeter raw_audio_meter_;
  bool meter_voip_=false, audio_join_requested_=false;
  int reconnect_audio_phase_=0;
  std::string raw_audio_reason_="recording permission not available";
  std::string metered_mic_, meter_error_, tx_missing_mic_;
  bool mic_meter_started_=false;
  int pipewire_defaults_state_=-1;  // Logged on change only.
  Clock::time_point next_audio_level_{};
  UserId metered_self_=0;
  std::thread worker_;
  void post(std::function<void()> fn) {
    { std::lock_guard lock(queue_mutex_); if (stopping_) return; commands_.push_back(std::move(fn)); }
    wake_.notify_one();
  }
  template<class F> void emit(F fn) { std::lock_guard lock(observer_mutex_); if (events_) fn(*events_); }
  void error(const std::string& message) { emit([&](auto& e) { e.on_error(message); }); }
  void change(MeetingState state,const std::string& detail) { state_=state; emit([&](auto& e) { e.on_state(state,detail); }); }
  void fail(const std::string& message) { stop_audio_meters(); watchdog_.stop(); error(message); change(MeetingState::Failed,message); }
  void diagnostic(const std::string& message) { emit([&](auto& e) { e.on_diagnostic(message); }); }
  void meeting_over() { stop_audio_meters(); clear_streams(); smart_enter_state(smart_state_); raw_started_=false; permission_=false; video_permission_=VideoPermissionState::Unavailable; permission_reason({}); permission_status(); emit([](auto& e) { e.on_participants({}); e.on_waiting_room({}); e.on_audio_connected(false); }); }
  bool check(SDKError result,const char* operation,bool fatal=false) {
    diagnostic(std::string(operation)+" SDKError="+std::to_string(static_cast<int>(result)));
    watchdog_.record(Clock::now(),operation,static_cast<int>(result),error_name(result));
    if (result==SDKERR_SUCCESS) return true;
    const auto message=std::string(operation)+" SDK error="+std::to_string(static_cast<int>(result));
    if (fatal) fail(message); else error(message);
    return false;
  }
  bool ready() { if (state_==MeetingState::InMeeting && !leave_requested_) return true; error("Not in a meeting"); return false; }
  UserId self_id() { auto* self=participants_?participants_->GetMySelfUser():nullptr; return self?self->GetUserID():0; }
  void ai_report(const detail::SmartSummaryReport& r,std::optional<bool> on={}) {
    const auto message=detail::format_smart_summary(r);
    emit([&](auto& e) { e.on_ai_companion(on.value_or(r.state==SmartState::Started),message); });
  }
  void ai_note(const std::string& event,const std::string& note,std::optional<bool> on={}) { ai_report({smart_state_,event,"",0,"",note},on); }
  void ai_call(const std::string& event,const std::string& call,SDKError result,const std::string& note) {
    ai_report({smart_state_,event,call,static_cast<int>(result),error_name(result),note});
  }
  bool self_host() { auto* self=participants_?participants_->GetMySelfUser():nullptr; return self && self->IsHost(); }
  // SDK callbacks carrying handlers run inline on the worker (GLib dispatch) so
  // the handler is used before the callback returns; otherwise queue it.
  void on_worker(std::function<void()> fn) {
    if (std::this_thread::get_id()==worker_.get_id()) { fn(); return; }
    post([this,fn=std::move(fn)] { diagnostic("smart summary callback arrived off the worker thread; handler used after return"); fn(); });
  }
  void smart_enter_state(SmartState s,IMeetingEnableSmartSummaryHandler* enable=nullptr,IMeetingStartSmartSummaryHandler* start=nullptr,
                         IMeetingStopSmartSummaryHandler* stop=nullptr) {
    smart_state_=s; enable_handler_=enable; start_handler_=start; stop_handler_=stop;
  }
  // Entering a state callback: record it, report it, act if requested.
  void smart_enter(SmartState s,const std::string& event,IMeetingEnableSmartSummaryHandler* enable=nullptr,IMeetingStartSmartSummaryHandler* start=nullptr,
                   IMeetingStopSmartSummaryHandler* stop=nullptr) {
    if (state_!=MeetingState::InMeeting || leave_requested_) {  // stale after leave; never act
      smart_enter_state(s); ai_note(event,detail::smart_summary_note(s)+"; ignored: not in meeting"); return;
    }
    smart_enter_state(s,enable,start,stop);
    std::string note=detail::smart_summary_note(s);
    if (enable) note+=std::string("; IsForRequest=")+(enable->IsForRequest()?"true":"false");
    if (start) note+=std::string("; IsForRequest=")+(start->IsForRequest()?"true":"false");
    const bool actionable=s==SmartState::SupportedButDisabled || s==SmartState::EnabledButNotStarted;
    if (actionable && !ai_requested_) note+="; no action: enable_ai_companion not requested";
    ai_note(event,note);
    smart_act(event,false);
  }
  // Take the requested step for the current state. `explicit_call` also reports
  // states with nothing to do (from enable_ai_companion).
  void smart_act(const std::string& event,bool explicit_call) {
    const auto s=smart_state_.load();
    switch (detail::smart_summary_action(s,ai_requested_)) {
      case detail::SmartSummaryAction::Enable: {
        if (!enable_handler_) { ai_note(event,"IMeetingEnableSmartSummaryHandler null; cannot enable"); return; }
        const bool request=enable_handler_->IsForRequest();
        const auto result=enable_handler_->EnableSmartSummary();
        diagnostic("EnableSmartSummary SDKError="+std::to_string(static_cast<int>(result)));
        ai_call(event,"EnableSmartSummary",result,std::string("IsForRequest=")+(request?"true":"false")+"; "+
          (result!=SDKERR_SUCCESS?"enable failed":request?"only requested the host to enable; not enabled yet":"enabling; awaiting EnabledButNotStarted"));
        return;
      }
      case detail::SmartSummaryAction::Start: {
        if (!start_handler_) { ai_note(event,"IMeetingStartSmartSummaryHandler null; cannot start"); return; }
        const bool request=start_handler_->IsForRequest();
        const auto result=start_handler_->StartSmartSummary();
        diagnostic("StartSmartSummary SDKError="+std::to_string(static_cast<int>(result)));
        ai_call(event,"StartSmartSummary",result,std::string("IsForRequest=")+(request?"true":"false")+"; "+
          (result!=SDKERR_SUCCESS?"start failed":request?"only requested the host to start; not started yet":"starting; awaiting Started"));
        return;
      }
      case detail::SmartSummaryAction::None: break;
    }
    if (!explicit_call) return;
    if (s==SmartState::Unknown) ai_note(event,"requested; awaiting the first smart summary state callback");
    else ai_note(event,detail::smart_summary_note(s)+(s==SmartState::Started?"; already on":"; nothing to do"));
  }
  bool host_role() {
    auto* self=participants_?participants_->GetMySelfUser():nullptr;
    return self && (self->IsHost() || self->GetUserRole()==USERROLE_COHOST);
  }
  void permission_status() { emit([&](auto& e) { e.on_raw_recording_permission(permission_,raw_started_); }); }
  void stream_end(Key key) { std::lock_guard lock(observer_mutex_); if (sink_) sink_->on_stream_end(key.first,key.second); }
  void remove(Key key) {
    auto it=renderers_.find(key); if (it==renderers_.end()) return;
    if (it->second->local_tap) stop_self_tap();
    if (it->second->local_source) {
      camera_.preview_user=0;
      // Drain an in-flight local callback before ending the stream.
      std::lock_guard lock(camera_.mutex);
    }
    if (auto* renderer=it->second->renderer.load()) { check(renderer->unSubscribe(),("Raw unSubscribe userID="+std::to_string(key.first)).c_str()); check(destroyRenderer(renderer),"destroyRenderer"); }
    stream_end(key); renderers_.erase(it);
  }
  void clear_streams() {
    computer_audio_probe_=false;
    if (mic_mix_) {
      music_settings_.update(settings_?settings_->GetAudioSettings():nullptr,false,music_original_restore_,[this](std::string d) { diagnostic(d); });
      virtual_mic_.source(nullptr); mic_mix_.reset(); music_settings_.reset(); mic_mix_wait_={};
    }
    watch_apps_=false; app_audio_.meter_all(false);
    pending_share_picture_.reset();
    stop_screen(); self_sharing_=false;
    while (!renderers_.empty()) remove(renderers_.begin()->first);
    self_observed_height_=0; self_requested_height_=0; self_probe_failed_=false; self_tap_failed_=false;
  }
  void release_screen() {
    if (share_) engine_sound_.restore(share_,[this](std::string d) { diagnostic(d); });
    engine_sound_begin_.reset(); engine_graph_index_=0;
    share_audio_.stop();
    const bool keep_music=!share_audio_channel_ && mic_mix_ && (!sound_keys_.empty() || sound_tone_);
    if (share_audio_channel_ || (!watch_apps_ && !keep_music)) app_audio_.stop();
    if (watch_apps_ || keep_music) app_audio_.start();
    screen_.capture.reset(); screen_.pump.stop(); screen_.source_set=false;
    ++screen_.generation;  // capture is joined before invalidating all posted callbacks
    { std::lock_guard lock(screen_.mutex); screen_.sender=nullptr; screen_.synthetic.reset(); std::vector<uint8_t>().swap(screen_.buffer); }
    if (screen_.preview_user) stream_end({screen_.preview_user,StreamKind::Share});
    screen_.preview_user=0;
  }
  void stop_screen(const std::string& note="Screen share stopped") {
    share_lifecycle_.finish([this] { release_screen(); },[] { return true; },note);
  }
  bool finish_share(const std::string& note,bool stop_sdk=true) {
    const bool registered=screen_.source_set;
    // Tear down the portal before publishing Idle, even if StopShare fails.
    // Picker cancellation never asks the SDK to stop a nonexistent share.
    const bool result=share_lifecycle_.finish([this] { release_screen(); },[&] {
      return !(stop_sdk && registered && share_ && state_==MeetingState::InMeeting) ||
          check(share_->StopShare(),"StopShare");
    },note);
    if (computer_audio_probe_ && share_ && state_==MeetingState::InMeeting)
      check(share_->EnableShareComputerSound(computer_sound_before_),"Restore EnableShareComputerSound");
    computer_audio_probe_=false;
    return result;
  }
  void share_ready(unsigned generation,const CaptureInfo& i) {
    if (generation!=screen_.generation || !screen_.capture) return;
    diagnostic("share capture format="+i.format+" size="+std::to_string(i.width)+"x"+std::to_string(i.height)+
      " output="+std::to_string(i.frame_width)+"x"+std::to_string(i.frame_height)+" I420_LIMITED strides="+
      std::to_string(i.frame_width)+"/"+std::to_string(i.frame_width/2)+" fps<=15 (application cap; SDK exposes no size negotiation)");
    share_lifecycle_.captured();
    if (screen_.source_set) return;  // renegotiated size travels with each sendShareFrame
    if (state_!=MeetingState::InMeeting || leave_requested_) { stop_screen(); return; }
    auto* helper=GetRawdataShareSourceHelper();
    if (!helper) { error("Raw share source helper unavailable"); stop_screen("Screen share unavailable"); return; }
    app_audio_.start(); if (share_audio_channel_ && !engine_computer_sound_) share_audio_.prepare();
    screen_.source_set=check(engine_computer_sound_?detail::start_engine_picture(engine_sound_,share_,helper,&screen_,[this](std::string d) { diagnostic(d); }):helper->setExternalShareSource(&screen_, share_audio_channel_?&share_audio_:nullptr),"setExternalShareSource");
    if (!screen_.source_set) stop_screen("Could not start screen share");
  }
  void share_stopped(unsigned generation,const std::string& reason,bool failed) {
    if (generation!=screen_.generation || !screen_.capture) return;
    finish_share(reason);
    if (failed) error("Screen share failed: "+reason); else diagnostic("share capture stopped: "+reason);
    refresh_participants();
  }
  std::string waiting_name(unsigned int id) {
    auto* user=waiting_?waiting_->GetWaitingRoomUserInfoByID(id):nullptr;
    return user?text(user->GetUserName()):std::string();
  }
  void refresh_waiting() {
    std::vector<WaitingRoomUser> users;
    if (waiting_ && state_==MeetingState::InMeeting && !leave_requested_ && host_role())
      if (auto* list=waiting_->GetWaitingRoomLst())
        for (int i=0;i<list->GetCount();++i) {
          const auto id=list->GetItem(i); users.push_back({id,waiting_name(id)});
        }
    std::vector<unsigned> ids;
    for (const auto& user:users) ids.push_back(user.id);
    admit_queue_.reconcile(ids);
    emit([&](auto& e) { e.on_waiting_room(users); });
  }
  int admit_user(unsigned int id) {
    diagnostic("admitting waiting-room userID="+std::to_string(id)+" name="+waiting_name(id));
    const auto result=waiting_->AdmitToMeeting(id);
    diagnostic("AdmitToMeeting SDKError="+std::to_string(static_cast<int>(result))+" userID="+std::to_string(id));
    return static_cast<int>(result);
  }
  void admit_waiting(bool manual = false) {  // worker thread
    if ((!auto_admit_ && !manual) || !waiting_ || state_!=MeetingState::InMeeting || leave_requested_) return;
    if (!host_role()) { diagnostic("auto-admit waiting room: not host/co-host yet"); return; }
    auto* list=waiting_->GetWaitingRoomLst();
    const int count=list?list->GetCount():0;

    // Copy IDs: admission may synchronously change the SDK-owned list.
    std::vector<UserId> ids;
    for (int i=0;i<count;++i) ids.push_back(list->GetItem(i));
    admit_queue_.reconcile(ids);
    for (auto id:ids) admit_queue_.add(id);
  }
  void apply_camera() {  // worker thread, InMeeting
    bool active; { std::lock_guard lock(camera_.mutex); active=camera_.source!=nullptr; }
    auto* helper=GetRawdataVideoSourceHelper();
    if (active) {
      if (!helper) { error("Raw video source helper unavailable"); return; }
      if (!camera_.registered) camera_.registered=check(helper->setExternalVideoSource(&camera_,FrameDataFormat_I420_LIMITED),"setExternalVideoSource");
      if (camera_.registered && video_) check(video_->UnmuteVideo(),"UnmuteVideo (virtual camera)");
    } else if (camera_.registered) {
      if (video_) check(video_->MuteVideo(),"MuteVideo (virtual camera off)");
      if (helper) check(helper->setExternalVideoSource(nullptr,FrameDataFormat_I420_LIMITED),"setExternalVideoSource(nullptr)");
      camera_.registered=false;
    }
  }
  void try_subscribe(Renderer& stream) {
    if (stream.local && camera_.source && zc::receive_optimization()) {
      stream.local_source=true;
      camera_.preview_user=stream.key.first;
      stream.subscribed=true;
      stream.recovery.success();
      diagnostic("Self preview local external-camera frames; no SDK renderer subscription");
      return;
    }
    // Permission arriving later does not move the self tile back to a renderer:
    // the tap already shows the same camera, and switching would flash the tile.
    if (stream.local_tap) { stream.subscribed=true; stream.recovery.success(); return; }
    auto* renderer=stream.renderer.load();
    const auto resolution_for=[](uint32_t h) { return h <= 90 ? ZoomSDKResolution_90P :
      h <= 180 ? ZoomSDKResolution_180P : h <= 360 ? ZoomSDKResolution_360P :
      h <= 720 ? ZoomSDKResolution_720P : ZoomSDKResolution_1080P; };
    // The SDK grants one remote raw video subscription above 360p at a time;
    // a second one fails with SDKERR_WRONG_USAGE. Further remote tiles get 360p.
    uint32_t effective=std::min(stream.height.load(),stream.recovery.ceiling);
    if (!stream.local && stream.key.second==StreamKind::Video && effective>360) {
      for (auto& [key,other] : renderers_)
        if (other.get()!=&stream && !other->local && key.second==StreamKind::Video && other->subscribed && other->effective_height>360) {
          effective=360; break;
        }
    }
    if (!renderer) {
      const auto created=createRenderer(&renderer,&stream);
      if (created!=SDKERR_SUCCESS) {
        if (created==SDKERR_NO_PERMISSION && stream.local && start_self_tap(stream)) return;
        raw_failed(stream,created,"createRenderer",effective); return;
      }
      stream.renderer=renderer;
      stream.subscribed=false;
      stream.effective_height=0;
    }
    if (effective!=stream.effective_height) {
      const auto changed=renderer->setRawDataResolution(resolution_for(effective));
      if (changed!=SDKERR_SUCCESS) { raw_failed(stream,changed,"setRawDataResolution",effective); return; }
      stream.effective_height=effective;
      diagnostic("Raw resolution userID="+std::to_string(stream.key.first)+" effective="+std::to_string(effective)+"p (existing renderer)");
    }
    // A geometry change is a resolution update, never a new subscription.
    if (stream.subscribed) { raw_success(stream); return; }
    uint32_t source=stream.key.first;
    if (stream.key.second==StreamKind::Share) {
      auto it=share_sources_.find(source);
      if (it==share_sources_.end()) { raw_failed(stream,SDKERR_NO_SHARE_DATA,"share source unavailable",effective); return; }
      source=it->second;
    }
    const auto type=stream.key.second==StreamKind::Share?RAW_DATA_TYPE_SHARE:RAW_DATA_TYPE_VIDEO;
    auto result=renderer->subscribe(source,type);
    stream.subscribed=result==SDKERR_SUCCESS;
    if (stream.subscribed) { raw_success(stream); return; }
    if (result==SDKERR_NO_PERMISSION && stream.local) {
      if (auto* unused=stream.renderer.exchange(nullptr)) check(destroyRenderer(unused),"destroyRenderer");
      stream.effective_height=0;
      if (start_self_tap(stream)) return;
    }
    raw_failed(stream,result,"subscribe",effective);
  }
  // Worker thread. Shows our own camera on the self tile without the raw
  // renderer that the SDK gates on the host's local-recording privilege.
  bool start_self_tap(Renderer& stream) {
    if (self_tap_failed_) return false;
    auto* helper=GetRawdataVideoSourceHelper();
    if (!helper) { self_tap_failed_=true; diagnostic("Self preview tap unavailable: raw video source helper missing"); return false; }
    self_tap_.enable(stream.key.first);
    const auto result=helper->setPreProcessor(&self_tap_);
    diagnostic("Self preview tap setPreProcessor userID="+std::to_string(stream.key.first)+" SDKError="+
      std::to_string(result)+" ("+error_name(result)+"); raw self renderer needs recording permission");
    if (result!=SDKERR_SUCCESS) { self_tap_.disable(); self_tap_failed_=true; return false; }
    stream.local_tap=true; stream.subscribed=true; stream.effective_height=0;
    stream.recovery.success();
    return true;
  }
  void stop_self_tap() {
    self_tap_.disable();
    if (auto* helper=GetRawdataVideoSourceHelper()) {
      const auto result=helper->setPreProcessor(nullptr);
      diagnostic("Self preview tap setPreProcessor(nullptr) SDKError="+std::to_string(result)+" ("+error_name(result)+
        ") delivered="+std::to_string(self_tap_.delivered()));
    }
  }
  void raw_success(Renderer& stream) {
    diagnostic("Raw ready userID="+std::to_string(stream.key.first)+" effective="+
      std::to_string(stream.effective_height)+"p retries="+std::to_string(stream.recovery.failures));
    stream.recovery.success();
  }
  void raw_failed(Renderer& stream,SDKError result,const char* operation,uint32_t attempted) {
    const auto delay=stream.recovery.fail(result==SDKERR_WRONG_USAGE,result==SDKERR_NO_PERMISSION,attempted,Clock::now());
    unsigned active=0,medium=0,high=0;
    for (const auto& [key,other]:renderers_)
      if (!other->local && key.second==StreamKind::Video && other->subscribed) {
        ++active; medium+=other->effective_height>=360; high+=other->effective_height>360;
      }
    diagnostic("Raw "+std::string(operation)+" userID="+std::to_string(stream.key.first)+
      " SDKError="+std::to_string(result)+" attempted="+std::to_string(attempted)+
      "p attempt="+std::to_string(stream.recovery.failures)+
      (result==SDKERR_NO_PERMISSION?"; waiting for recording permission":"; retry in "+std::to_string(delay)+"ms")+
      " ceiling="+std::to_string(stream.recovery.ceiling)+"p remote-active="+std::to_string(active)+
      " remote-ge360="+std::to_string(medium)+" remote-gt360="+std::to_string(high));
    // Repeated refusals are capacity, not a transient: lowering this stream
    // alone cannot admit it when the other streams hold the budget.
    if (!stream.local && stream.key.second==StreamKind::Video && result==SDKERR_WRONG_USAGE && stream.recovery.wrong_usage>=2 && active)
      emit([id=stream.key.first](auto& e) { e.on_video_capacity_limited(id); });
  }
  void subscribe(Key key,uint32_t height) {
    if (zc::receive_optimization() && key.first==self_id() && key.second==StreamKind::Video && self_observed_height_)
      height=std::min(height,self_observed_height_);
    if (auto it=renderers_.find(key); it!=renderers_.end()) {
      auto& stream=*it->second;
      if (stream.height==height) return;
      stream.height=height;
      // Geometry changes cannot reset a failure's backoff or learned ceiling.
      if (!stream.recovery.failures) try_subscribe(stream);
      return;
    }
    diagnostic("Raw resolution userID="+std::to_string(key.first)+" class="+std::to_string(height)+"p");
    auto stream=std::make_unique<Renderer>(*this,key,height); auto* ptr=stream.get();
    renderers_.emplace(key,std::move(stream)); try_subscribe(*ptr);
  }

  void start_raw(bool may_request=false) {
    if (!recording_ || state_!=MeetingState::InMeeting || leave_requested_) return;
    if (raw_started_) {
      refresh_raw_audio_meter();
      for (auto& [key,stream]:renderers_) if (stream->recovery.permission_wait) try_subscribe(*stream);
      return;
    }
    const auto gate=recording_->CanStartRawRecording();
    const bool host=host_role();
    const auto step=detail::raw_gate_step(raw_gate(gate),host,may_request);
    diagnostic("CanStartRawRecording SDKError="+std::to_string(static_cast<int>(gate))+" ("+error_name(gate)+") role="+
      (host?"host/cohost":"participant")+" may_request="+(may_request?"true":"false")+" step="+detail::raw_gate_step_name(step));
    permission_=gate==SDKERR_SUCCESS;
    raw_audio_reason_="CanStartRawRecording SDKError="+std::to_string(static_cast<int>(gate))+" ("+error_name(gate)+")";
    if (step!=detail::RawGateStep::Start) {
      if (step==detail::RawGateStep::Wait) {
        if (video_permission_!=VideoPermissionState::Requested) { video_permission_=VideoPermissionState::NeedsHostPermission; permission_reason({}); }
      } else if (step==detail::RawGateStep::Unavailable) {
        const auto reason=detail::host_raw_refused_reason(error_name(gate));
        video_permission_=VideoPermissionState::Unavailable; permission_reason(reason);
        diagnostic("video permission Unavailable: "+reason);
      } else {
        if (host) host_request_attempted_=true;
        const auto result=recording_->RequestLocalRecordingPrivilege();
        watchdog_.record(Clock::now(),"RequestLocalRecordingPrivilege",static_cast<int>(result),error_name(result));
        const auto outcome=detail::raw_request_outcome(result==SDKERR_SUCCESS,host,error_name(gate),error_name(result));
        diagnostic("RequestLocalRecordingPrivilege SDKError="+std::to_string(static_cast<int>(result))+" ("+error_name(result)+") role="+
          (host?"host/cohost":"participant")+" -> "+(outcome.state==VideoPermissionState::Requested?"Requested":"Unavailable")+
          (outcome.reason.empty()?"":"; "+outcome.reason));
        video_permission_=outcome.state; permission_reason(outcome.reason);
        // Only a click reports an error toast; an automatic host attempt explains itself in the tiles.
        if (result!=SDKERR_SUCCESS && requested_permission_) error("RequestLocalRecordingPrivilege SDK error="+std::to_string(static_cast<int>(result)));
        if (result!=SDKERR_SUCCESS) requested_permission_=false;
      }
      permission_status(); return;
    }
    const auto started=recording_->StartRawRecording();
    raw_started_=check(started,"StartRawRecording");
    raw_audio_reason_="StartRawRecording SDKError="+std::to_string(static_cast<int>(started))+" ("+error_name(started)+")";
    video_permission_=raw_started_?VideoPermissionState::Granted:VideoPermissionState::Unavailable;
    permission_reason(raw_started_?std::string():"Zoom refused to start raw recording (StartRawRecording "+error_name(started)+").");
    permission_status();
    refresh_raw_audio_meter();
    if (raw_started_) for (auto& [key,stream] : renderers_) {
      (void)key;
      try_subscribe(*stream);
    }
  }
  static detail::RawGate raw_gate(SDKError gate) {
    return gate==SDKERR_SUCCESS?detail::RawGate::Success:gate==SDKERR_NO_PERMISSION?detail::RawGate::NoPermission:
           gate==SDKERR_WRONG_USAGE?detail::RawGate::WrongUsage:detail::RawGate::Other;
  }
  void permission_reason(std::string reason) { std::lock_guard lock(permission_reason_mutex_); permission_reason_=std::move(reason); }
  void refresh_permission() {
    if (!recording_) { video_permission_=VideoPermissionState::Unavailable; permission_status(); return; }
    const auto gate=recording_->CanStartRawRecording();
    const bool host=host_role();
    diagnostic("CanStartRawRecording SDKError="+std::to_string(static_cast<int>(gate))+" ("+error_name(gate)+") role="+(host?"host/cohost":"participant")+" (permission check)");
    permission_=gate==SDKERR_SUCCESS;
    raw_audio_reason_="CanStartRawRecording SDKError="+std::to_string(static_cast<int>(gate))+" ("+error_name(gate)+")";
    // Permitted is not Granted until raw recording actually runs: a non-host
    // joining with a local-recording token (or after a grant) is permitted at
    // join, and must start raw mode here or its renderers wait forever.
    if (permission_ && (host || requested_permission_ || !params_.app_privilege_token.empty() || !renderers_.empty())) {
      start_raw();
      if (raw_started_) return;
    }
    // A host/co-host of a meeting this account does not own is refused with
    // WRONG_USAGE: ask for the privilege once per role gain instead of waiting.
    if (!permission_ && detail::host_should_auto_request(raw_gate(gate),host,host_request_attempted_) &&
        video_permission_!=VideoPermissionState::Requested) {
      diagnostic("host/cohost refused raw recording; requesting local recording privilege automatically");
      start_raw(true); return;
    }
    if (!permission_ && host && raw_gate(gate)==detail::RawGate::Other) { start_raw(); return; }  // terminal: Unavailable with reason
    if (video_permission_==VideoPermissionState::Requested && !permission_) { permission_status(); return; }  // keep waiting on the host
    if (video_permission_==VideoPermissionState::Unavailable && !permission_ && host_request_attempted_ && host) { permission_status(); return; }  // keep the reason
    video_permission_=permission_ && raw_started_?VideoPermissionState::Granted:VideoPermissionState::NeedsHostPermission;
    if (video_permission_==VideoPermissionState::NeedsHostPermission) permission_reason({});
    permission_status();
  }
  // Role changes are seen in participant refreshes too (join as host, or a
  // host/co-host assignment without a change notification for this user).
  void note_self_role(bool host) {
    if (host==host_role_seen_) return;
    host_role_seen_=host;
    if (!host) { host_request_attempted_=false; return; }
    diagnostic("self role is now host/cohost; re-running the video permission check");
    refresh_permission();
  }
  void refresh_raw_audio_meter() {
    if (state_!=MeetingState::InMeeting || leave_requested_) return;
    const auto note=raw_audio_meter_.update(raw_started_,meter_voip_,raw_audio_reason_);
    if (!note.empty()) diagnostic(note);
  }
  void update_mic_mix() {
    if (share_audio_channel_ || state_!=MeetingState::InMeeting || leave_requested_ || !meter_voip_) return;
    const bool music=!sound_keys_.empty() || sound_tone_;
    if (music && !mic_mix_) {
      mic_mix_=std::make_shared<detail::MicMixSource>(app_audio_);
      virtual_mic_.source(mic_mix_);
      diagnostic("mic mix retained until leave: device-mic switch-back is unverified; real microphone stays in virtual source");
    }
    if (!mic_mix_) return;
    std::string id,name;
    for (const auto& d:mics()) if (d.is_selected) { id=d.id; name=d.name; break; }
    mic_mix_->microphone(id,name); mic_mix_->music(music,sound_tone_);
    if (music) app_audio_.start();
    bool original=original_preference_;
    if (noise_) original=original || microphone_noise_level(*noise_==5?-1:*noise_,name)==0;
    music_original_restore_=original;
    music_settings_.update(settings_?settings_->GetAudioSettings():nullptr,music,original,[this](std::string d) { diagnostic(d); });
    virtual_mic_.attach(settings_?settings_->GetAudioSettings():nullptr,false);
  }
  void refresh_audio_connection() {
    auto* self=participants_?participants_->GetMySelfUser():nullptr;
    const auto type=self?self->GetAudioJoinType():AUDIOTYPE_NONE;
    if (state_!=MeetingState::InMeeting || leave_requested_) reconnect_audio_phase_=0;
    if (audio_ && reconnect_audio_phase_==1 && type==AUDIOTYPE_NONE) {
      reconnect_audio_phase_=2; audio_join_requested_=true;
      if (!check(audio_->JoinVoip(),"JoinVoip (reconnect)")) reconnect_audio_phase_=0;
    } else if (audio_ && reconnect_audio_phase_==2 && type==AUDIOTYPE_VOIP) {
      reconnect_audio_phase_=0;
      check(tx_intent_?audio_->MuteAudio(self_id()):audio_->UnMuteAudio(self_id()),"Restore mute intent after audio reconnect");
    }
    if (type==AUDIOTYPE_NONE && audio_ && state_==MeetingState::InMeeting &&
        !leave_requested_ && !audio_join_requested_) {
      audio_join_requested_=true;
      check(audio_->JoinVoip(),"JoinVoip");
    }
    const bool connected=type==AUDIOTYPE_VOIP || type==AUDIOTYPE_PHONE;
    if (connected!=noise_audio_connected_) {
      noise_audio_connected_=connected;
      wave_noise_restore_.reset();
      if (connected) { music_settings_.reapply_next(); refresh_devices(); }
    }
    meter_voip_=type==AUDIOTYPE_VOIP;
    refresh_raw_audio_meter();
    update_mic_mix();
    emit([&](auto& e) { e.on_audio_connected(connected); });
  }
  void refresh_participants() {
    if (!participants_ || state_!=MeetingState::InMeeting) return;
    share_sources_.clear();
    if (share_) if (auto* users=share_->GetViewableSharingUserList()) for (int i=0;i<users->GetCount();++i) {
      const auto id=users->GetItem(i); auto* sources=share_->GetSharingSourceInfoList(id);
      if (sources && sources->GetCount()) share_sources_[id]=sources->GetItem(0).shareSourceID;
    }
    std::vector<Participant> all;
    if (auto* list=participants_->GetParticipantsList()) for (int i=0;i<list->GetCount();++i) {
      if (auto* u=participants_->GetUserByUserID(list->GetItem(i))) all.push_back({u->GetUserID(),text(u->GetUserName()),
        u->IsMySelf(),u->IsHost(),u->GetUserRole()==USERROLE_COHOST,u->IsAudioMuted(),u->IsMySelf()?self_video_on_.value_or(u->IsVideoOn()):u->IsVideoOn(),
        u->IsMySelf() ? self_sharing_ : share_sources_.contains(u->GetUserID()),u->IsRaiseHand(),u->IsTalking()});
    }
    for (auto it=renderers_.begin();it!=renderers_.end();) {
      auto key=it->first; ++it;
      bool available=false;
      for (const auto& p:all) if (p.id==key.first) available=key.second==StreamKind::Share?share_sources_.contains(p.id):p.video_on;
      if (!available) remove(key);
      else if (key.second==StreamKind::Share) {
        auto& stream=*renderers_.at(key);
        if (auto* r=stream.renderer.load(); r && r->getSubscribeId()!=share_sources_.at(key.first)) {
          check(r->unSubscribe(),"Raw share unSubscribe"); stream.subscribed=false; stream.received=false; try_subscribe(stream);
        }
      }
    }
    emit([&](auto& e) { e.on_participants(all); });
    for (const auto& p:all) if (p.is_self) { note_self_role(p.is_host || p.is_cohost); break; }
  }
  void attach_controllers() {
    participants_=meeting_->GetMeetingParticipantsController(); audio_=meeting_->GetMeetingAudioController();
    video_=meeting_->GetMeetingVideoController(); share_=meeting_->GetMeetingShareController(); chat_=meeting_->GetMeetingChatController();
    recording_=meeting_->GetMeetingRecordingController(); ai_=meeting_->GetMeetingAICompanionController();
    waiting_=meeting_->GetMeetingWaitingRoomController();
    if (participants_) check(participants_->SetEvent(this),"Participants SetEvent");
    if (audio_) check(audio_->SetEvent(this),"Audio SetEvent");
    if (video_) {
      check(video_->SetEvent(this),"Video SetEvent");
      apply_video_preference();
    }
    if (share_) check(share_->SetEvent(this),"Share SetEvent");
    if (chat_) check(chat_->SetEvent(this),"Chat SetEvent");
    if (recording_) check(recording_->SetEvent(this),"Recording SetEvent");
    if (ai_) {
      check(ai_->SetEvent(this),"AI SetEvent");
      diagnostic(std::string("AI Companion IsTurnOnAllAICompanionsSupported=")+(ai_->IsTurnOnAllAICompanionsSupported()?"true":"false")+
        " CanTurnOnAllAICompanions="+(ai_->CanTurnOnAllAICompanions()?"true":"false")+
        " CanRequestTurnOnAllAICompanions="+(ai_->CanRequestTurnOnAllAICompanions()?"true":"false"));
      smart_=ai_->GetMeetingAICompanionSmartSummaryHelper();
      diagnostic(std::string("GetMeetingAICompanionSmartSummaryHelper ")+(smart_?"available":"null (fallback: TurnOnAllAICompanions)"));
      if (smart_) { smart_->SetEvent(this); diagnostic("SmartSummaryHelper SetEvent"); }
      else ai_note("GetMeetingAICompanionSmartSummaryHelper","helper null; enable_ai_companion falls back to TurnOnAllAICompanions");
    }
    if (waiting_) {
      check(waiting_->SetEvent(this),"WaitingRoom SetEvent");
      diagnostic(std::string("waiting room supported=")+(waiting_->IsSupportWaitingRoom()?"true":"false")+
        " on-entry="+(waiting_->IsWaitingRoomOnEntryFlagOn()?"true":"false"));
    }
    refresh_permission();
    refresh_participants(); refresh_devices(); refresh_audio_connection();
    refresh_cameras(true);
    virtual_mic_.attach(settings_?settings_->GetAudioSettings():nullptr,!mic_mix_);
    apply_camera(); refresh_waiting(); admit_waiting();
  }
  template<class List> static std::vector<AudioDevice> devices(List* list) {
    std::vector<AudioDevice> result;
    if (list) for (int i=0;i<list->GetCount();++i) if (auto* d=list->GetItem(i)) result.push_back({text(d->GetDeviceId()),text(d->GetDeviceName()),d->IsSelectedDevice()});
    return result;
  }
  // SDK lists without "Same as System" pseudo-entries, with the PipeWire
  // default marked by exact id (= node.name) match.
  std::pair<std::vector<AudioDevice>,std::vector<AudioDevice>> audio_lists(IAudioSettingContext* a) {
    auto mic=devices(a->GetMicList()), speaker=devices(a->GetSpeakerList());
    const auto sdk_source=detail::fold_same_as_system(mic), sdk_sink=detail::fold_same_as_system(speaker);
    const auto system=detail::read_pipewire_defaults();
    if (int(system.ok)!=pipewire_defaults_state_) {
      pipewire_defaults_state_=int(system.ok);
      diagnostic(system.ok?"PipeWire defaults source="+system.source+" sink="+system.sink:"PipeWire defaults unavailable; using SDK Same as System entries");
    }
    detail::mark_system_default(mic,system.source,sdk_source);
    detail::mark_system_default(speaker,system.sink,sdk_sink);
    return {std::move(mic),std::move(speaker)};
  }
  // SDK IDs are opaque. Match device names to USB-backed V4L2 sysfs entries;
  // virtual ISP/loopback cameras have no USB device ancestor.
  static bool usb_camera(const CameraDevice& camera) {
    std::error_code ec;
    for (const auto& entry:std::filesystem::directory_iterator("/sys/class/video4linux",ec)) {
      std::ifstream name_file(entry.path()/"name"); std::string name; std::getline(name_file,name);
      if (name.empty() || (camera.name.empty() || (camera.name.find(name)==std::string::npos && name.find(camera.name)==std::string::npos))) continue;
      const auto path=std::filesystem::canonical(entry.path()/"device",ec);
      if (ec) { ec.clear(); continue; }
      for (const auto& part:path) if (part.string().starts_with("usb")) return true;
    }
    return false;
  }
  void refresh_cameras(bool select=false) {
    auto* video=settings_?settings_->GetVideoSettings():nullptr;
    if (!video) { if (select) error("SDK camera settings unavailable"); return; }
    const auto read=[video] {
      std::vector<CameraDevice> result;
      if (auto* list=video->GetCameraList()) for (int i=0;i<list->GetCount();++i)
        if (auto* d=list->GetItem(i)) result.push_back({text(d->GetDeviceId()),text(d->GetDeviceName()),d->IsSelectedDevice()});
      return result;
    };
    auto list=read();
    if (select) {
      if (requested_camera_.empty() && std::none_of(list.begin(),list.end(),[](const auto& d) { return d.is_selected; })) {
        auto usb=std::find_if(list.begin(),list.end(),usb_camera);
        if (usb!=list.end()) requested_camera_=usb->id;
      }
      const auto chosen=detail::choose_device(list,requested_camera_,[](const auto& d) { return d.is_selected; });
      if (chosen>=0 && !list[static_cast<size_t>(chosen)].is_selected) {
        const auto result=video->SelectCamera(list[static_cast<size_t>(chosen)].id.c_str());
        if (result!=SDKERR_SUCCESS) diagnostic("Camera selection unavailable SDKError="+std::to_string(result));
        list=read();
      }
    }
    bool changed;
    { std::lock_guard lock(devices_mutex_); changed=cameras_!=list; cameras_=list; }
    if (changed) {
      std::string selected="none";
      for (const auto& d:list) if (d.is_selected) { selected=d.name; break; }
      diagnostic("Camera devices changed: count="+std::to_string(list.size())+" selected="+selected);
      emit([&](auto& e) { e.on_cameras(list); });
    }
  }
  void refresh_devices() {
    if (!settings_) return;
    if (auto* a=settings_->GetAudioSettings()) {
      auto [mic,speaker]=audio_lists(a);
      auto select=[&](const auto& list,std::string& preferred,bool input) {
        const bool missing=!preferred.empty() && std::none_of(list.begin(),list.end(),[&](const auto& d) { return d.id==preferred; });
        if (input && !missing) tx_missing_mic_.clear();
        if (input && missing && tx_missing_mic_!=preferred) {
          tx_missing_mic_=preferred;
          diagnostic("[audio-tx] warning preferred microphone missing id="+preferred+"; using available fallback");
        }
        const auto chosen=detail::choose_device(list,preferred,[](const auto& d) { return d.is_selected; });
        if (chosen<0 || list[static_cast<size_t>(chosen)].is_selected) return;
        const auto& d=list[static_cast<size_t>(chosen)];
        const auto result=input?a->SelectMic(d.id.c_str(),d.name.c_str()):a->SelectSpeaker(d.id.c_str(),d.name.c_str());
        if (result!=SDKERR_SUCCESS) diagnostic(std::string(input?"Microphone":"Speaker")+" selection unavailable SDKError="+std::to_string(result));
      };
      select(mic,requested_mic_,true); select(speaker,requested_speaker_,false);
      std::tie(mic,speaker)=audio_lists(a);
      bool changed;
      { std::lock_guard lock(devices_mutex_); changed=mics_!=mic || speakers_!=speaker; mics_=mic; speakers_=speaker; }
      if (changed) wave_noise_restore_.reset();
      if (noise_ && !music_settings_.active()) {
        std::string selectedName;
        for (const auto& device:mic) if (device.is_selected) selectedName=device.name;
        const bool wave=microphone_noise_level(-1,selectedName)==0;
        const int level=microphone_noise_level(*noise_==5?-1:*noise_,selectedName);
        if (!wave_noise_restore_ || *wave_noise_restore_!=level) {
          // None is an initialization sentinel, rejected by Linux 7.1.5.
          // Off uses original input; never substitute Auto and call it Off.
          const auto result=detail::apply_noise_preference(a,level);
          setting_result(result,level==0?"settings noise Off: EnableMicOriginalInput(1)":
            "settings SetSuppressBackgroundNoiseLevel="+std::to_string(level));
          const auto actual=a->GetSuppressBackgroundNoiseLevel();
          diagnostic("settings microphone noise requested="+std::to_string(level)+
            " SDK actual="+std::to_string(static_cast<int>(actual))+(wave?" Wave XLR":" other device")+
            (level==0?"; Off uses original input; Linux has no original-input getter":""));
          emit([&](auto& e) { e.on_noise_suppression(level,static_cast<int>(actual),level==0?static_cast<int>(result):-1); });
          // Retry failures on device refresh and always on audio-connect transition.
          if (result==SDKERR_SUCCESS && (level==0 || static_cast<int>(actual)==level)) wave_noise_restore_=level;
        }
      }
      if (changed) {
        auto selected=[](const auto& list) { for (const auto& d:list) if (d.is_selected) return d.name; return std::string("none"); };
        diagnostic("Audio devices changed: microphones="+std::to_string(mic.size())+" speakers="+std::to_string(speaker.size())+
          " microphone="+selected(mic)+" speaker="+selected(speaker));
        emit([](auto& e) { e.on_audio_devices(); });
      }
      if (!leave_requested_) { refresh_mic_meter(); update_mic_mix(); }
    }
  }
  void onComputerMicDeviceChanged(IList<IMicInfo*>*) override { audio_devices_dirty_=true; }
  void onComputerSpeakerDeviceChanged(IList<ISpeakerInfo*>*) override { audio_devices_dirty_=true; }
  void onDefaultMicDeviceChanged(const zchar_t*,const zchar_t*) override { audio_devices_dirty_=true; }
  void onDefaultSpeakerDeviceChanged(const zchar_t*,const zchar_t*) override { audio_devices_dirty_=true; }
  void onComputerCamDeviceChanged(IList<ICameraInfo*>*) override { camera_devices_dirty_=true; }
  void onDefaultCamDeviceChanged(const zchar_t*,const zchar_t*) override { camera_devices_dirty_=true; }
  void refresh_mic_meter() {
    std::string id,name;
    for (const auto& d:mics()) if (d.is_selected) { id=d.id; name=d.name; break; }
    if (id.empty()) { mic_meter_.stop(); mic_meter_started_=false; metered_mic_.clear(); return; }
    if (mic_meter_started_ && id==metered_mic_ && mic_meter_.error().empty()) return;
    if (id==metered_mic_ && Clock::now()<next_meter_retry_) return;
    next_meter_retry_=Clock::now()+std::chrono::seconds(2);
    metered_mic_=id; mic_meter_started_=true;
    mic_meter_.start(id,name);
    const auto issue=mic_meter_.error();
    if (issue!=meter_error_) diagnostic(issue.empty()?"Microphone meter recovered":"Microphone meter unavailable: "+issue);
    meter_error_=issue;
  }
  void stop_audio_meters() {
    raw_audio_meter_.stop(); raw_audio_meter_.levels.clear();
    mic_meter_.stop(); mic_meter_started_=false; metered_mic_.clear();
    for (const auto& [id,level]:raw_audio_meter_.levels.sample()) {
      (void)level; emit([&](auto& e) { e.on_audio_level(id,0); });
    }
    emit([&](auto& e) { e.on_audio_level(metered_self_,0); });
    metered_self_=0;
  }
  void audio_level_tick() {
    tx_tick();
    const auto now=Clock::now();
    if (now<next_audio_level_) return;
    next_audio_level_=now+std::chrono::milliseconds(100);
    if (mic_meter_started_) {
      const auto id=self_id();
      if (id!=metered_self_) emit([&](auto& e) { e.on_audio_level(metered_self_,0); });
      metered_self_=id;
      emit([&](auto& e) { const auto reading=mic_meter_.reading(); e.on_microphone_levels(id,reading.rms_level,reading.peak_level,reading.held_peak_db); });
      const auto issue=mic_meter_.error();
      if (issue!=meter_error_) { meter_error_=issue; if (!issue.empty()) diagnostic("Microphone meter unavailable: "+issue); }
      if (!issue.empty()) refresh_mic_meter();
    }
    if (state_==MeetingState::InMeeting && !leave_requested_) {
      refresh_raw_audio_meter();
      for (const auto& [id,reading]:raw_audio_meter_.levels.readings(now))
        emit([&](auto& e) { e.on_raw_audio_level(id,reading.rms_db,reading.peak_db); });
      for (const auto& [id,level]:raw_audio_meter_.levels.sample_levels(now))
        if (id!=self_id()) emit([&](auto& e) { e.on_audio_levels(id,level.first,level.second); });
    }
  }
  // The pick is the preference even when it cannot be applied yet: before
  // SDKAuth there are no settings, and an unplugged device may return.
  void select_device(const std::string& id,bool mic) { post([this,id,mic] {
    if (id.empty()) return;
    (mic?requested_mic_:requested_speaker_)=id;
    const char* kind=mic?"microphone":"speaker";
    auto* a=settings_?settings_->GetAudioSettings():nullptr;
    if (!a) { diagnostic(std::string("preferred ")+kind+" queued until SDK audio settings are ready id="+id); return; }
    const auto list=mic?mics():speakers();
    for (const auto& d:list) if (d.id==id) {
      check(mic?a->SelectMic(id.c_str(),d.name.c_str()):a->SelectSpeaker(id.c_str(),d.name.c_str()),mic?"SelectMic":"SelectSpeaker"); refresh_devices(); return;
    }
    diagnostic(std::string("preferred ")+kind+" not present id="+id+"; selected when it appears");
    refresh_devices();
    emit([](auto& e) { e.on_audio_devices(); });  // Lets the UI drop an optimistic pick.
  }); }
  void cleanup() {
    authenticated_ = false;
    virtual_mic_.stop();
    self_video_on_.reset();
    meter_voip_=false; audio_join_requested_=false;
    raw_audio_reason_="recording controller unavailable";
    stop_audio_meters();
    clear_streams(); video_permission_=VideoPermissionState::Unavailable;
    if (raw_started_ && recording_) recording_->StopRawRecording();
    if (participants_) participants_->SetEvent(nullptr);
    if (audio_) audio_->SetEvent(nullptr);
    if (video_) video_->SetEvent(nullptr);
    if (share_) share_->SetEvent(nullptr);
    if (chat_) chat_->SetEvent(nullptr);
    if (recording_) recording_->SetEvent(nullptr);
    if (smart_) smart_->SetEvent(nullptr);
    if (ai_) ai_->SetEvent(nullptr);
    if (waiting_) waiting_->SetEvent(nullptr);
    if (meeting_) { meeting_->SetEvent(nullptr); DestroyMeetingService(meeting_); meeting_=nullptr; }
    if (auth_) { auth_->SetEvent(nullptr); DestroyAuthService(auth_); auth_=nullptr; }
    if (settings_) {
      if (auto* a=settings_->GetAudioSettings()) a->SetAudioDeviceEvent(nullptr);
      if (auto* v=settings_->GetVideoSettings()) v->SetVideoDeviceEvent(nullptr);
      DestroySettingService(settings_); settings_=nullptr;
    }
    audio_devices_dirty_=false; camera_devices_dirty_=false;
    if (initialized_) { CleanUPSDK(); initialized_=false; }
    admit_queue_.clear();
    participants_=nullptr; audio_=nullptr; video_=nullptr; share_=nullptr; chat_=nullptr; recording_=nullptr; ai_=nullptr; waiting_=nullptr;
    smart_=nullptr; smart_enter_state(SmartState::Unknown);
    raw_started_=false; share_sources_.clear();
    camera_.registered=false; { std::lock_guard lock(camera_.mutex); camera_.sender=nullptr; camera_.sending=false; camera_.frame.clear(); }
  }
  // The SDK dispatches callbacks on the default GLib context, which only this
  // worker may iterate. Qt's GLib event dispatcher holds it on the Qt main
  // thread while polling, so a non-blocking iteration here would never run.
  static bool default_context_available() {
    for (int i=0;i<40;++i) {
      if (g_main_context_acquire(nullptr)) { g_main_context_release(nullptr); return true; }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }
  void connect_timed_out() {
    const auto message=watchdog_.message(); watchdog_.stop();
    leave_meeting(false);
    cleanup();
    fail(message);
  }
  void run() {
    pthread_setname_np(pthread_self(), "zc-sdk");
    for (;;) {
      std::deque<std::function<void()>> work;
      { std::unique_lock lock(queue_mutex_); wake_.wait_for(lock,std::chrono::milliseconds(5),[this] { return stopping_ || !commands_.empty(); });
        if (stopping_) break;
        work.swap(commands_);
      }
      for (auto& fn:work) fn();
      for (int i=0;i<32 && g_main_context_pending(nullptr);++i) g_main_context_iteration(nullptr,FALSE);
      if (watchdog_.expired(Clock::now())) connect_timed_out();
      if (audio_devices_dirty_.exchange(false)) refresh_devices();
      if (camera_devices_dirty_.exchange(false)) refresh_cameras(true);
      if (state_==MeetingState::InMeeting && !leave_requested_)
        for (auto& [key,stream]:renderers_)
          if (stream->recovery.due(Clock::now())) {
            diagnostic("Raw retry userID="+std::to_string(key.first));
            try_subscribe(*stream);
          } else if (stream->subscribed && stream->recovery.raise_due(stream->height,Clock::now())) {
            stream->recovery.raise(Clock::now());
            diagnostic("Raw ceiling userID="+std::to_string(key.first)+" raised to "+
              std::to_string(stream->recovery.ceiling)+"p");
            try_subscribe(*stream);
          }
      if (Clock::now()>=admit_poll_) {
        admit_poll_=Clock::now()+std::chrono::milliseconds(100);
        if (waiting_ && state_==MeetingState::InMeeting && !leave_requested_ && host_role()) {
          std::vector<unsigned> ids;
          if (auto* list=waiting_->GetWaitingRoomLst())
            for (int i=0;i<list->GetCount();++i) ids.push_back(list->GetItem(i));
          admit_queue_.reconcile(ids);
          if (auto_admit_) for (auto id:ids) admit_queue_.add(id);
          admit_queue_.tick(Clock::now(),[this](unsigned id) { return admit_user(id); });
        } else admit_queue_.clear();
      }
      audio_level_tick();
      engine_sound_tick();
      if (state_==MeetingState::InMeeting && !leave_requested_) { virtual_mic_.tick(); if (share_audio_channel_) share_audio_.tick(); }
      if (Clock::now()>=next_sound_update_ && (watch_apps_ || share_state()!=ShareState::Idle || mic_mix_ || !sound_keys_.empty() || sound_tone_)) {
        next_sound_update_=Clock::now()+std::chrono::milliseconds(100);
        update_mic_mix();
        const auto apps=app_audio_.apps(); auto sound=app_audio_.state();
        sound.apps=sound_keys_; sound.sending=share_audio_.sending() && (!sound_keys_.empty() || sound_tone_);
        if (!sound.sending) { sound.left=0; sound.right=0; }
        if (!app_audio_.error().empty()) sound.error=app_audio_.error();
        if (!share_audio_.error().empty()) sound.error=share_audio_.error();
        sound.through_mic=!share_audio_channel_; sound.muted=tx_intent_;
        if (auto* self=participants_?participants_->GetMySelfUser():nullptr) sound.muted=sound.muted || self->IsAudioMuted();
        if (mic_mix_) {
          sound.retained_mic=true; sound.sending=virtual_mic_.sending() && !sound.muted;
          sound.left=sound.right=sound.sending?mic_mix_->level():0;
          sound.error=virtual_mic_.error();
          if (!music_settings_.error().empty()) sound.error=music_settings_.error();
          if (!mic_mix_->error().empty()) sound.error=mic_mix_->error();
          if (!sound.muted && !virtual_mic_.started()) {
            if (mic_mix_wait_==Clock::time_point{}) mic_mix_wait_=Clock::now();
            if (sound.error.empty() && Clock::now()-mic_mix_wait_>std::chrono::milliseconds(500))
              sound.error="Sound isn't reaching the meeting (waiting for SDK onMicStartSend)";
          } else mic_mix_wait_={};
        }
        if (!sound.error.empty()) sound.sending=false;
        if (sound_keys_.empty() && !sound_tone_) { sound.left=0; sound.right=0; sound.silent_seconds=0; sound.missing=false; }
        emit([&](auto& e) { e.on_audio_apps(apps); e.on_share_audio_state(sound); });
        if (share_audio_.sending()) share_lifecycle_.sending();
      }

    }
    leave_meeting(false);
    cleanup();
    app_audio_.stop();
  }
  void onAuthenticationReturn(AuthResult result) override { post([this,result] {
    diagnostic("onAuthenticationReturn AuthResult="+std::to_string(static_cast<int>(result)));
    if (leave_requested_ || !meeting_) return;
    if (result!=AUTHRET_SUCCESS) { fail("SDK authentication failed: "+std::to_string(static_cast<int>(result))); return; }
    authenticated_ = true;
    authenticated_until_ = Clock::now() + std::chrono::minutes(110);
    emit([](auto& e) { e.on_phase("SDK authenticated (Ready)"); });
    if (auto* audio=settings_->GetAudioSettings()) check(audio->EnableAutoJoinAudio(true),"EnableAutoJoinAudio");
    apply_perf_settings();
    refresh_devices();
    refresh_cameras(true);
    if (audio_only_) { watchdog_.stop(); change(MeetingState::Idle,"SDK audio settings ready"); return; }
    send_meeting_request();
  }); }
  void send_meeting_request() {
    if (starting_) {
      StartParam start{}; start.userType=SDK_UT_WITHOUT_LOGIN;
      auto& p=start.param.withoutloginStart;
      p.meetingNumber=meeting_number_; p.userName=params_.display_name.c_str();
      p.userZAK=params_.zak.c_str(); p.zoomuserType=ZoomUserType_APIUSER;
      p.isVideoOff=params_.start_video_off;
      if (!check(detail::prepare_meeting_audio(p,settings_->GetAudioSettings(),params_.start_muted),"Configure meeting audio",true)) return;
      emit([](auto& e) { e.on_phase("Join/Start sent"); });
      if (check(meeting_->Start(start),"Start",true)) watchdog_.waiting_for(Clock::now(),"a meeting status after Start");
      return;
    }
    JoinParam join{}; join.userType=SDK_UT_WITHOUT_LOGIN;
    auto& p=join.param.withoutloginuserJoin;
    p.meetingNumber=meeting_number_; p.userName=params_.display_name.c_str(); p.psw=params_.passcode.c_str();
    // userZAK identifies the OAuth account for non-owner joins too. The Join
    // struct has no zoomuserType; customer_key/vanityID are not user identity.
    p.userZAK=params_.zak.empty()?nullptr:params_.zak.c_str(); p.isVideoOff=params_.start_video_off;
    p.app_privilege_token=params_.app_privilege_token.empty()?nullptr:params_.app_privilege_token.c_str();
    if (!params_.app_privilege_token.empty()) diagnostic("Join with local-recording join token (value withheld)");
    if (!check(detail::prepare_meeting_audio(p,settings_->GetAudioSettings(),params_.start_muted),"Configure meeting audio",true)) return;
    emit([](auto& e) { e.on_phase("Join/Start sent"); });
    if (check(meeting_->Join(join),"Join",true)) watchdog_.waiting_for(Clock::now(),"a meeting status after Join");
  }
  void onZoomIdentityExpired() override { post([this] { emit([](auto& e) { e.on_sign_in_required(); }); }); }
  void onZoomAuthIdentityExpired() override { post([this] { authenticated_ = false; error("SDK authentication is expiring; rejoin with a new JWT"); }); }
  void onMeetingStatusChanged(MeetingStatus status,int result) override { post([this,status,result] {
    emit([&](auto& e) { e.on_sdk_status(static_cast<int>(status),result); });
    diagnostic("onMeetingStatusChanged MeetingStatus="+std::to_string(static_cast<int>(status))+" result="+std::to_string(result));
    if (keeps_failure(state_,static_cast<int>(status))) {
      watchdog_.stop();
      if (status==MEETING_STATUS_DISCONNECTING) leave_requested_=true; else meeting_over();
      return;
    }
    const auto info=meeting_status(static_cast<int>(status),result,state_);
    const auto& detail=info.message;
    if (leave_requested_ && status!=MEETING_STATUS_ENDED && status!=MEETING_STATUS_IDLE && status!=MEETING_STATUS_FAILED) return;
    emit([&](auto& e) { e.on_meeting_action(info.action); e.on_meeting_notice(info.announce?info.message:""); });
    switch (status) {  // settled states end the connect timeout; others count as progress
      case MEETING_STATUS_WAITINGFORHOST: case MEETING_STATUS_IN_WAITING_ROOM: case MEETING_STATUS_INMEETING:
      case MEETING_STATUS_FAILED: case MEETING_STATUS_ENDED: case MEETING_STATUS_IDLE: watchdog_.stop(); break;
      default: break; // Reconnection is owned by the SDK, not the join watchdog.
    }
    switch(status) {
      case MEETING_STATUS_DISCONNECTING: leave_requested_=true; watchdog_.stop(); change(MeetingState::Leaving,detail); break;
      case MEETING_STATUS_CONNECTING: change(MeetingState::Connecting,detail); break;
      case MEETING_STATUS_WAITINGFORHOST: change(MeetingState::WaitingForHost,detail); break;
      case MEETING_STATUS_IN_WAITING_ROOM: change(MeetingState::InWaitingRoom,detail); break;
      case MEETING_STATUS_RECONNECTING: watchdog_.stop(); change(MeetingState::Reconnecting,detail); break;
      case MEETING_STATUS_INMEETING: { const bool recovering=state_==MeetingState::Reconnecting; change(MeetingState::InMeeting,detail); if (!recovering) attach_controllers(); break; }
      case MEETING_STATUS_FAILED: clear_streams(); fail(detail+" MeetingFailCode="+std::to_string(result)); break;
      case MEETING_STATUS_ENDED: case MEETING_STATUS_IDLE:
        meeting_over(); change(status==MEETING_STATUS_IDLE && !leave_requested_?MeetingState::Idle:MeetingState::Ended,detail); break;
      default: change(info.state,detail); break;
    }
  }); }
  void onAICompanionActiveChangeNotice(bool active) override { post([this,active] { ai_note("onAICompanionActiveChangeNotice",std::string("active=")+(active?"true":"false"),active); }); }
  void onAICompanionFeatureSwitchRequestResponse(bool timeout,bool agree,bool turn_on) override { post([this,timeout,agree,turn_on] {
    ai_note("onAICompanionFeatureSwitchRequestResponse",std::string("timeout=")+(timeout?"true":"false")+
      " agree="+(agree?"true":"false")+" turn_on="+(turn_on?"true":"false")+
      (timeout?"; timed out":!agree?"; declined":turn_on?"; accepted, awaiting activation":"; host did not enable"),false);
  }); }
  void onSmartSummaryStateNotSupported() override { on_worker([this] { smart_enter(SmartState::NotSupported,"onSmartSummaryStateNotSupported"); }); }
  void onSmartSummaryStateSupportedButDisabled(IMeetingEnableSmartSummaryHandler* handler) override { on_worker([this,handler] {
    smart_enter(SmartState::SupportedButDisabled,"onSmartSummaryStateSupportedButDisabled",handler);
  }); }
  void onSmartSummaryStateEnabledButNotStarted(IMeetingStartSmartSummaryHandler* handler) override { on_worker([this,handler] {
    smart_enter(SmartState::EnabledButNotStarted,"onSmartSummaryStateEnabledButNotStarted",nullptr,handler);
  }); }
  void onSmartSummaryStateStarted(IMeetingStopSmartSummaryHandler* handler) override { on_worker([this,handler] {
    smart_enter(SmartState::Started,"onSmartSummaryStateStarted",nullptr,nullptr,handler);
  }); }
  void onFailedToStartSmartSummary(bool timeout) override { on_worker([this,timeout] {
    smart_enter_state(SmartState::FailedToStart);
    ai_note("onFailedToStartSmartSummary",std::string("bTimeout=")+(timeout?"true; timed out (host did not respond?)":"false; failed to start"));
  }); }
  void onSmartSummaryEnableRequestReceived(IMeetingApproveEnableSmartSummaryHandler* handler) override { on_worker([this,handler] {
    const std::string event="onSmartSummaryEnableRequestReceived";
    if (!handler) { ai_note(event,"handler null"); return; }
    const auto sender="senderUserID="+std::to_string(handler->GetSenderUserID());
    if (!detail::smart_summary_auto_approve(ai_requested_,self_host())) {
      ai_note(event,sender+"; not approved: "+(self_host()?"enable_ai_companion not requested":"not host")); return;
    }
    ai_call(event,"ContinueApprove",handler->ContinueApprove(),sender+"; auto-approved (host, enable_ai_companion requested)");
  }); }
  void onSmartSummaryStartRequestReceived(IMeetingApproveStartSmartSummaryHandler* handler) override { on_worker([this,handler] {
    const std::string event="onSmartSummaryStartRequestReceived";
    if (!handler) { ai_note(event,"handler null"); return; }
    const auto sender="senderUserID="+std::to_string(handler->GetSenderUserID())+" name="+text(handler->GetRequestUserName());
    if (!detail::smart_summary_auto_approve(ai_requested_,self_host())) {
      ai_note(event,sender+"; not approved: "+(self_host()?"enable_ai_companion not requested":"not host")); return;
    }
    ai_call(event,"Approve",handler->Approve(),sender+"; auto-approved (host, enable_ai_companion requested)");
  }); }
  // Zoom's confirmation notice after EnableSmartSummary; confirmed only on request.
  void onSmartSummaryEnableActionCallback(IMeetingEnableSmartSummaryActionHandler* handler) override { on_worker([this,handler] {
    const std::string event="onSmartSummaryEnableActionCallback";
    if (!handler) { ai_note(event,"handler null"); return; }
    const auto tip="tip title=\""+text(handler->GetTipTitle())+"\" text=\""+text(handler->GetTipString())+"\"";
    if (!ai_requested_ || state_!=MeetingState::InMeeting || leave_requested_) { ai_note(event,tip+"; not confirmed: enable_ai_companion not requested"); return; }
    ai_call(event,"Confirm",handler->Confirm(),tip+"; confirmed (enable_ai_companion requested)");
  }); }
  void onWaitingRoomUserJoin(unsigned int id) override { post([this,id] {
    diagnostic("onWaitingRoomUserJoin userID="+std::to_string(id)+" name="+waiting_name(id));
    refresh_waiting();
    if (!auto_admit_ || state_!=MeetingState::InMeeting || leave_requested_) return;
    if (host_role() && waiting_) admit_queue_.add(id); else diagnostic("auto-admit waiting room: not host/co-host yet");
  }); }
  void onWaitingRoomUserLeft(unsigned int id) override { post([this,id] { diagnostic("onWaitingRoomUserLeft userID="+std::to_string(id)); refresh_waiting(); }); }
  void onWaitingRoomUserNameChanged(unsigned int,const zchar_t*) override { post([this] { refresh_waiting(); }); }
  void onUserJoin(IList<unsigned int>*,const zchar_t*) override { post([this] { refresh_participants(); }); }
  void onUserLeft(IList<unsigned int>*,const zchar_t*) override { post([this] { refresh_participants(); }); }
  void onHostChangeNotification(unsigned int id) override { post([this,id] {
    diagnostic("onHostChangeNotification userID="+std::to_string(id)+(id==self_id()?" (self)":""));
    refresh_participants(); refresh_permission(); refresh_waiting(); admit_waiting();
  }); }
  void onCoHostChangeNotification(unsigned int id,bool cohost) override { post([this,id,cohost] {
    diagnostic("onCoHostChangeNotification userID="+std::to_string(id)+" isCoHost="+(cohost?"true":"false")+(id==self_id()?" (self)":""));
    refresh_participants(); refresh_permission(); refresh_waiting(); admit_waiting();
  }); }
  void onLowOrRaiseHandStatusChanged(bool,unsigned int) override { post([this] { refresh_participants(); }); }
  void onAllHandsLowered() override { post([this] { refresh_participants(); }); }
  void onUserNamesChanged(IList<unsigned int>*) override { post([this] { refresh_participants(); }); }
  void onUserAudioStatusChange(IList<IUserAudioStatus*>* list,const zchar_t*) override {
    struct Status { UserId id; AudioStatus status; AudioType type; };
    std::vector<Status> copied;
    if (list) for (int i=0;i<list->GetCount();++i)
      if (auto* entry=list->GetItem(i)) copied.push_back({entry->GetUserId(),entry->GetStatus(),entry->GetAudioType()});
    post([this,copied=std::move(copied)] {
      for (const auto& entry:copied) if (entry.id==self_id()) {
        const auto join=entry.type==AUDIOTYPE_VOIP?AudioJoin::Voip:entry.type==AUDIOTYPE_PHONE?AudioJoin::Phone:
          entry.type==AUDIOTYPE_NONE?AudioJoin::None:AudioJoin::Unknown;
        const bool unmuted=entry.status==Audio_UnMuted || entry.status==Audio_UnMuted_ByHost || entry.status==Audio_UnMutedAll_ByHost;
        diagnostic(std::string("[audio-tx] self join=")+audio_join_name(join)+" muted="+
          (entry.status==Audio_None?"unknown":unmuted?"0":"1")+" source=onUserAudioStatusChange status="+std::to_string(entry.status));
      }
      refresh_audio_connection(); tx_tick(true); refresh_participants();
    });
  }
  void onUserVideoStatusChange(unsigned int id,VideoStatus status) override { post([this,id,status] {
    diagnostic("onUserVideoStatusChange userID="+std::to_string(id)+" VideoStatus="+std::to_string(status));
    if (id==self_id()) { self_video_on_=status==Video_ON; if (!self_video_on_) self_observed_height_=0; }
    refresh_participants();
    if (id==self_id() && status==Video_ON && state_==MeetingState::InMeeting) {
      const Key key{id,StreamKind::Video};
      auto it=renderers_.find(key);
      // UI/headless callers own demand; a status event must not create hidden preview work.
      if (it!=renderers_.end() && !it->second->subscribed) try_subscribe(*it->second);
    }
  }); }
  void onUserActiveAudioChange(IList<unsigned int>* ids) override {
    std::vector<UserId> active;
    if (ids) for (int i=0;i<ids->GetCount();++i) active.push_back(ids->GetItem(i));
    post([this,active=std::move(active)] {
      if (std::find(active.begin(),active.end(),self_id())!=active.end() && !tx_active_self_) {
        tx_active_self_=true; diagnostic("[audio-tx] onUserActiveAudioChange includes self (first)");
      }
      raw_audio_meter_.levels.active(active);
      emit([&](auto& e) { e.on_active_speaker(active.empty()?0:active.front()); }); refresh_participants();
    });
  }
  void onActiveSpeakerVideoUserChanged(unsigned int id) override { post([this,id] { emit([&](auto& e) { e.on_active_speaker(id); }); }); }
  void onSharingStatus(ZoomSDKSharingSourceInfo info) override { post([this,status=info.status,user=info.userid] {
    diagnostic("onSharingStatus status="+std::to_string(static_cast<int>(status))+" userID="+std::to_string(user)+
      (status==Sharing_Self_Send_Begin?" Sharing_Self_Send_Begin":status==Sharing_Self_Send_End?" Sharing_Self_Send_End":""));
    if (status==Sharing_Self_Send_Begin && engine_sound_.active() && !engine_sound_begin_) {
      engine_sound_.sending(share_,[this](std::string d) { diagnostic(d); });
      engine_sound_begin_=Clock::now(); engine_graph_index_=0;
    }
    if (status==Sharing_Self_Send_Begin || status==Sharing_Self_Send_Pure_Audio_Begin) { self_sharing_=true; share_lifecycle_.sending(); }
    if (status==Sharing_Self_Send_End || status==Sharing_Self_Send_Pure_Audio_End) {
      self_sharing_=false;
      const bool local_stop=share_state()==ShareState::Idle;
      stop_screen(local_stop ? "Sharing stopped" : "Sharing stopped by host or meeting");
      if (pending_share_picture_ && state_==MeetingState::InMeeting && !leave_requested_) {
        const bool picture=*pending_share_picture_; pending_share_picture_.reset();
        if (picture) start_share_screen(); else start_share_audio();
      }
    }
    refresh_participants();
  }); }
  void onFailedToStartShare() override { post([this] { stop_screen("Could not start screen share"); error("SDK failed to start share (onFailedToStartShare)"); refresh_participants(); }); }
  void onShareContentNotification(ZoomSDKSharingSourceInfo) override { post([this] { refresh_participants(); }); }
  void onChatMsgNotification(IChatMsgInfo* msg,const zchar_t*) override {
    if (!msg) return;
    ChatMessage copy{msg->GetSenderUserId(),text(msg->GetSenderDisplayName()),text(msg->GetContent()),static_cast<int64_t>(msg->GetTimeStamp())*1000,msg->IsChatToAll()};
    post([this,copy] { emit([&](auto& e) { e.on_chat(copy); }); });
  }
  void onRecordingStatus(RecordingStatus status) override { post([this,status] { diagnostic("onRecordingStatus status="+std::to_string(static_cast<int>(status))); }); }
  void onCloudRecordingStatus(RecordingStatus status) override { post([this,status] { diagnostic("onCloudRecordingStatus status="+std::to_string(static_cast<int>(status))); }); }
  void onLocalRecordingPrivilegeRequested(IRequestLocalRecordingPrivilegeHandler*) override { post([this] { diagnostic("onLocalRecordingPrivilegeRequested handler received (no automatic approval)"); }); }
  void onRecordPrivilegeChanged(bool allowed) override { post([this,allowed] {
    diagnostic(std::string("onRecordPrivilegeChanged bCanRec=")+(allowed?"true":"false"));
    permission_=allowed;
    if (!allowed) { raw_audio_meter_.stop(); raw_audio_reason_="recording privilege revoked"; }
    if (!allowed && raw_started_ && recording_) { recording_->StopRawRecording(); raw_started_=false; }
    video_permission_=allowed?VideoPermissionState::Granted:VideoPermissionState::NeedsHostPermission;
    if (!allowed) requested_permission_=false;
    permission_reason({});
    permission_status(); if (allowed) start_raw();  // any role: a grant is the only signal a host/co-host may get
  }); }
  void onLocalRecordingPrivilegeRequestStatus(RequestLocalRecordingStatus status) override { post([this,status] {
    diagnostic("onLocalRecordingPrivilegeRequestStatus status="+std::to_string(static_cast<int>(status))+
      (status==RequestLocalRecording_Granted?" RequestLocalRecording_Granted":status==RequestLocalRecording_Denied?" RequestLocalRecording_Denied":" RequestLocalRecording_Timeout"));
    if (status==RequestLocalRecording_Granted) start_raw();
    else { requested_permission_=false; permission_=false; video_permission_=VideoPermissionState::Denied; permission_reason({}); permission_status(); error(status==RequestLocalRecording_Denied?"Host denied local recording privilege":"Local recording privilege request timed out"); }
  }); }
};
}
std::unique_ptr<Client> make_zoom_client(const SdkCredentials& c) { return make_zoom_client(c,{}); }
std::unique_ptr<Client> make_zoom_client(const SdkCredentials& c,const ZoomClientOptions& options) {
  if (!options.sdk_data_dir.empty()) validate_sdk_data_dir(options.sdk_data_dir);
  if (sdk_in_use.exchange(true)) throw std::runtime_error("Only one Zoom SDK client may exist in a process");
  try { return std::make_unique<ZoomClient>(c,options); } catch (...) { sdk_in_use=false; throw; }
}
}
