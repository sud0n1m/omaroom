#include "zc/auth.h"
#include "logformat.h"
#include <syncstream>

#include "mic_meter.h"
#include "pipewire_graph_probe.h"
#include "audio_level.h"
#include "zc/oauth.h"
#include "zc/join_plan.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }
const char* name(zc::MeetingState s) {
  switch (s) {
    case zc::MeetingState::Idle: return "Idle"; case zc::MeetingState::Connecting: return "Connecting";
    case zc::MeetingState::WaitingForHost: return "WaitingForHost"; case zc::MeetingState::InWaitingRoom: return "InWaitingRoom";
    case zc::MeetingState::InMeeting: return "InMeeting"; case zc::MeetingState::Reconnecting: return "Reconnecting";
    case zc::MeetingState::Leaving: return "Leaving";
    case zc::MeetingState::Ended: return "Ended"; case zc::MeetingState::Failed: return "Failed";
  }
  return "Unknown";
}
// Counts frames the client actually pulls for sending.
struct CountingSource final : zc::VideoSource {
  std::shared_ptr<zc::VideoSource> inner; std::atomic<uint64_t> rendered{0};
  explicit CountingSource(std::shared_ptr<zc::VideoSource> source) : inner(std::move(source)) {}
  uint32_t width() const override { return inner->width(); }
  uint32_t height() const override { return inner->height(); }
  unsigned fps() const override { return inner->fps(); }
  void render(uint64_t index, uint8_t* i420) override { inner->render(index,i420); ++rendered; }
};
struct Spike final : zc::ClientEvents, zc::FrameSink {
  zc::Client* client = nullptr;
  std::mutex mutex;
  std::condition_variable changed;
  std::optional<Clock::time_point> joined, computer_audio_started;
  Clock::time_point started = Clock::now();
  zc::MeetingState state = zc::MeetingState::Idle;
  using Key = std::pair<zc::UserId, zc::StreamKind>;
  std::map<Key, size_t> frames;
  std::set<Key> subscribed;
  std::optional<zc::UserId> remote_video;
  bool permission_known = false, permission = false, recording = false, without_permission = false;
  bool audio_ready = false, audio_levels = false;
  bool tone_enabled=false, tone_audio_connected=false, tone_initialized=false;
  bool tone_unmute_requested=false, tone_stopping=false, tone_started=false, tone_streaming=false;
  // Called under mutex. Both SDK callbacks may arrive in either order.
  void maybe_unmute_tone() {
    if (!tone_enabled || tone_stopping || tone_unmute_requested || !tone_audio_connected ||
        !tone_initialized || state!=zc::MeetingState::InMeeting) return;
    tone_unmute_requested=true;
    log("virtual mic: audio connected and source initialized; requesting UnMuteAudio for self; waiting for onMicStartSend");
    client->set_mic_muted(false);
  }
  void on_audio_connected(bool connected) override {
    std::lock_guard lock(mutex);
    tone_audio_connected=connected;
    if (!connected) tone_unmute_requested=false;
    maybe_unmute_tone();
  }
  void stop_tone() {
    std::lock_guard lock(mutex);
    if (!tone_enabled || tone_stopping) return;
    tone_stopping=true;
    if (state==zc::MeetingState::InMeeting) {
      log("virtual mic: requesting MuteAudio for self before exit");
      client->set_mic_muted(true); // FIFO: mute before detaching and leaving.
    } else log("virtual mic: meeting audio no longer active; stopping source (initial join mute retained)");
    client->set_virtual_mic(nullptr);
  }
  size_t audio_readings = 0;
  void on_raw_audio_level(zc::UserId id,float rms,float peak) override {
    std::lock_guard lock(mutex);
    if (!audio_levels || (role!="host" && role!="cohost")) return;
    ++audio_readings;
    std::ostringstream out;
    out << "[audio-levels] user=" << id << " rms_dbfs=" << rms << " peak_dbfs=" << peak
        << " source=" << (fake?"synthetic":"per-user-pcm");
    log(out.str());
  }
  size_t selections = 0;
  bool ai = false, write_failed = false, failed_ever = false;
  std::string role;  // self: host, cohost or participant; empty until seen
  bool loopback_self = false;  // Subscribe our own physical or synthetic camera.
  bool physical_camera = false;
  std::map<zc::UserId, size_t> pattern_frames;  // received video carrying the test-pattern counter
  std::map<zc::UserId, size_t> pattern_share_frames;
  std::filesystem::path fake_peer_dir;  // tools-only two-process fake mailbox
  bool fake_peer_host = false;
  bool peer_ended = false;
  bool fake = false;  // self share can only be subscribed (looped back) in the fake
  size_t waiting_seen = 0, admitted = 0;
  size_t role_changes = 0;
  size_t chats = 0, errors = 0;
  std::vector<std::string> ai_states;  // smart summary state sequence, deduplicated
  // --subscribe-user: video target by id (digits) or exact display name.
  std::string target;
  std::optional<zc::UserId> target_id, seen_target_id; std::string target_name;
  struct Counter { size_t decoded = 0, undecoded = 0, gaps = 0, backwards = 0; int first = -1, last = -1; Clock::time_point printed{}; };
  Counter progress;
  size_t video_without_permission = 0, video_with_permission = 0, video_unknown_permission = 0, video_recording_active = 0;
  std::filesystem::path output = "build/spike";
  void log(const std::string& message) {
    auto now = std::chrono::system_clock::now(); auto t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{}; localtime_r(&t,&tm);
    std::osyncstream(std::cout) << std::put_time(&tm,"%F %T") << "." << std::setw(3) << std::setfill('0')
      << (std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count()%1000)
      << " " << (message.starts_with("[") ? "" : "[spike] ") << zc_log::redact(message) << std::endl;
  }
  void on_state(zc::MeetingState s, const std::string& detail) override {
    std::lock_guard lock(mutex); state = s; failed_ever |= s==zc::MeetingState::Failed; log(std::string("state ")+name(s)+": "+detail);
    if (s==zc::MeetingState::InMeeting && !joined) {
      joined = Clock::now();
      if (physical_camera) client->set_video_on(true);
    }
    maybe_unmute_tone();
    audio_ready |= s==zc::MeetingState::Idle && detail=="SDK audio settings ready";
    changed.notify_all();
  }
  bool is_target(const zc::Participant& p) const {
    if (target.find_first_not_of("0123456789")==std::string::npos) return std::to_string(p.id)==target;
    return p.name==target;
  }
  std::string since_join() const {
    return joined?"+"+std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-*joined).count())+" ms":"before InMeeting";
  }
  std::string counter_text() const {
    return "counter user="+(seen_target_id?std::to_string(*seen_target_id):std::string("?"))+" name="+target_name+" decoded="+std::to_string(progress.decoded)+
      " undecoded="+std::to_string(progress.undecoded)+" first="+std::to_string(progress.first)+" last="+std::to_string(progress.last)+
      " advanced="+std::to_string(progress.first<0?0:(progress.last-progress.first+65536)%65536)+" gaps="+std::to_string(progress.gaps)+
      " backwards="+std::to_string(progress.backwards);
  }
  void on_participants(const std::vector<zc::Participant>& people) override {
    std::lock_guard lock(mutex); std::ostringstream text; text << "participants " << people.size();
    std::set<Key> wanted;
    if (!target.empty() && !fake_peer_host) {
      const auto it=std::find_if(people.begin(),people.end(),[&](const auto& p){return is_target(p);});
      const std::optional<zc::UserId> now_id=it==people.end()?std::nullopt:std::optional<zc::UserId>(it->id);
      if (now_id!=target_id) {
        log(now_id?"subscribe-user: "+target+" is user "+std::to_string(*now_id)+" ("+it->name+")"+(it->video_on?"":", video off"):"subscribe-user: "+target+" not in participants");
        target_id=now_id; if (now_id) { target_name=it->name; seen_target_id=now_id; }
      }
      if (it!=people.end() && it->video_on) wanted.emplace(it->id,zc::StreamKind::Video);
    }
    if (target.empty() && remote_video && std::none_of(people.begin(),people.end(),[&](const auto& p){return p.id==*remote_video && p.video_on;})) remote_video.reset();
    for (const auto& p : people) {
      text << " | " << p.id << ':' << p.name << (p.is_self?" self":"") << (p.is_host?" host":"") << (p.is_cohost?" cohost":"") << (p.audio_muted?" muted":" unmuted") << (p.video_on?" video":"") << (p.sharing?" share":"");
      if (target.empty() && !remote_video && !p.is_self && p.video_on) remote_video = p.id;
      if (loopback_self && p.is_self && p.video_on) wanted.emplace(p.id,zc::StreamKind::Video);
      if (p.sharing && (!p.is_self || fake)) wanted.emplace(p.id,zc::StreamKind::Share);
      if (p.is_self) {
        const std::string now_role = p.is_host?"host":p.is_cohost?"cohost":"participant";
        if (now_role!=role) {
          std::string since = joined?" at +"+std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-*joined).count())+" ms after InMeeting":"";
          log("role change: "+(role.empty()?std::string("(none)"):role)+" -> "+now_role+since);
          if (!role.empty()) ++role_changes;
          role = now_role;
        }
      }
    }
    if (remote_video) wanted.emplace(*remote_video,zc::StreamKind::Video);
    if (audio_levels && target.empty()) wanted.clear();
    for (const auto& k : subscribed) if (!wanted.contains(k)) {
      if (k.second==zc::StreamKind::Video) client->unsubscribe_video(k.first); else client->unsubscribe_share(k.first);
    }
    for (const auto& k : wanted) if (!subscribed.contains(k)) {
      if (k.second==zc::StreamKind::Video) client->subscribe_video(k.first,640,360); else client->subscribe_share(k.first);
    }
    subscribed = std::move(wanted); log(text.str());
  }
  void on_active_speaker(zc::UserId id) override { std::lock_guard lock(mutex); log("speaker "+std::to_string(id)); }
  void on_chat(const zc::ChatMessage& m) override { std::lock_guard lock(mutex); ++chats; log("chat "+m.sender_name+": "+m.text); }
  void on_ai_companion(bool on, const std::string& detail) override {
    std::lock_guard lock(mutex); ai |= on;
    log(std::string("AI ")+(on?"on":"off")+" ("+since_join()+"): "+detail);
    const std::string key="state=";
    if (const auto at=detail.find(key); detail.starts_with("smart_summary ") && at!=std::string::npos) {
      const auto state=detail.substr(at+key.size(),detail.find(' ',at)-at-key.size());
      if (ai_states.empty() || ai_states.back()!=state) ai_states.push_back(state);
    }
  }
  void on_diagnostic(const std::string& detail) override { std::lock_guard lock(mutex);
    if (detail.starts_with("StartSharePureComputerAudio ")) computer_audio_started=Clock::now();
    // The fake peer transport delivers remote host-end by calling FakeClient's
    // leave. Preserve its diagnostic without claiming B voluntarily left Zoom.
    if (fake && peer_ended && detail=="Leave SDKError=0 (fake)")
      log("fake peer: remote-end delivery via " + detail);
    else log("SDK " + detail);
    if (detail.starts_with("virtual mic onMicInitialize")) { tone_initialized=true; maybe_unmute_tone(); }
    if (detail.starts_with("virtual mic onMicUninitialized")) { tone_initialized=false; tone_unmute_requested=false; }
    if (detail.starts_with("virtual mic onMicStartSend")) tone_started=true;
    if (detail.starts_with("virtual mic tone streaming") && tone_started) tone_streaming=true;
    if (detail.starts_with("onWaitingRoomUserJoin")) ++waiting_seen;
    if (detail.starts_with("AdmitToMeeting SDKError=0")) ++admitted;
    if (detail.starts_with("SelectMic SDKError=") || detail.starts_with("SelectSpeaker SDKError=")) { ++selections; changed.notify_all(); }
  }
  void on_error(const std::string& e) override { std::lock_guard lock(mutex); ++errors; log("error: "+e); }
  void on_raw_recording_permission(bool granted, bool active) override {
    std::lock_guard lock(mutex); permission_known = true; permission = granted; recording = active;
    log(std::string("recording permission=")+(granted?"yes":"no")+" raw recording="+(active?"active":"inactive"));
  }
  void on_frame(zc::UserId user, zc::StreamKind kind, const zc::Frame& f) override {
    std::lock_guard lock(mutex);
    // Publish actual frames pulled by FakeClient from B's virtual camera. Atomic
    // rename keeps the reader from observing partial I420 frames.
    if (!fake_peer_dir.empty() && !fake_peer_host && user==1 && kind==zc::StreamKind::Video) {
      const auto tmp=fake_peer_dir/"camera.tmp";
      std::ofstream wire(tmp,std::ios::binary);
      for (uint32_t y=0;y<f.height;++y) wire.write(reinterpret_cast<const char*>(f.y+y*f.y_stride),f.width);
      for (auto plane:{f.u,f.v}) for (uint32_t y=0;y<f.height/2;++y) wire.write(reinterpret_cast<const char*>(plane+y*f.uv_stride),f.width/2);
      wire.close();
      if (!wire) { write_failed=true; return; }
      std::error_code error; std::filesystem::rename(tmp,fake_peer_dir/"camera.i420",error);
      if (error) { write_failed=true; return; }
    }
    if (kind==zc::StreamKind::Video) {
      auto& count=!permission_known?video_unknown_permission:permission?video_with_permission:video_without_permission;
      if (++count==1) log(std::string("first video in permission phase: ")+(!permission_known?"unknown":permission?"granted":"not granted")+" recording="+(recording?"active":"inactive"));
      if (recording) ++video_recording_active;
      if (permission_known && !permission && !recording) without_permission = true;
      if (target_id && user==*target_id) {
        const int value=zc::decode_test_pattern(f);
        if (value<0) ++progress.undecoded;
        else {
          if (progress.last>=0 && value!=progress.last) {
            const int step=(value-progress.last+65536)%65536;
            if (step>32768) ++progress.backwards; else if (step>1) ++progress.gaps;
          }
          if (progress.first<0) progress.first=value;
          progress.last=value; ++progress.decoded;
        }
        const auto now=Clock::now();
        if (now-progress.printed>=std::chrono::seconds(1)) { progress.printed=now; log(counter_text()); }
      }
      if (const int counter=zc::decode_test_pattern(f); counter>=0 && ++pattern_frames[user]==1)
        log("test pattern video from user "+std::to_string(user)+" counter="+std::to_string(counter)+" "+std::to_string(f.width)+"x"+std::to_string(f.height));
    }
    if (kind==zc::StreamKind::Share) if (const int counter=zc::decode_test_pattern(f); counter>=0 && ++pattern_share_frames[user]==1)
      log("test pattern share from user "+std::to_string(user)+" counter="+std::to_string(counter)+" "+std::to_string(f.width)+"x"+std::to_string(f.height));
    if (++frames[{user,kind}] != 1) return;
    const std::string suffix = kind==zc::StreamKind::Share ? "share" : "video";
    auto path = output/(std::to_string(user)+"-"+suffix+".ppm");
    std::ofstream file(path,std::ios::binary);
    file << "P6\n" << f.width << ' ' << f.height << "\n255\n";
    std::vector<char> rgb(static_cast<size_t>(f.width)*f.height*3);
    for (uint32_t y=0; y<f.height; ++y) for (uint32_t x=0; x<f.width; ++x) {
      const int l = std::max(0,int(f.y[y*f.y_stride+x])-16), u = int(f.u[(y/2)*f.uv_stride+x/2])-128, v = int(f.v[(y/2)*f.uv_stride+x/2])-128;
      auto i = (static_cast<size_t>(y)*f.width+x)*3;
      rgb[i] = static_cast<char>(std::clamp((298*l+409*v+128)>>8,0,255));
      rgb[i+1] = static_cast<char>(std::clamp((298*l-100*u-208*v+128)>>8,0,255));
      rgb[i+2] = static_cast<char>(std::clamp((298*l+516*u+128)>>8,0,255));
    }
    file.write(rgb.data(),static_cast<std::streamsize>(rgb.size())); file.close();
    if (!file) { write_failed = true; ++errors; log("error writing frame "+path.string()); }
    else log("first frame "+path.string()+" "+std::to_string(f.width)+"x"+std::to_string(f.height));
  }
  void on_stream_end(zc::UserId user, zc::StreamKind kind) override { std::lock_guard lock(mutex); log("stream ended "+std::to_string(user)+(kind==zc::StreamKind::Share?" share":" video")); }
};
}
// Capture only PCM actually requested by FakeClient; the receiver meters it.
class PeerAudioSource final : public zc::AudioSource {
 public:
  PeerAudioSource(std::shared_ptr<zc::AudioSource> source,const std::filesystem::path& path)
    :source_(std::move(source)),wire_(path,std::ios::binary) {
    if (!wire_) throw std::runtime_error("Cannot open fake PCM mailbox");
  }
  void render(uint64_t sample,zc::AudioBlock& pcm) override {
    source_->render(sample,pcm);
    wire_.write(reinterpret_cast<const char*>(pcm.data()),sizeof(pcm)); wire_.flush();
  }
 private:
  std::shared_ptr<zc::AudioSource> source_;
  std::ofstream wire_;
};

int main(int argc, char** argv) {
  try {
    zc::JoinParams params; params.display_name = "Omaroom";
    int seconds = 60; std::string camera_clip; int join_timeout=60; bool sdk_mic_test=false, audio_levels = false, mic_meter = false, list_cameras = false, list_meetings = false, pmi = false, fake = false, auth_only = false, zak_login = false, request_video = false, audio_only = false, start = false, host = false, virtual_camera = false, share_test = false, enable_ai = false, ai_status_only = false, seconds_set = false, admit_all = false, end_for_all = false;
    bool engine_computer_sound=false; bool computer_audio=false, mic_mix_cli=false, graph_dumped=false; bool share_audio_tone=false; std::string share_audio_app; int share_sound_after=0;
    std::shared_ptr<zc::AudioSource> mic_tone;
    uint32_t share_width=1280, share_height=720; bool share_size_set=false;
    std::string subscribe_user;
    std::filesystem::path fake_peer_dir;
    std::string owned, mic, speaker, camera_id; zc::OAuthOptions oauth_options; zc::ZoomClientOptions sdk_options;
    for (int i=1; i<argc; ++i) {
      std::string arg = argv[i];
      if (arg=="--virtual-mic-tone" || arg.starts_with("--virtual-mic-tone=")) {
        double hz=440, db=-20;
        if (arg!="--virtual-mic-tone") {
          const auto value=arg.substr(19); const auto comma=value.find(',');
          if (comma==std::string::npos) throw std::runtime_error("--virtual-mic-tone requires HZ,DBFS");
          size_t end=0; hz=std::stod(value.substr(0,comma),&end);
          if (end!=comma) throw std::runtime_error("Invalid tone frequency");
          const auto gain=value.substr(comma+1); db=std::stod(gain,&end);
          if (end!=gain.size()) throw std::runtime_error("Invalid tone dBFS");
        }
        mic_tone=arg=="--virtual-mic-tone"?zc::make_mic_speech(db):zc::make_mic_tone(hz,db); params.start_muted=true; continue;
      }
      if (arg=="--audio-levels") { audio_levels=true; continue; }
      if (arg=="--mic-meter") { mic_meter=true; continue; }
      if (arg=="--list-meetings") { list_meetings=true; continue; }
      if (arg=="--pmi") { pmi=true; continue; }
      if (arg=="--zak-login") { zak_login=true; continue; }
      if (arg=="--request-video") { request_video=true; continue; }
      if (arg=="--sdk-mic-test") { sdk_mic_test=true; continue; }
      if (arg=="--list-cameras") { list_cameras=true; continue; }
      if (arg=="--audio-only") { audio_only=true; continue; }
      if (arg=="--start") { start=true; continue; }
      if (arg=="--host") { host=true; continue; }
      if (arg=="--virtual-camera") { virtual_camera=true; continue; }
      if (arg=="--join-timeout") { if (i+1>=argc) throw std::runtime_error("--join-timeout needs seconds"); join_timeout=std::stoi(argv[++i]); if (join_timeout<1) throw std::runtime_error("--join-timeout must be >= 1"); continue; }
      if (arg=="--virtual-camera-clip") { if (i+1>=argc) throw std::runtime_error("--virtual-camera-clip needs a path"); camera_clip=argv[++i]; virtual_camera=true; continue; }
      if (arg=="--engine-computer-sound") { engine_computer_sound=true; continue; }
      if (arg=="--share-computer-audio") { computer_audio=true; continue; }
      if (arg=="--mic-mix-tone") { mic_mix_cli=true; share_audio_tone=true; continue; }
      if (arg=="--mic-mix-app") { if (i+1>=argc) throw std::runtime_error("--mic-mix-app needs app name"); mic_mix_cli=true; share_audio_app=argv[++i]; continue; }
      if (arg=="--share-audio-tone") { share_audio_tone=true; continue; }
      if (arg=="--share-audio-app") { if (i+1>=argc) throw std::runtime_error("--share-audio-app needs an app name"); share_audio_app=argv[++i]; if (share_audio_app.empty()) throw std::runtime_error("Empty app name"); continue; }
      if (arg=="--share-sound-after") { if (i+1>=argc) throw std::runtime_error("--share-sound-after needs seconds"); share_sound_after=std::stoi(argv[++i]); if (share_sound_after<1 || share_sound_after>3600) throw std::runtime_error("Delay must be 1..3600"); share_test=true; continue; }
      if (arg=="--share-test") { share_test=true; continue; }
      if (arg=="--enable-ai") { enable_ai=true; continue; }
      if (arg=="--ai-status-only") { ai_status_only=true; continue; }
      if (arg=="--admit-all") { admit_all=true; continue; }
      if (arg=="--end-for-all") { end_for_all=true; continue; }
      if (arg=="--auth-only") { auth_only = true; continue; }
      if (arg=="--fake") { fake = true; continue; }
      if (arg=="--help") { std::cout <<
        "zc-spike --meeting DIGITS --mic-mix-app Spotify: selected real mic + app, mono 48 kHz virtual mic; explicitly unmutes after VoIP/source ready\n"
        "zc-spike --meeting DIGITS --mic-mix-tone: real mic + test tone through virtual mic\n"
        "zc-spike --meeting DIGITS --share-computer-audio: built-in computer-audio share; own PipeWire graph at +3s\n" <<
        "zc-spike --meeting DIGITS [--passcode CODE] --share-audio-tone: pure stereo tone, 440 Hz L / 660 Hz R, no mic replacement\n"
        "zc-spike --meeting DIGITS --share-audio-app Spotify: app sound only\n"
        "zc-spike --meeting DIGITS --share-test --share-audio-tone --share-sound-after 5: picture starts silent; adds sound 5 s later\n" << "zc-spike --zak-login [--redirect-uri URL]\nzc-spike --owned DIGITS\nzc-spike [--fake] --list-meetings (read-only)\nzc-spike [--fake] --pmi (read-only)\nzc-spike --audio-only [--mic ID] [--speaker ID]\nzc-spike --auth-only [--seconds 60]\nzc-spike [--fake] --meeting DIGITS --passcode CODE --name NAME [--zak TOKEN] [--request-video] [--start] [--seconds 60]\n"
        "zc-spike [--fake] --host --meeting DIGITS --audio-levels [--seconds 10]: per-user PCM dBFS (host only)\n"
        "zc-spike --sdk-mic-test [--mic ID] [--seconds 10]: SDK enumeration and capture-test capability (no meeting/OAuth)\n"
        "zc-spike --mic-meter [--mic SOURCE] [--seconds 10]: local capture only, no SDK/OAuth\n"
        "zc-spike [--fake] --host --meeting DIGITS [--name NAME] [--seconds 60]\n"
        "  --host: verify OAuth ownership, fetch a fresh ZAK, then start (or join as owner if already started)\n"
        "  --list-cameras [--camera ID]: SDK auth and camera settings only, no meeting/OAuth\n"
        "  --camera ID: select this SDK camera ID and enable video in meeting runs\n"
        "  --virtual-mic-tone[=HZ,DBFS]: default speech-band burst, -20 dBFS RMS; explicit HZ,DBFS selects sine; 1 s on / 1 s silence\n"
        "  --virtual-camera: send a 640x360 15 fps I420 test pattern as our camera\n"
        "  --join-timeout SECONDS: give up if not in the meeting by then (default 60; raise it to wait for the host)\n"
        "  --virtual-camera-clip FILE: send a looped raw 640x360 15 fps I420 clip instead of the pattern\n"
        "  --share-test: 3 s after InMeeting, share a 1280x720 15 fps test pattern (raw share source, no portal)\n"
        "  --engine-computer-sound: with --share-test, probe Zoom engine capture (no custom share audio); graphs at +3/+10 s\n"
        "  --share-size WxH: exact synthetic share size (even, 64x36..8192x8192); requires --share-test\n"
        "  --enable-ai: call enable_ai_companion 5 s after InMeeting; logs each smart summary state with timestamps\n"
        "  --ai-status-only: log AI/smart summary states for 20 s (or --seconds) after InMeeting; no AI action\n"
        "  --subscribe-user NAME|ID: subscribe that participant's video and decode its test-pattern counter\n"
        "  --admit-all: as host/co-host, admit waiting-room participants now and on arrival\n"
        "  --end-for-all: as host, end the meeting for everyone on exit (falls back to leave)\n"
        "  --fake-peer-dir DIR: tools/e2e.sh offline mailbox; requires --fake\n"
        "  --fake also supports --owned/--auth-only as synthetic preflight (no SDK/OAuth)\n"
        "  --sdk-data-dir NAME: SDK data under ~/.zoomsdk/NAME/ (default: omaroom) (also with --auth-only)\n"; return 0; }
      if (i+1==argc) throw std::runtime_error("Missing option value");
      std::string value = argv[++i];
      if (arg=="--owned") owned=value;
      else if (arg=="--share-size") {
        const auto x=value.find('x');
        auto dimension=[](const std::string& v,uint32_t minimum) {
          uint32_t n=0; const auto [end,ec]=std::from_chars(v.data(),v.data()+v.size(),n);
          if (ec!=std::errc{} || end!=v.data()+v.size() || n<minimum || n>8192 || n%2)
            throw std::runtime_error("--share-size requires even WxH in 64x36..8192x8192");
          return n;
        };
        if (x==std::string::npos) throw std::runtime_error("--share-size requires WxH");
        share_width=dimension(value.substr(0,x),64); share_height=dimension(value.substr(x+1),36); share_size_set=true;
      }
      else if (arg=="--fake-peer-dir") fake_peer_dir=value;
      else if (arg=="--redirect-uri") oauth_options.redirect_uri=value;
      else if (arg=="--camera") { if (value.empty()) throw std::runtime_error("Empty camera ID"); camera_id=value; }
      else if (arg=="--mic") mic=value;
      else if (arg=="--sdk-data-dir") { zc::validate_sdk_data_dir(value); sdk_options.sdk_data_dir=value; }
      else if (arg=="--speaker") speaker=value;
      else if (arg=="--subscribe-user") { if (value.empty()) throw std::runtime_error("--subscribe-user needs a name or id"); subscribe_user=value; }
      else if (arg=="--meeting") params.meeting_number = value;
      else if (arg=="--passcode") params.passcode = value;
      else if (arg=="--name") params.display_name = value;
      else if (arg=="--zak") params.zak = value;
      else if (arg=="--seconds") {
        size_t used = 0; seconds = std::stoi(value,&used);
        if (used!=value.size() || seconds<1 || seconds>86400) throw std::runtime_error("Seconds must be 1..86400");
        seconds_set=true;
      } else throw std::runtime_error("Unknown option: "+arg);
    }
    if (share_sound_after && share_audio_app.empty()) share_audio_tone=true;
    if (share_audio_tone && !share_audio_app.empty()) throw std::runtime_error("Choose tone or an app");
    if (engine_computer_sound && (!share_test || share_audio_tone || !share_audio_app.empty() || mic_tone || computer_audio))
      throw std::runtime_error("--engine-computer-sound requires --share-test and cannot combine with custom sound");
    if (engine_computer_sound) setenv("OMAROOM_ENGINE_COMPUTER_SOUND","1",1);
    if (computer_audio && (share_audio_tone || !share_audio_app.empty() || share_test || mic_tone)) throw std::runtime_error("Computer audio probe cannot be combined with other sound sources");
    const bool share_sound_requested=share_audio_tone || !share_audio_app.empty();
    if (share_size_set && !share_test) throw std::runtime_error("--share-size requires --share-test");
    const int modes=int(sdk_mic_test)+int(mic_meter)+int(auth_only)+int(zak_login)+int(!owned.empty())+int(audio_only)+int(list_meetings)+int(pmi)+int(list_cameras);
    if (modes>1 || (modes && (!params.meeting_number.empty() || !params.passcode.empty() || !params.zak.empty() || request_video || audio_levels || start || host || virtual_camera || mic_tone || share_test || share_sound_requested || computer_audio || enable_ai || ai_status_only || !subscribe_user.empty() || admit_all || end_for_all)) || (fake && zak_login))
      throw std::runtime_error("Standalone diagnostic modes cannot be combined with each other or meeting options");
    if (!fake_peer_dir.empty() && (!fake || audio_only || zak_login || list_meetings || pmi || start || !params.zak.empty()))
      throw std::runtime_error("--fake-peer-dir requires --fake and an e2e-compatible mode");
    if (ai_status_only && enable_ai) throw std::runtime_error("--ai-status-only takes no AI action; do not combine with --enable-ai");
    if (audio_levels && !host) throw std::runtime_error("--audio-levels requires --host and an owned meeting");
    if (sdk_mic_test && (audio_only || mic_meter || list_cameras || list_meetings || pmi || auth_only || zak_login || !owned.empty() || !params.meeting_number.empty() || host || start || !speaker.empty()))
      throw std::runtime_error("--sdk-mic-test accepts only --mic and --seconds; no meeting/OAuth");
    if (audio_levels && !seconds_set) seconds=10;
    if (ai_status_only && !seconds_set) seconds=20;
    if ((!mic.empty() || !speaker.empty()) && !audio_only && !mic_meter && !sdk_mic_test) throw std::runtime_error("Device selection flags require --audio-only");
    if (!sdk_options.sdk_data_dir.empty() && (zak_login || !owned.empty() || audio_only || list_meetings || pmi))
      throw std::runtime_error("--sdk-data-dir applies to meeting runs, --auth-only and --list-cameras");
    if (sdk_options.sdk_data_dir.empty() && !mic_meter) sdk_options.sdk_data_dir = "omaroom";
    if (!camera_id.empty() && (auth_only || zak_login || !owned.empty() || audio_only || virtual_camera || list_meetings || pmi))
      throw std::runtime_error("--camera requires --list-cameras or a physical-camera meeting run");
    if (host && (start || !params.zak.empty())) throw std::runtime_error("--host fetches its own ZAK and chooses start/join; do not combine with --start or --zak");
    if (mic_meter) {
      if (fake || !speaker.empty() || !camera_id.empty() || !fake_peer_dir.empty() || !sdk_options.sdk_data_dir.empty())
        throw std::runtime_error("--mic-meter accepts only --mic and --seconds; no SDK/OAuth");
      zc::detail::MicMeter meter;
      if (!meter.start(mic.empty()?"default":mic,"")) throw std::runtime_error(meter.error());
      if (!seconds_set) seconds=10;
      const auto deadline=Clock::now()+std::chrono::seconds(seconds);
      bool received=false;
      while (Clock::now()<deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!meter.error().empty()) throw std::runtime_error(meter.error());
        if (!meter.has_audio()) continue;
        received=true;
        const auto r=meter.reading();
        std::cout << "[mic] source=" << meter.source() << " rate=" << meter.rate() << " channels=" << meter.channels()
          << " rms_dbfs=" << r.rms_db << " peak_dbfs=" << r.peak_db << " hold_dbfs=" << r.held_peak_db
          << " rms_level=" << r.rms_level << " peak_level=" << r.peak_level << '\n';
      }
      if (!received) throw std::runtime_error("No microphone format/data received");
      return 0;
    }
    if (list_meetings || pmi) {
      if (fake) {
        if (pmi) std::cout << "[fake] PMI=12345678901 personal URL=https://example.invalid/j/12345678901\n";
        else std::cout << "[fake] 98765432101 | Synthetic upcoming meeting | 2026-09-26T11:30:00-07:00 | 30 min | type=2\n";
        return 0;
      }
      zc::OAuthClient oauth(zc::load_credentials(),oauth_options);
      if (pmi) {
        const auto me=oauth.get_me();
        std::cout << "[OAuth] PMI=" << me.pmi << " personal URL=" << me.personal_meeting_url << '\n';
      } else {
        const auto result=oauth.list_upcoming_meetings();
        if (result.status==zc::UpcomingMeetingsStatus::NeedsReconsent) {
          std::cerr << "[OAuth] needs re-consent: meeting:read:list_meetings; explicitly run --zak-login to grant the new scopes\n";
          return 2;
        }
        for (const auto& m:result.meetings)
          std::cout << m.id << " | " << m.topic << " | " << m.start_time << " | " << m.duration_min << " min | type=" << m.type << '\n';
        std::cout << "[OAuth] " << result.meetings.size() << " upcoming meetings (first page, up to 30)\n";
      }
      return 0;
    }
    if (fake && (auth_only || !owned.empty())) {
      if (!owned.empty()) {
        if (owned.find_first_not_of("0123456789")!=std::string::npos) throw std::runtime_error("Owned meeting number must contain digits only");
        const bool running=!fake_peer_dir.empty() && std::filesystem::exists(fake_peer_dir/"running");
        std::cout << "[fake] meeting owned=true status=" << (running?"started":"waiting") << " (synthetic; no OAuth)\n";
      } else std::cout << "[auth] SUCCESS: fake authentication (no SDK or credentials); sdk_error=0; auth_result=0\n";
      return 0;
    }
    if (zak_login || !owned.empty()) {
      oauth_options.on_authorize_url=[](const std::string& url) {
        std::filesystem::create_directories("build/spike");
        std::ofstream file("build/spike/oauth-authorize-url.txt");
        file << url << '\n'; file.close();
        if (!file) throw std::runtime_error("Cannot save OAuth authorize URL fallback");
      };
      zc::OAuthClient oauth(zc::load_credentials(),oauth_options);
      if (zak_login) {
        std::cout << "[OAuth] Opening Zoom consent in the browser; waiting for loopback callback" << std::endl;
        oauth.authorize(); std::cout << "[OAuth] Authorization and private token storage succeeded" << std::endl;
      }
      const auto me=oauth.get_me();
      std::cout << "[OAuth] user id=" << me.id << " display name=" << me.display_name << std::endl;
      if (!owned.empty()) {
        const auto meeting=oauth.get_meeting(owned);
        std::cout << "[OAuth] meeting " << owned << " owned=" << (meeting.owned?"true":"false")
          << " status=" << (meeting.status.empty()?"(absent)":meeting.status) << std::endl;
      }
      const auto zak=oauth.get_zak();
      std::cout << "[OAuth] ZAK length=" << zak.size() << " (value withheld)" << std::endl;
      return zak.empty()?1:0;
    }
    if (list_cameras) {
      Spike probe;
      probe.log("[session] " + zc_log::metadata(fake, "none"));
      auto client=fake?zc::make_fake_client():zc::make_zoom_client(zc::load_credentials(),sdk_options);
      if (!client) throw std::runtime_error("Zoom SDK unavailable");
      probe.client=client.get(); client->set_events(&probe);
      if (!camera_id.empty()) client->select_camera(camera_id);
      client->initialize_audio();
      {
        std::unique_lock lock(probe.mutex);
        probe.changed.wait_for(lock,std::chrono::seconds(seconds),[&] { return probe.audio_ready || probe.failed_ever; });
      }
      client->set_events(nullptr);
      const auto devices=client->cameras();
      for (const auto& d:devices) probe.log("camera id="+d.id+" name="+d.name+(d.is_selected?" selected":""));
      const bool selected=camera_id.empty() || std::any_of(devices.begin(),devices.end(),[&](const auto& d) { return d.id==camera_id && d.is_selected; });
      const bool success=probe.audio_ready && !probe.errors && selected;
      std::cout << "[cameras] " << (success?"SUCCESS":"FAILED") << "; no meeting joined; no OAuth\n";
      return success?0:1;
    }
    if (sdk_mic_test || audio_only) {
      Spike probe;
      probe.log("[session] " + zc_log::metadata(fake, "none"));
      const auto audio_options=sdk_mic_test?zc::ZoomClientOptions{.sdk_data_dir="omaroom-mic-probe"}:zc::ZoomClientOptions{};
      auto client=fake?zc::make_fake_client():zc::make_zoom_client(zc::load_credentials(),audio_options);
      if (!client) throw std::runtime_error("Zoom SDK unavailable");
      probe.client=client.get(); client->set_events(&probe); client->initialize_audio();
      {
        std::unique_lock lock(probe.mutex);
        probe.changed.wait_for(lock,std::chrono::seconds(seconds),[&]{return probe.audio_ready || probe.failed_ever;});
      }
      if (probe.audio_ready) {
        for (const auto& d:client->mics()) probe.log("mic "+d.id+" "+d.name+(d.is_selected?" selected":""));
        for (const auto& d:client->speakers()) probe.log("speaker "+d.id+" "+d.name+(d.is_selected?" selected":""));
        if (!mic.empty()) client->select_mic(mic);
        if (!speaker.empty()) client->select_speaker(speaker);
        const auto wanted=size_t(!mic.empty())+size_t(!speaker.empty());
        std::unique_lock lock(probe.mutex);
        probe.changed.wait_for(lock,std::chrono::seconds(5),[&]{return probe.selections>=wanted || probe.errors;});
      }
      if (sdk_mic_test && probe.audio_ready) {
        zc::detail::MicMeter meter;
        auto devices=client->mics();
        auto chosen=std::find_if(devices.begin(),devices.end(),[&](const auto& d) { return mic.empty()?d.is_selected:d.id==mic; });
        if (chosen==devices.end() || !chosen->is_selected) throw std::runtime_error("Requested SDK microphone unavailable or selection failed");
        meter.start(chosen->id,chosen->name);
        client->set_sdk_mic_test(true);
        const auto deadline=Clock::now()+std::chrono::seconds(seconds_set?seconds:10);
        while (Clock::now()<deadline && !interrupted) {
          probe.log("[audio-tx] mic-test sdk_level=unavailable local_dbfs="+std::to_string(meter.reading().rms_db)+" verdict=Unavailable (Linux SDK has no capture-test API)");
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        probe.log("[audio-tx] mic-test local source="+meter.source()+" rate="+std::to_string(meter.rate())+" channels="+std::to_string(meter.channels())+" error="+meter.error());
        client->set_sdk_mic_test(false);
        client->set_events(nullptr);
        std::cout << "[audio-tx] SDK capture open/read unverified: test helper is Windows-only; no meeting or OAuth used\n";
        return 2;
      }
      client->set_events(nullptr);
      auto selected=[](const auto& list,const auto& id) { return id.empty() || std::any_of(list.begin(),list.end(),[&](const auto& d){return d.id==id && d.is_selected;}); };
      const bool success=probe.audio_ready && !probe.errors && selected(client->mics(),mic) && selected(client->speakers(),speaker);
      std::cout << "[audio] " << (success?"SUCCESS":"FAILED") << "; no meeting joined; selections=" << probe.selections << std::endl;
      return success?0:1;
    }
    if (auth_only) {
      std::cout << "[auth] Omaroom SDK initialization and JWT authentication only; no meeting join\n" << std::flush;
      if (!sdk_options.sdk_data_dir.empty()) std::cout << "[auth] SDK data dir ~/.zoomsdk/" << sdk_options.sdk_data_dir << "/\n";
      const auto result = zc::authenticate_sdk(zc::load_credentials(),seconds,sdk_options);
      std::cout << "[auth] " << (result.success?"SUCCESS":"FAILED") << ": " << result.detail
        << "; sdk_error=" << result.sdk_error << "; auth_result=" << result.auth_result << '\n';
      return result.success?0:1;
    }
    if (fake && params.meeting_number.empty()) params.meeting_number = "123456789";
    if (params.meeting_number.empty() || params.meeting_number.find_first_not_of("0123456789")!=std::string::npos) throw std::runtime_error("Meeting number must contain digits only");
    Spike probe;
    auto client = fake ? zc::make_fake_client() : zc::make_zoom_client(zc::load_credentials(),sdk_options);
    if (!client) throw std::runtime_error("Zoom SDK unavailable in this build; use --fake");
    probe.fake_peer_dir=fake_peer_dir; probe.fake_peer_host=!fake_peer_dir.empty() && host;
    probe.log("[session] " + zc_log::metadata(fake, "none"));
    if (mic_mix_cli && !client->share_sound_through_mic()) throw std::runtime_error("Unset OMAROOM_SHARE_AUDIO_CHANNEL for --mic-mix-* probes");
    probe.client = client.get(); probe.fake = fake; probe.audio_levels=audio_levels; probe.tone_enabled=bool(mic_tone)||mic_mix_cli; probe.target = subscribe_user; std::filesystem::create_directories(probe.output);
    if (audio_levels) probe.log("audio-levels: per-user PCM dBFS for "+std::to_string(seconds)+" s after InMeeting; activity fallback is not measured audio");
    if (ai_status_only) probe.log("ai-status-only: logging AI/smart summary states for "+std::to_string(seconds)+" s after InMeeting; no AI action");
    if (!subscribe_user.empty()) probe.log("subscribe-user: video target "+subscribe_user+"; decoding its test-pattern counter");
    std::signal(SIGINT,interrupt); std::signal(SIGTERM,interrupt);
    client->set_events(&probe); client->set_frame_sink(&probe);
    if (!camera_id.empty()) {
      client->select_camera(camera_id);
      probe.physical_camera=true;
      probe.loopback_self=true;
    }
    std::shared_ptr<CountingSource> camera;
    if (mic_tone) {
      if (!fake_peer_dir.empty() && !host) mic_tone=std::make_shared<PeerAudioSource>(mic_tone,fake_peer_dir/"mic.pcm");
      client->set_virtual_mic(mic_tone);
      probe.log("virtual mic: 48000 Hz mono PCM16 alternating 1 s signal / 1 s silence (default: speech-band AM multitone)");
    }
    if (virtual_camera) {
      camera=std::make_shared<CountingSource>(camera_clip.empty() ? zc::make_test_pattern(640,360,15) : zc::make_i420_clip(camera_clip.c_str(),640,360,15));
      probe.loopback_self=fake; client->set_virtual_camera(camera);
      probe.log(camera_clip.empty() ? "virtual camera: 640x360 @ 15 fps test pattern registered before join" : "virtual camera: 640x360 @ 15 fps looped I420 clip "+camera_clip+" registered before join");
    }
    if (admit_all) { client->set_auto_admit(true); probe.log("admit-all: waiting-room auto-admit enabled before join"); }
    if (fake && !sdk_options.sdk_data_dir.empty()) probe.log("fake: --sdk-data-dir "+sdk_options.sdk_data_dir+" unused (no SDK)");
    probe.on_state(client->state(),"initial client state before join");
    std::optional<zc::OAuthClient> oauth;
    if (!fake && (start || host || !params.zak.empty())) oauth.emplace(zc::load_credentials(),oauth_options);
    if (oauth && !host) {
      params.meeting_owned=oauth->meeting_owned_by_me(params.meeting_number);
      if (params.zak.empty()) params.zak=oauth->get_zak();
      if (start && !params.meeting_owned) throw std::runtime_error("Cannot start a meeting not owned by the OAuth user");
    }
    // --host: ZAKs from /users/me/zak expire after five minutes, so fetch one
    // immediately before each Start/Join attempt and never reuse it.
    auto fresh_zak=[&]() {
      if (fake) { probe.log("[host] fake: synthetic ZAK, no OAuth request"); return std::string("fake-zak"); }
      auto zak=oauth->get_zak();
      if (zak.empty()) throw std::runtime_error("OAuth returned an empty ZAK");
      probe.log("[host] fresh ZAK fetched, length="+std::to_string(zak.size())+" (value withheld)");
      return zak;
    };
    auto host_join=[&]() {
      params.zak=fresh_zak(); params.meeting_owned=true;
      probe.log("[host] joining as owner with ZAK (JWT role 1)"); client->join(params);
    };
    bool host_retried = false;
    auto route = zc::JoinRoute::Join;
    if (!fake_peer_dir.empty() && !host) {
      probe.on_state(zc::MeetingState::InWaitingRoom,"fake peer waiting for A's synthetic admission");
      const auto deadline=Clock::now()+std::chrono::seconds(60);
      while (!interrupted && !std::filesystem::exists(fake_peer_dir/"admitted") && Clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (interrupted || !std::filesystem::exists(fake_peer_dir/"admitted")) throw std::runtime_error("Fake peer admission timed out");
    }
    if (host) {
      if (fake) { probe.log("[host] fake: ownership assumed, meeting status waiting"); route=zc::choose_join_route(true,"waiting"); }
      else {
        const auto meeting=oauth->get_meeting(params.meeting_number);
        probe.log("[host] Meetings API owned="+std::string(meeting.owned?"true":"false")+" status="+(meeting.status.empty()?"(absent)":meeting.status));
        if (!meeting.owned) throw std::runtime_error("--host requires a meeting owned by the OAuth user");
        route=zc::choose_join_route(meeting.owned,meeting.status);
      }
      probe.log(std::string("[host] route ")+zc::join_route_name(route));
      if (route==zc::JoinRoute::JoinAsOwner) host_join();
      else { params.zak=fresh_zak(); params.meeting_owned=true; probe.log("[host] starting meeting as host"); client->start_meeting(params); }
    } else if (start) client->start_meeting(params); else client->join(params);
    bool requested_ai = false, requested_video = false, timed_out = false, shared = false, share_sound_on=false;
    std::optional<Clock::time_point> share_started_at;
    if (!share_audio_app.empty()) client->scan_audio_apps();
    std::shared_ptr<CountingSource> share_source;
    std::vector<uint8_t> peer_frame(probe.fake_peer_host?640*360*3/2:0);
    bool peer_admitted=false;
    std::ifstream peer_audio; zc::detail::AudioRms peer_rms;
    { std::unique_lock lock(probe.mutex);
      while (!interrupted && probe.state!=zc::MeetingState::Ended) {
        if (probe.state==zc::MeetingState::Failed) {
          // Start can fail when the meeting is already running elsewhere; the
          // SDK result is the fallback signal. Retry once as an owner join.
          if (!host || !zc::retry_as_owner_join(route,host_retried,probe.joined.has_value())) break;
          host_retried = true; probe.log("[host] Start failed before InMeeting; retrying once as owner join");
          probe.state = zc::MeetingState::Idle; probe.failed_ever = false;
          lock.unlock(); host_join(); lock.lock();
          continue;
        }
        auto now = Clock::now();
        if (probe.joined) {
          if (!fake_peer_dir.empty()) {
            if (host) {
              if (!peer_admitted && probe.admitted) {
                std::ofstream(fake_peer_dir/"running") << "fake host in meeting\n";
                std::ofstream(fake_peer_dir/"admitted") << "fake guest admitted\n";
                peer_admitted=true;
              }
              if (!peer_audio.is_open()) peer_audio.open(fake_peer_dir/"mic.pcm",std::ios::binary);
              if (peer_audio.is_open()) {
                peer_audio.clear();
                // Consume complete PCM blocks only; never replay an old mailbox sample.
                for (unsigned n=0;n<100;++n) {
                  const auto offset=peer_audio.tellg(); zc::AudioBlock pcm;
                  if (!peer_audio.read(reinterpret_cast<char*>(pcm.data()),sizeof(pcm))) {
                    peer_audio.clear(); peer_audio.seekg(offset); break;
                  }
                  peer_rms.pcm16(reinterpret_cast<const char*>(pcm.data()),sizeof(pcm),48000,1,[&](float) {
                    const auto r=peer_rms.reading();
                    lock.unlock(); probe.on_raw_audio_level(6,r.rms_db,r.peak_db); lock.lock();
                  });
                }
              }
              std::ifstream wire(fake_peer_dir/"camera.i420",std::ios::binary);
              if (wire.read(reinterpret_cast<char*>(peer_frame.data()),static_cast<std::streamsize>(peer_frame.size()))) {
                probe.target_id=6; probe.seen_target_id=6; probe.target_name="Omaroom-B";
                zc::Frame frame{640,360,peer_frame.data(),peer_frame.data()+640*360,peer_frame.data()+640*360*5/4,640,320,0,0};
                lock.unlock(); probe.on_frame(6,zc::StreamKind::Video,frame); lock.lock();
              }
            } else if (std::filesystem::exists(fake_peer_dir/"ended")) {
              probe.peer_ended=true;
              probe.log("fake peer: host ended the meeting; delivering Ended via FakeClient leave");
              lock.unlock(); probe.stop_tone(); client->leave(); lock.lock();
              probe.changed.wait_for(lock,std::chrono::seconds(5),[&]{return probe.state==zc::MeetingState::Ended;});
              break;
            }
          }
          if (audio_levels && !probe.role.empty() && probe.role!="host" && probe.role!="cohost") {
            probe.log("audio-levels: host/co-host role required; stopping probe");
            ++probe.errors; break;
          }
          if (request_video && !requested_video) {
            requested_video=true; lock.unlock(); client->request_video_permission(); lock.lock();
          }
          if (computer_audio && !shared && now-*probe.joined>=std::chrono::seconds(3)) {
            shared=true; lock.unlock(); client->start_share_computer_audio(); lock.lock();
          }
          if (probe.computer_audio_started && !graph_dumped && now-*probe.computer_audio_started>=std::chrono::seconds(3)) {
            graph_dumped=true;
            lock.unlock(); const auto graph=fake?std::vector<std::string>{"PipeWire own graph (fake; no graph inspected)"}:probe_own_pipewire_graph(); lock.lock();
            for (const auto& line:graph) probe.log(line);
          }
          if (share_sound_requested && !share_test && !shared && now-*probe.joined>=std::chrono::seconds(3)) {
            shared=true; share_started_at=now;
            probe.log("share audio: starting pure audio share (no portal)");
            lock.unlock(); client->start_share_audio(); lock.lock();
          }
          if (share_test && !shared && now-*probe.joined>=std::chrono::seconds(3)) {
            shared = true; share_started_at=now; share_source=std::make_shared<CountingSource>(zc::make_test_pattern(share_width,share_height,15));
            probe.log("share test: starting "+std::to_string(share_width)+"x"+std::to_string(share_height)+" @ 15 fps pattern share (no portal, exact probe size)");
            lock.unlock(); client->start_share_source(share_source); lock.lock();
          }
          if (share_sound_requested && share_started_at && !share_sound_on && now-*share_started_at>=std::chrono::seconds(share_sound_after)) {
            if (share_audio_tone) {
              share_sound_on=true; probe.log("share audio: enable stereo test tone");
              lock.unlock(); client->set_share_audio_test_tone(true); lock.lock();
            } else {
              lock.unlock(); const auto apps=client->list_audio_apps(); lock.lock();
              std::vector<std::string> keys;
              for (const auto& app:apps) if (app.name==share_audio_app || app.key==share_audio_app) keys.push_back(app.key);
              if (!keys.empty()) {
                share_sound_on=true; probe.log("share audio: selecting "+share_audio_app+" ("+std::to_string(keys.size())+" app identities)");
                lock.unlock(); client->set_share_sound(keys); lock.lock();
              }
            }
          }
          if (enable_ai && !requested_ai && now-*probe.joined>=std::chrono::seconds(5)) {
            requested_ai = true; probe.log("enable-ai: calling enable_ai_companion at +5 s"); lock.unlock(); client->enable_ai_companion(); lock.lock();
          }
          if (now-*probe.joined>=std::chrono::seconds(seconds)) break;
        } else if (now-probe.started>=std::chrono::seconds(join_timeout)) { timed_out = true; break; }
        probe.changed.wait_for(lock,std::chrono::milliseconds(100));
      }
    }
    bool failed;
    { std::lock_guard lock(probe.mutex); failed = probe.failed_ever || probe.state==zc::MeetingState::Failed; }
    if (computer_audio) client->stop_share();
    if (share_sound_requested) { client->set_share_sound({}); client->set_share_audio_test_tone(false); client->stop_share(); }
    probe.stop_tone();
    bool ended_for_all = false;
    if (end_for_all && probe.joined) {
      size_t errors_before; { std::lock_guard lock(probe.mutex); errors_before=probe.errors; probe.log("end-for-all: ending the meeting for everyone"); }
      client->end_meeting_for_all();
      std::unique_lock lock(probe.mutex);
      probe.changed.wait_for(lock,std::chrono::seconds(8),[&]{return probe.state==zc::MeetingState::Ended || probe.errors>errors_before;});
      ended_for_all = probe.state==zc::MeetingState::Ended;
      if (!ended_for_all) probe.log("end-for-all: not ended (not host?); falling back to leave");
    }
    if (ended_for_all && !fake_peer_dir.empty()) {
      std::ofstream(fake_peer_dir/"ended") << "fake host ended for all\n";
      std::filesystem::remove(fake_peer_dir/"running");
    }
    bool already_ended; { std::lock_guard lock(probe.mutex); already_ended=probe.state==zc::MeetingState::Ended; }
    if (!ended_for_all && !already_ended) {
      probe.log("local-leave: duration elapsed or run stopped");
      client->leave();
      std::unique_lock lock(probe.mutex); probe.changed.wait_for(lock,std::chrono::seconds(5),[&]{return probe.state==zc::MeetingState::Ended;});
    }
    client->set_frame_sink(nullptr); client->set_events(nullptr);
    size_t video = 0, share = 0, pattern = 0, pattern_share = 0;
    std::string pattern_users;
    for (auto [user,count] : probe.pattern_share_frames) { (void)user; pattern_share += count; }
    for (auto [user,count] : probe.pattern_frames) { pattern += count; pattern_users += " "+std::to_string(user)+"="+std::to_string(count); }
    for (auto [key,count] : probe.frames) (key.second==zc::StreamKind::Share?share:video) += count;
    std::cout << "\n--- zc-spike summary (" << (fake?"fake":"SDK") << ") ---\n"
      << "State: " << name(probe.state) << "; video frames: " << video << "; share frames: " << share
      << "\nVirtual camera frames sent: " << (camera?std::to_string(camera->rendered.load()):"off")
      << "; received test-pattern frames: " << pattern << (pattern_users.empty()?"":" ("+pattern_users.substr(1)+")")
      << "\nShare test frames sent: " << (share_source?std::to_string(share_source->rendered.load()):share_test?"not started":"off")
      << "; received test-pattern share frames: " << pattern_share
      << "\nWaiting room: seen=" << probe.waiting_seen << " admitted=" << probe.admitted << (admit_all?"":" (auto-admit off)")
      << "; ended for all: " << (end_for_all?(ended_for_all?"yes":"no"):"not requested")
      << "\nSelf role: " << (probe.role.empty()?"unknown":probe.role) << "; role changes: " << probe.role_changes
      << "\nAI smart summary states: " << [&]{ std::string t; for (const auto& st:probe.ai_states) t+=(t.empty()?"":" -> ")+st; return t.empty()?std::string("none observed"):t; }()
      << (ai_status_only?" (status only, no action)":"")
      << "\nSubscribe-user: " << (subscribe_user.empty()?std::string("off"):subscribe_user+"; "+probe.counter_text())
      << "\nChat events: " << probe.chats << "; AI observed on: " << (probe.ai?"yes":"no") << "; errors: " << probe.errors
      << "\nVideo by permission: ungranted=" << probe.video_without_permission << " granted=" << probe.video_with_permission << " unknown=" << probe.video_unknown_permission << " recording-active=" << probe.video_recording_active
      << "\nRaw video without recording permission: " << (probe.without_permission?"yes":(!probe.permission_known?"unknown":"not observed"))
      << (fake?" (synthetic; does not establish Zoom behavior)":"") << "\nJoin timeout: " << (timed_out?"yes":"no") << "; interrupted: " << (interrupted?"yes":"no")
      << "\nFrames: " << probe.output << '\n';
    if (mic_tone) std::cout << "Virtual mic: start-send=" << (probe.tone_started?"yes":"no")
      << "; tone streaming=" << (probe.tone_streaming?"yes":"no") << '\n';
    if (audio_levels) std::cout << "Audio level readings: " << probe.audio_readings
      << (probe.audio_readings?"":" (no per-user PCM received; check subscription diagnostic and have a participant speak)") << '\n';
    if (share_sound_requested) std::cout << "Share sound requested: yes; source selected: " << (share_sound_on?"yes":"no") << '\n';
    return (share_sound_requested && !share_sound_on) || (mic_tone && !probe.tone_streaming) || (audio_levels && (!probe.audio_readings || probe.errors)) || (!fake_peer_dir.empty() && !host && !probe.peer_ended) || failed || timed_out || probe.write_failed || probe.state!=zc::MeetingState::Ended || (!fake && probe.errors>0) || (end_for_all && probe.joined && !ended_for_all) || (fake && ((!audio_levels && (!video || !share)) || (enable_ai && seconds>=6 && !probe.ai) || (ai_status_only && (probe.ai || probe.ai_states.empty())) ||
      (!subscribe_user.empty() && probe.progress.decoded<2) || (admit_all && seconds>=2 && !probe.admitted) || (camera && (!camera->rendered || !pattern)) || (share_test && (!share_source || !share_source->rendered || !pattern_share)))) ? 1 : 0;
  } catch (const std::exception& e) { std::cerr << "zc-spike: " << e.what() << '\n'; return 1; }
}
