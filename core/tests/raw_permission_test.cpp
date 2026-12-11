// Remote video permission for hosts/co-hosts of meetings this account does not
// own: CanStartRawRecording returns WRONG_USAGE and, before the fix, nothing
// requested the privilege or offered a retry. See docs/DECISIONS.md.
#include "raw_permission.h"
#include "zc/client.h"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

using namespace zc::detail;
using namespace std::chrono_literals;
using zc::VideoPermissionState;

namespace {
int failures = 0;
void expect(bool ok, const std::string& what) { if (!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; } }

struct Probe : zc::ClientEvents, zc::FrameSink {
  std::mutex mutex;
  std::condition_variable changed;
  std::map<zc::UserId, unsigned> frames;
  std::string logs;
  zc::Client* client = nullptr;
  void on_state(zc::MeetingState s, const std::string&) override {
    if (s == zc::MeetingState::InMeeting) client->subscribe_video(2, 640, 360);
  }
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
  void on_error(const std::string&) override {}
  void on_raw_recording_permission(bool, bool) override { std::lock_guard lock(mutex); changed.notify_all(); }
  void on_frame(zc::UserId id, zc::StreamKind, const zc::Frame&) override {
    std::lock_guard lock(mutex); ++frames[id]; changed.notify_all();
  }
  void on_stream_end(zc::UserId, zc::StreamKind) override {}
  void on_diagnostic(const std::string& s) override { std::lock_guard lock(mutex); logs += s + '\n'; changed.notify_all(); }
  template <class Pred> bool wait(Pred pred, std::chrono::milliseconds timeout = 3s) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, timeout, [&] { return pred(); });
  }
};

void policy() {
  using G = RawGate; using S = RawGateStep;
  // Granted gate always starts, any role.
  for (bool host : {false, true}) for (bool req : {false, true})
    expect(raw_gate_step(G::Success, host, req) == S::Start, "success starts");
  // Participants: request when asked, otherwise wait (existing behaviour).
  for (auto g : {G::NoPermission, G::WrongUsage, G::Other}) {
    expect(raw_gate_step(g, false, true) == S::Request, "participant requests on click");
    expect(raw_gate_step(g, false, false) == S::Wait, "participant waits without a click");
  }
  // The bug: co-host in a non-owned meeting, gate WRONG_USAGE -> must request.
  expect(raw_gate_step(G::WrongUsage, true, true) == S::Request, "cohost WRONG_USAGE requests");
  expect(raw_gate_step(G::NoPermission, true, true) == S::Request, "cohost NO_PERMISSION requests");
  expect(raw_gate_step(G::WrongUsage, true, false) == S::Wait, "cohost passive check waits");
  expect(raw_gate_step(G::Other, true, true) == S::Unavailable, "host other refusal is terminal");
  expect(raw_gate_step(G::Other, true, false) == S::Unavailable, "host other refusal is terminal (passive)");

  expect(host_should_auto_request(G::WrongUsage, true, false), "host auto-requests once on WRONG_USAGE");
  expect(host_should_auto_request(G::NoPermission, true, false), "host auto-requests once on NO_PERMISSION");
  expect(!host_should_auto_request(G::WrongUsage, true, true), "no second automatic request");
  expect(!host_should_auto_request(G::WrongUsage, false, false), "participants never auto-request");
  expect(!host_should_auto_request(G::Success, true, false), "nothing to request when granted");
  expect(!host_should_auto_request(G::Other, true, false), "other refusals are not requested");

  const auto ok = raw_request_outcome(true, true, "SDKERR_WRONG_USAGE", "SDKERR_SUCCESS");
  expect(ok.state == VideoPermissionState::Requested && ok.reason.empty(), "accepted request waits on the host");
  const auto host_fail = raw_request_outcome(false, true, "SDKERR_WRONG_USAGE", "SDKERR_WRONG_USAGE");
  expect(host_fail.state == VideoPermissionState::Unavailable, "refused host request is terminal");
  expect(host_fail.reason.find("meeting owner's account does not allow local recording for host/co-host") != std::string::npos,
         "host reason names the owner's setting: " + host_fail.reason);
  expect(host_fail.reason.find("RequestLocalRecordingPrivilege SDKERR_WRONG_USAGE") != std::string::npos, "host reason names the SDK error");
  const auto part_fail = raw_request_outcome(false, false, "SDKERR_NO_PERMISSION", "SDKERR_NO_PERMISSION");
  expect(part_fail.state == VideoPermissionState::Unavailable && !part_fail.reason.empty(), "refused participant request explains");
  expect(host_raw_refused_reason("SDKERR_UNINITIALIZE").find("owner") == std::string::npos,
         "a non-requestable refusal does not blame the owner's account");
  expect(std::string(raw_gate_step_name(S::Request)) == "Request", "step names");
}

// The fake walks ZoomClient's co-host path: automatic request at join,
// the host lets it time out, the manual retry brings remote video in.
void cohost_fake() {
  Probe probe;
  auto client = zc::make_fake_client({"cohost", 300});
  probe.client = client.get();
  client->set_events(&probe); client->set_frame_sink(&probe);
  client->join({"123", "", "Cohost", ""});
  expect(probe.wait([&] { return client->state() == zc::MeetingState::InMeeting; }), "cohost reaches InMeeting");
  expect(probe.wait([&] { return client->video_permission_state() == VideoPermissionState::Requested; }),
         "cohost requested the privilege automatically");
  expect(probe.wait([&] { return probe.logs.find("RequestLocalRecordingPrivilege SDKError=0") != std::string::npos; }),
         "request is logged");
  std::this_thread::sleep_for(150ms);
  { std::lock_guard lock(probe.mutex); expect(probe.frames[2] == 0, "no remote video before the grant"); }
  expect(probe.wait([&] { return client->video_permission_state() == VideoPermissionState::Denied; }),
         "unanswered request times out");
  client->request_video_permission();  // the tile's retry button, available to a co-host
  expect(probe.wait([&] { return client->video_permission_state() == VideoPermissionState::Granted; }), "retry is granted");
  expect(probe.wait([&] { return probe.frames[2] > 0; }), "remote video arrives after the grant");
  client->leave();
  client->set_events(nullptr); client->set_frame_sink(nullptr);
}
}  // namespace

int main() {
  policy();
  cohost_fake();
  if (failures) return 1;
  std::cout << "raw permission: host/co-host request policy and fake co-host retry passed\n";
}
