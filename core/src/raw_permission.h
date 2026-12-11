// Raw-recording (remote video) permission policy, SDK-free so ZoomClient, the
// fake client and the unit tests share it.
// See docs/DECISIONS.md (raw video permission for hosts of non-owned meetings).
#pragma once
#include "zc/client.h"
#include <cstdint>
#include <string>

namespace zc::detail {

// CanStartRawRecording's result, reduced to what the policy needs.
enum class RawGate : uint8_t { Success, NoPermission, WrongUsage, Other };
// What start_raw does with a gate result.
enum class RawGateStep : uint8_t { Start, Request, Wait, Unavailable };

const char* raw_gate_step_name(RawGateStep s);

// Participants request the host's local-recording privilege on any refusal.
// Hosts and co-hosts in a meeting the signed-in account does not own get
// WRONG_USAGE (or NO_PERMISSION); they request too instead of waiting forever.
// Any other refusal for a host/co-host is terminal. `may_request` is false
// for passive re-checks, which only wait.
RawGateStep raw_gate_step(RawGate gate, bool host_role, bool may_request);

// A host/co-host requests once per role gain without a click: before this,
// hosts were never offered the request button.
bool host_should_auto_request(RawGate gate, bool host_role, bool already_attempted);

// State after RequestLocalRecordingPrivilege. `reason` explains Unavailable
// (empty otherwise); gate/request names are SDKError names for the log.
struct RawRequestOutcome {
  VideoPermissionState state = VideoPermissionState::Unavailable;
  std::string reason;
};
RawRequestOutcome raw_request_outcome(bool request_ok, bool host_role,
                                      const std::string& gate_name,
                                      const std::string& request_error_name);
// Shown when a host/co-host request was refused after WRONG_USAGE/NO_PERMISSION.
std::string host_raw_unavailable_reason(const std::string& sdk_errors);
// Shown when a host/co-host gate refusal is not requestable (RawGateStep::Unavailable).
std::string host_raw_refused_reason(const std::string& gate_name);

}  // namespace zc::detail
