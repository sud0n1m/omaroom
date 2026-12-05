#include "zc/join_plan.h"

namespace zc {
JoinRoute choose_join_route(bool owned, const std::string& status) {
  if (!owned) return JoinRoute::Join;
  return status == "started" ? JoinRoute::JoinAsOwner : JoinRoute::StartAsHost;
}
bool retry_as_owner_join(JoinRoute route, bool already_retried, bool reached_meeting) {
  return route == JoinRoute::StartAsHost && !already_retried && !reached_meeting;
}
const char* join_route_name(JoinRoute route) {
  switch (route) {
    case JoinRoute::Join: return "join";
    case JoinRoute::StartAsHost: return "start-as-host";
    case JoinRoute::JoinAsOwner: return "join-as-owner";
  }
  return "join";
}
}  // namespace zc
