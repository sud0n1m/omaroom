#include "raw_permission.h"

namespace zc::detail {

const char* raw_gate_step_name(RawGateStep s) {
  switch (s) {
    case RawGateStep::Start: return "Start";
    case RawGateStep::Request: return "Request";
    case RawGateStep::Wait: return "Wait";
    case RawGateStep::Unavailable: return "Unavailable";
  }
  return "Unavailable";
}

namespace {
bool host_requestable(RawGate gate) { return gate == RawGate::WrongUsage || gate == RawGate::NoPermission; }
}

RawGateStep raw_gate_step(RawGate gate, bool host_role, bool may_request) {
  if (gate == RawGate::Success) return RawGateStep::Start;
  if (host_role && !host_requestable(gate)) return RawGateStep::Unavailable;
  return may_request ? RawGateStep::Request : RawGateStep::Wait;
}

bool host_should_auto_request(RawGate gate, bool host_role, bool already_attempted) {
  return host_role && !already_attempted && host_requestable(gate);
}

std::string host_raw_unavailable_reason(const std::string& sdk_errors) {
  return "The meeting owner's account does not allow local recording for host/co-host, "
         "so Zoom will not send remote video here (CanStartRawRecording " + sdk_errors + ").";
}

std::string host_raw_refused_reason(const std::string& gate_name) {
  return "Zoom refused remote video for host/co-host (CanStartRawRecording " + gate_name + ").";
}

RawRequestOutcome raw_request_outcome(bool request_ok, bool host_role,
                                      const std::string& gate_name,
                                      const std::string& request_error_name) {
  if (request_ok) return {VideoPermissionState::Requested, {}};
  if (host_role)
    return {VideoPermissionState::Unavailable,
            host_raw_unavailable_reason(gate_name + ", RequestLocalRecordingPrivilege " + request_error_name)};
  return {VideoPermissionState::Unavailable,
          "Zoom refused the video permission request (RequestLocalRecordingPrivilege " + request_error_name + ")."};
}

}  // namespace zc::detail
