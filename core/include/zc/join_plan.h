// How Omaroom enters a meeting; shared by the UI and zc-spike --host so both
// take the same route. SDK- and Qt-free.
#pragma once
#include <cstdint>
#include <string>

namespace zc {

enum class JoinRoute : uint8_t {
  Join,         // non-owner join: fresh ZAK when signed in, SDK JWT role 0
  StartAsHost,  // owned and not running: fresh ZAK, Client::start_meeting
  JoinAsOwner,  // owned and already started: fresh ZAK, join with meeting_owned
};

// `owned` and `status` come from the Meetings API (OAuthClient::get_meeting),
// read immediately before joining. Unknown or empty status starts as host.
JoinRoute choose_join_route(bool owned, const std::string& status);

// Start can fail when the meeting is already running elsewhere. Retry once as an
// owner join (with a new ZAK) if Start failed before ever reaching InMeeting.
bool retry_as_owner_join(JoinRoute route, bool already_retried, bool reached_meeting);

// "join", "start-as-host" or "join-as-owner", for logs.
const char* join_route_name(JoinRoute route);

}  // namespace zc
