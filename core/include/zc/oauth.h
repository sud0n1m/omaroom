#pragma once
#include "zc/auth.h"
#include <functional>
#include <mutex>
#include <stdexcept>

namespace zc {
struct PkcePair { std::string verifier, challenge; };
PkcePair make_pkce();
std::string pkce_challenge(const std::string& verifier);
std::string oauth_url_encode(const std::string& value);
std::string oauth_authorize_url(const std::string& client_id, const std::string& redirect_uri,
                                const std::string& state, const std::string& challenge);
// Validates callback path, unique query keys and constant-time state equality.
// Returns the code; throws a redacted error on rejection or malformed callbacks.
std::string oauth_callback_code(const std::string& request_target, const std::string& state);
struct OAuthUser { std::string id, display_name; std::string pmi = {}, personal_meeting_url = {}; };
struct MeetingSummary {
  std::string id, topic, start_time; // Local ISO-8601 with offset; empty for no fixed time.
  int duration_min = 0;
  std::string join_url, passcode;
  int type = 0;
};
enum class UpcomingMeetingsStatus { Ok, NeedsReconsent };
struct UpcomingMeetingsResult {
  UpcomingMeetingsStatus status = UpcomingMeetingsStatus::Ok;
  std::vector<MeetingSummary> meetings;
};
struct CreatedMeeting { std::string id, join_url, passcode; };
class OAuthNeedsReconsent : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};
// GET /meetings/{id}. status is Zoom's "waiting" or "started" (empty if absent).
struct OAuthMeeting { std::string host_id, status; bool owned = false; std::string join_url = {}, passcode = {}; };
struct OAuthOptions {
  std::filesystem::path token_path;  // Empty: ~/.config/omaroom/oauth.json (legacy zoom-client fallback)
  std::string redirect_uri = "http://127.0.0.1:47831/oauth/callback";
  int login_timeout_seconds = 300;
  std::function<void(const std::string&)> on_authorize_url = {};
  bool public_client = true;
  // Test clocks in seconds. Production elapsed time includes suspend.
  std::function<int64_t()> wall_seconds = {};
  std::function<int64_t()> boot_seconds = {};
};
// Offline test seam. Never log a request or response: they can contain secrets.
struct OAuthHttpRequest {
  std::string method, url, body, bearer, basic_id, basic_secret;
};
struct OAuthHttpResponse { long status = 0; std::string body; };
using OAuthTransport = std::function<OAuthHttpResponse(const OAuthHttpRequest&)>;
class OAuthClient {
 public:
  explicit OAuthClient(SdkCredentials credentials, OAuthOptions options = {}, OAuthTransport transport = {});
  // Explicit consent: opens xdg-open and listens only on loopback. No meeting join.
  void authorize();
  void refresh_if_needed(); // Token maintenance only: never fetches a ZAK or opens consent.
  OAuthUser get_me();
  std::string get_zak();
  // Local-recording join token for a meeting (scope meeting:read:local_recording_token
  // for own meetings, ...:admin for any meeting on the account). Throws on
  // HTTP errors, including a missing scope; callers fall back to a plain join.
  std::string get_local_recording_token(const std::string& meeting_number);
  // First page only (30); missing scope is a typed result, no automatic consent.
  UpcomingMeetingsResult list_upcoming_meetings();
  // Explicit mutation: callers must request creation, never retry transport errors.
  CreatedMeeting create_instant_meeting(const std::string& topic);
  OAuthMeeting get_meeting(const std::string& meeting_number);
  bool meeting_owned_by_me(const std::string& meeting_number);
 private:
  SdkCredentials credentials_;
  OAuthOptions options_;
  OAuthTransport transport_;
  std::mutex mutex_;
  struct Tokens { std::string access, refresh; int64_t expires_at = 0; };
  std::string observed_access_;
  int64_t observed_wall_ = 0, observed_boot_ = 0;
  Tokens valid_tokens(bool force = false); // mutex and file lock held
  int64_t wall_seconds() const;
  int64_t boot_seconds() const;
  Tokens read_tokens();
  void save_tokens(const Tokens& tokens);
  Tokens exchange(const std::string& body);
  OAuthHttpResponse api(const std::string& path, const std::string& method = "GET", const std::string& body = {});
};
}
