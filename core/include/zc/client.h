#include "zc/audio_tx.h"
#include "zc/audio_source.h"
// Shared contract between core/ (SDK) and ui/ (front end).
// The UI only talks to zc::Client and zc::ClientEvents. core/ provides a
// FakeClient (synthetic participants and frames, no SDK) and, when the
// Zoom SDK is present, a ZoomClient. UI code must not include SDK headers.
#pragma once
#include "zc/frame.h"
#include "zc/media_settings.h"
#include "zc/video_source.h"
#include "zc/share_audio.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace zc {

enum class MeetingState : uint8_t {
  Idle, Connecting, WaitingForHost, InWaitingRoom, InMeeting, Reconnecting,
  Ended, Failed, Leaving
};

// Leave is a one-shot transition; terminal/idle/repeated requests are no-ops.
constexpr bool can_leave(MeetingState state) {
  return state != MeetingState::Idle && state != MeetingState::Ended &&
         state != MeetingState::Failed && state != MeetingState::Leaving;
}

enum class MeetingAction : uint8_t { Wait, Retry, Back };

enum class ShareState : uint8_t { Idle, PickerOpen, Capturing, Sending };

enum class VideoPermissionState : uint8_t { Granted, NeedsHostPermission, Requested, Denied, Unavailable };

struct Participant {
  UserId id = 0;
  std::string name;
  bool is_self = false;
  bool is_host = false;
  bool is_cohost = false;
  bool audio_muted = true;
  bool video_on = false;
  bool sharing = false;
  bool hand_raised = false;
  bool talking = false;
};

struct WaitingRoomUser { UserId id = 0; std::string name; };

struct ChatMessage {
  UserId sender = 0;
  std::string sender_name;
  std::string text;
  int64_t timestamp_ms = 0;
  bool to_everyone = true;
};

struct JoinParams {
  std::string meeting_number;   // digits only
  std::string passcode;         // may be empty
  std::string display_name;
  std::string zak;              // optional: join/start as the authed user
  bool start_muted = true;
  bool start_video_off = true;
  bool meeting_owned = false;  // verified via OAuth; requires ZAK
  // Optional local-recording join token (Meetings API
  // GET /meetings/{id}/jointoken/local_recording, valid 120 s). Zoom's
  // sanctioned way to receive raw video in a meeting this user does not host
  // without a live host prompt; the host's account must allow local recording.
  std::string app_privilege_token = {};
};

struct CameraDevice { std::string id; std::string name; bool is_selected = false; bool operator==(const CameraDevice&) const = default; };

// Delivered on the SDK/callback thread. UI marshals to its own thread.
struct ClientEvents {
  virtual ~ClientEvents() = default;
  virtual void on_state(MeetingState s, const std::string& detail) = 0;
  // Once-per-launch timing milestones; implementations report actual SDK boundaries.
  virtual void on_phase(const std::string& phase) { (void)phase; }
  virtual void on_sdk_status(int status, int result) { (void)status; (void)result; }
  virtual void on_meeting_notice(const std::string& message) { (void)message; }
  virtual void on_sign_in_required() {}
  virtual void on_meeting_action(MeetingAction action) { (void)action; }
  virtual void on_participants(const std::vector<Participant>& all) = 0;
  // Complete waiting-room snapshot; empty on leave or loss of host/co-host role.
  virtual void on_waiting_room(const std::vector<WaitingRoomUser>& users) { (void)users; }
  // Local meeting audio transport is ready (VoIP or phone), not just InMeeting.
  virtual void on_audio_tx(const AudioTxSample&) {}
  // Linux SDK 7.1.5 exposes no capture-test helper. Never substitute local audio.
  virtual void on_sdk_mic_test(int level, bool available) { (void)level; (void)available; }
  virtual void on_audio_connected(bool connected) { (void)connected; }
  // Read-back suppression enum (0 is SDK initialization/unknown, not Off).
  // off_result: -1 no Off request, 0 original-input accepted, >0 SDK error.
  virtual void on_noise_suppression(int requested, int actual, int off_result) {
    (void)requested; (void)actual; (void)off_result;
  }
  virtual void on_audio_devices() {} // Complete lists available through mics()/speakers().
  // Local speaker test (a PipeWire chime on the chosen sink, not Zoom's routing).
  // playing=false with a non-empty error reports a failure to start or play.
  virtual void on_speaker_test(bool playing, const std::string& error) { (void)playing; (void)error; }
  virtual void on_cameras(const std::vector<CameraDevice>& cameras) { (void)cameras; }
  // 10 Hz perceptual dBFS levels [0,1]. Self ID 0 before joining; independent of SDK mute.
  // Remote fallback is 0.6 for active audio when raw recording is unavailable.
  // RMS bar and 300 ms held peak, both mapped from dBFS by the same scale.
  virtual void on_audio_levels(UserId id, float rms, float peak) { (void)peak; on_audio_level(id,rms); }
  // Local, mute-independent microphone, including the held peak before mapping.
  // The dBFS value is needed to distinguish clipping above the meter's -6 dB ceiling.
  virtual void on_microphone_levels(UserId id, float rms, float peak, float held_peak_dbfs) {
    (void)held_peak_dbfs; on_audio_levels(id, rms, peak);
  }
  // Unclipped per-user SDK PCM measurements at 10 Hz, including self when
  // supplied by Zoom. Never called for activity fallback. Fake values are synthetic.
  virtual void on_raw_audio_level(UserId id, float rms_dbfs, float peak_dbfs) {
    (void)id; (void)rms_dbfs; (void)peak_dbfs;
  }
  virtual void on_audio_level(UserId id, float level) { (void)id; (void)level; }
  virtual void on_active_speaker(UserId id) = 0;
  virtual void on_chat(const ChatMessage& m) = 0;
  virtual void on_ai_companion(bool on, const std::string& detail) = 0;
  virtual void on_error(const std::string& what) = 0;
  // Local outgoing operation state, separate from SDK Participant.sharing.
  virtual void on_share_state(ShareState state, const std::string& note) { (void)state; (void)note; }
  virtual void on_audio_apps(const std::vector<AudioApp>& apps) { (void)apps; }
  virtual void on_share_audio_state(const ShareAudioState& state) { (void)state; }
  // The SDK keeps refusing a remote video subscription even after lowering
  // that stream's class: remote video demand as a whole must shrink.
  virtual void on_video_capacity_limited(UserId id) { (void)id; }
  // Diagnostic method/callback names and numeric results; never secrets.
  virtual void on_diagnostic(const std::string& detail) { (void)detail; }
  // Unknown until first notification. SDK permission and recording activation differ.
  virtual void on_raw_recording_permission(bool granted, bool recording_started) {
    (void)granted; (void)recording_started;
  }
};

// SDK device ids are PipeWire/PulseAudio node names (verified 2026-10-13 against
// pactl). is_selected is the SDK's current device (IsSelectedDevice);
// is_system_default marks the PipeWire default (default.audio.source/sink) and
// is false when that default cannot be read or matched to an id.
struct AudioDevice {
  std::string id; std::string name; bool is_selected = false; bool is_system_default = false;
  bool operator==(const AudioDevice&) const = default;
};

class Client {
 public:
  virtual ~Client() = default;

  // Observers must outlive registration. nullptr drains callbacks before return.
  // Callbacks may issue commands, but must not destroy the client or throw.
  virtual void set_events(ClientEvents* ev) = 0;
  virtual void set_frame_sink(FrameSink* sink) = 0;

  virtual void join(const JoinParams& p) = 0;
  // Caller must verify ownership via OAuth before starting.
  virtual void start_meeting(const std::string& meeting_number, const std::string& zak) = 0;
  // Full Start parameters preserve display name and initial media preferences.
  virtual void start_meeting(const JoinParams& p) { start_meeting(p.meeting_number, p.zak); }
  virtual void leave() = 0;
  // Host only: end the meeting for everyone. Otherwise on_error and no change;
  // the caller should then leave().
  virtual void end_meeting_for_all() = 0;
  virtual MeetingState state() const = 0;

  virtual void request_video_permission() = 0;
  virtual VideoPermissionState video_permission_state() const = 0;
  // Why remote video is Unavailable when the cause is known (e.g. the meeting
  // owner's account blocks local recording for host/co-host); empty otherwise.
  virtual std::string video_permission_reason() const { return {}; }

  virtual void set_mic_muted(bool muted) = 0;
  virtual void set_video_on(bool on) = 0;
  // Ask the SDK to deliver frames for this user at roughly this size.
  virtual void subscribe_video(UserId id, uint32_t width, uint32_t height) = 0;
  // Visible self stage hint; default adapters need not change send policy.
  virtual void set_media_settings(const MediaSettings& settings) { (void)settings; }
  virtual void set_self_video_large(bool large) { (void)large; }
  virtual void unsubscribe_video(UserId id) = 0;
  // Remote share subscriptions only; self (0 or the self participant id) is a no-op.
  // Outgoing capture automatically delivers Share frames under the self participant
  // id, after scaling, without an SDK round trip. Stop drains capture callbacks
  // and emits on_stream_end before publishing ShareState::Idle.
  virtual void subscribe_share(UserId id) = 0;
  virtual void unsubscribe_share(UserId id) = 0;

  // Send `source` as this participant's camera instead of a device; nullptr
  // stops it and turns video off. May be set before join; it activates at
  // InMeeting and turns video on. Progress is reported via on_diagnostic.
  virtual void set_virtual_mic(std::shared_ptr<AudioSource> source) { (void)source; }
  virtual void set_virtual_camera(std::shared_ptr<VideoSource> source) = 0;

  virtual ShareState share_state() const { return ShareState::Idle; }
  virtual void start_share_screen() = 0;   // picker handled by portal
  // Share `source` through the raw share source without the portal (tests and
  // live SDK verification). stop_share() stops it. InMeeting only.
  virtual void start_share_source(std::shared_ptr<VideoSource> source) = 0;
  virtual void stop_share() = 0;
  // Watch registry and app meters while the sheet is open. Sound selection is
  // retained across starts and can change without restarting a live share.
  virtual void scan_audio_apps() {} // registry discovery without metering unselected apps
  virtual void watch_audio_apps(bool on) { (void)on; }
  virtual std::vector<AudioApp> list_audio_apps() const { return {}; }
  virtual void set_share_sound(const std::vector<std::string>& keys) { (void)keys; }
  virtual void set_share_audio_level(float db) { (void)db; }
  virtual void start_share_audio() {}
  virtual bool share_sound_through_mic() const { return true; }
  virtual bool engine_computer_sound() const { return false; } // opt-in engine capture probe
  virtual void start_share_computer_audio() {} // diagnostic probe only
  // The SDK backend waits for stop status before starting a new share kind.
  virtual void set_share_picture(bool picture) { stop_share(); if (picture) start_share_screen(); else start_share_audio(); }
  // Explicit diagnostic signal for the spike; never plays to a local device.
  virtual void set_share_audio_test_tone(bool on) { (void)on; }

  virtual void send_chat(const std::string& text, UserId to = 0) = 0;
  virtual void raise_hand(bool up) = 0;

  // Turn on Zoom AI Companion (summary/transcript). Host/co-host only;
  // otherwise asks the host. Result arrives via on_ai_companion.
  virtual void enable_ai_companion() = 0;
  // Stop the running meeting summary. Host/co-host only (otherwise reports
  // "only the host can stop the summary" without an SDK call); never deletes
  // meeting assets. Result arrives via on_ai_companion.
  virtual void disable_ai_companion() = 0;

  // Host/co-host: while on, admit everyone in the waiting room now and on
  // arrival. May be set before join; applies once this user is host/co-host.
  // Outcomes are reported via on_diagnostic.
  virtual void set_auto_admit(bool on) = 0;
  virtual void admit(UserId id) = 0;
  virtual void admit_all() = 0;

  // Prepare device settings without joining; Connecting -> Idle on success.
  virtual void initialize_audio() = 0;
  virtual void reconnect_audio() {}
  virtual void set_sdk_mic_test(bool enabled) { (void)enabled; }
  virtual std::vector<CameraDevice> cameras() const = 0;
  // May be queued before initialization; failures arrive through on_error.
  virtual void select_camera(const std::string& id) = 0;
  virtual std::vector<AudioDevice> mics() const = 0;
  virtual std::vector<AudioDevice> speakers() const = 0;
  // The id becomes the preferred device. Before SDK audio settings exist, or
  // while the device is absent, the choice is queued (no error) and applied
  // when it appears; a fallback is used meanwhile.
  virtual void select_mic(const std::string& id) = 0;
  virtual void select_speaker(const std::string& id) = 0;
  // Linux SDK 7.1.5 has no speaker test helper. Plays a short chime on the
  // speaker id through PipeWire; progress via on_speaker_test.
  virtual void test_speaker(const std::string& id) { (void)id; }
  virtual void stop_speaker_test() {}
};

// Synthetic client for UI development and tests. Lives in core/.
struct FakeClientOptions { std::string scenario; int step_ms = 2000; unsigned waiting_guests = 1; int admit_interval_ms = 1000; };
std::unique_ptr<Client> make_fake_client();
std::unique_ptr<Client> make_fake_client(const FakeClientOptions& options);

// Real SDK-backed client. Returns nullptr when built without the SDK.
struct SdkCredentials { std::string client_id; std::string client_secret; std::string oauth_client_id = {}; };
struct ZoomClientOptions {
  // SDK data under ~/.zoomsdk/<name>/ (InitParam sdkPathPostfix) instead of
  // ~/.zoomsdk/, so two SDK processes do not share one data directory.
  // [a-z0-9_-], 1..32 characters; empty keeps the default.
  std::string sdk_data_dir;
  // Fail a connect attempt (initialize_audio, join, start_meeting) whose current
  // phase makes no SDK progress for this long; the Failed detail names the phase
  // and the last SDK call and SDKError. 0 disables.
  int connect_timeout_seconds = 30;
};
std::unique_ptr<Client> make_zoom_client(const SdkCredentials& c);
std::unique_ptr<Client> make_zoom_client(const SdkCredentials& c, const ZoomClientOptions& options);
// Throws std::invalid_argument unless `name` is a valid sdk_data_dir.
void validate_sdk_data_dir(const std::string& name);

}  // namespace zc
