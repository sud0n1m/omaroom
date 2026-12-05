#include "connect_watchdog.h"
#include "zc/join_plan.h"
#include <iostream>

namespace {
int failures = 0;
void expect(bool ok, const std::string& what) { if (!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; } }
void expect_eq(const std::string& got, const std::string& want) {
  expect(got == want, "got \"" + got + "\" want \"" + want + "\"");
}
void join_routes() {
  using zc::JoinRoute;
  expect(zc::choose_join_route(false, "waiting") == JoinRoute::Join, "not owned, waiting: non-owner join");
  expect(zc::choose_join_route(false, "started") == JoinRoute::Join, "not owned, started: non-owner join");
  expect(zc::choose_join_route(false, "") == JoinRoute::Join, "unknown status never claims ownership (with or without ZAK)");
  expect(zc::choose_join_route(true, "waiting") == JoinRoute::StartAsHost, "owned, waiting: start");
  expect(zc::choose_join_route(true, "") == JoinRoute::StartAsHost, "owned, status absent: start");
  expect(zc::choose_join_route(true, "started") == JoinRoute::JoinAsOwner, "owned, started: owner join");
  expect(zc::retry_as_owner_join(JoinRoute::StartAsHost, false, false), "start failed early: retry");
  expect(!zc::retry_as_owner_join(JoinRoute::StartAsHost, true, false), "retry only once");
  expect(!zc::retry_as_owner_join(JoinRoute::StartAsHost, false, true), "no retry after InMeeting");
  expect(!zc::retry_as_owner_join(JoinRoute::JoinAsOwner, false, false), "owner join failure: no retry");
  expect(!zc::retry_as_owner_join(JoinRoute::Join, false, false), "non-owner join failure: no retry");
  expect_eq(zc::join_route_name(JoinRoute::Join), "join");
  expect_eq(zc::join_route_name(JoinRoute::StartAsHost), "start-as-host");
  expect_eq(zc::join_route_name(JoinRoute::JoinAsOwner), "join-as-owner");
}
void watchdog() {
  using zc::detail::ConnectWatchdog; using std::chrono::seconds;
  const auto t0 = ConnectWatchdog::Clock::now();
  ConnectWatchdog off; off.start(t0, seconds(0));
  expect(!off.active() && !off.expired(t0 + seconds(3600)), "zero limit disables");
  ConnectWatchdog w; w.start(t0, seconds(30));
  expect(!w.expired(t0 + seconds(29)), "not expired before the limit");
  expect(w.expired(t0 + seconds(30)), "expired at the limit");
  expect_eq(w.message(), "Timed out after 30 s waiting for InitSDK; last SDK call none");
  w.record(t0 + seconds(1), "SDKAuth", 0, "SDKERR_SUCCESS");
  w.waiting_for(t0 + seconds(1), "onAuthenticationReturn");
  expect(!w.expired(t0 + seconds(30)), "progress restarts the clock");
  expect(w.expired(t0 + seconds(31)), "silent phase expires");
  expect_eq(w.message(), "Timed out after 30 s waiting for onAuthenticationReturn; last SDK call SDKAuth SDKError=0 (SDKERR_SUCCESS)");
  w.record(t0 + seconds(2), "Start", 3, "SDKERR_WRONG_USAGE");
  expect_eq(w.message(), "Timed out after 30 s waiting for onAuthenticationReturn; last SDK call Start SDKError=3 (SDKERR_WRONG_USAGE)");
  w.stop();
  expect(!w.expired(t0 + seconds(3600)), "stopped never expires");
  w.record(t0 + seconds(3), "Late", 1, "");
  expect(!w.active(), "record does not restart a stopped watchdog");
}
}  // namespace

int main() {
  join_routes();
  watchdog();
  if (failures) return 1;
  std::cout << "join plan and connect watchdog tests passed\n";
  return 0;
}
