#include "zc/oauth.h"
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
namespace {
std::string fixture(const char* name) {
  std::ifstream f(std::filesystem::path(ZC_MEETING_FIXTURES)/name);
  if (!f) throw std::runtime_error("Missing fixture");
  std::ostringstream out; out << f.rdbuf(); return out.str();
}
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
template<class F> void rejects(F fn) { try { fn(); } catch (const std::exception&) { return; } throw std::runtime_error("Expected rejection"); }
}
int main() {
  try {
    require(zc::pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk")=="E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM","RFC 7636 PKCE vector mismatch");
    auto p=zc::make_pkce(), other=zc::make_pkce();
    require(p.verifier.size()==43 && p.challenge.size()==43 && p.verifier!=other.verifier,"PKCE entropy/encoding");
    require(zc::pkce_challenge(p.verifier)==p.challenge,"PKCE hash round trip");
    rejects([] { zc::pkce_challenge("too short"); });
    const auto url=zc::oauth_authorize_url("id&one","http://127.0.0.1:47831/oauth/callback","state+one","challenge/one");
    require(url=="https://zoom.us/oauth/authorize?response_type=code&client_id=id%26one&redirect_uri=http%3A%2F%2F127.0.0.1%3A47831%2Foauth%2Fcallback&scope=user%3Aread%3Azak%20meeting%3Aread%3Ameeting%20user%3Aread%3Auser%20meeting%3Aread%3Alist_meetings%20meeting%3Awrite%3Ameeting&state=state%2Bone&code_challenge=challenge%2Fone&code_challenge_method=S256","Authorize URL encoding");
    require(zc::oauth_callback_code("/oauth/callback?code=code%2Bone&state=right","right")=="code+one","Callback parsing");
    rejects([] { zc::oauth_callback_code("/oauth/callback?code=a&state=wrong","right"); });
    rejects([] { zc::oauth_callback_code("/oauth/callback?code=a&state=right&state=right","right"); });
    rejects([] { zc::oauth_callback_code("/oauth/callback?code=a%0D&state=right","right"); });
    rejects([] { zc::oauth_callback_code("/oauth/callback?error=access_denied&state=right","right"); });
    rejects([] { zc::oauth_callback_code("/other?code=a&state=right","right"); });
    const char* tmp=std::getenv("TMPDIR");
    std::string pattern=std::string(tmp && *tmp?tmp:"/tmp")+"/zc-oauth-test-XXXXXX";
    auto* dir=mkdtemp(pattern.data()); require(dir!=nullptr,"mkdtemp");
    const auto path=std::filesystem::path(dir)/"oauth.json";
    struct Remove { std::filesystem::path p; ~Remove() { std::filesystem::remove_all(p); } } cleanup{dir};
    { std::ofstream f(path); f << R"({"client_id":"dummy-id","access_token":"old-access","refresh_token":"old-refresh","expires_at":0})"; }
    chmod(path.c_str(),0600);
    int refreshes=0, gets=0; bool reject_once=false;
    zc::OAuthClient oauth({"dummy-id","dummy-secret"},{path,"http://127.0.0.1:47831/oauth/callback",1,{},false},[&](const zc::OAuthHttpRequest& r)->zc::OAuthHttpResponse {
      if (r.method=="POST") {
        require(r.url=="https://zoom.us/oauth/token" && r.basic_id=="dummy-id" && r.basic_secret=="dummy-secret","Confidential exchange auth");
        require(r.body==std::string("grant_type=refresh_token&refresh_token=")+(refreshes?"new-refresh":"old-refresh")+"&client_id=dummy-id","Refresh token rotation");
        ++refreshes;
        return {200,R"({"access_token":"new-access","refresh_token":"new-refresh","expires_in":3600,"token_type":"bearer"})"};
      }
      require(r.bearer=="new-access","REST bearer"); ++gets;
      if (reject_once) { reject_once=false; return {401,"never log this response"}; }
      if (r.url=="https://api.zoom.us/v2/users/me") return {200,R"({"id":"user-id","display_name":"Test User"})"};
      if (r.url=="https://api.zoom.us/v2/users/me/zak") return {200,R"({"token":"dummy-zak"})"};
      if (r.url=="https://api.zoom.us/v2/meetings/123") return {200,R"({"host_id":"user-id","status":"started"})"};
      if (r.url=="https://api.zoom.us/v2/meetings/456") return {200,R"({"host_id":"someone-else"})"};
      if (r.url=="https://api.zoom.us/v2/meetings/456/jointoken/local_recording") return {200,R"({"token":"dummy-recording-token","expire_in":120})"};
      if (r.url=="https://api.zoom.us/v2/meetings/789/jointoken/local_recording") return {400,R"({"code":4711,"message":"Invalid access token, does not contain scopes:[meeting:read:local_recording_token]."})"};
      throw std::runtime_error("Unexpected HTTP path");
    });
    const auto me=oauth.get_me(); require(me.id=="user-id" && me.display_name=="Test User","Profile");
    require(oauth.get_zak()=="dummy-zak","ZAK");
    require(oauth.meeting_owned_by_me("123") && !oauth.meeting_owned_by_me("456"),"Ownership");
    require(oauth.get_local_recording_token("456")=="dummy-recording-token","Local recording join token");
    rejects([&] { oauth.get_local_recording_token("789"); });  // missing scope: caller falls back
    rejects([&] { oauth.get_local_recording_token("456/../me"); });
    const auto running=oauth.get_meeting("123"), foreign=oauth.get_meeting("456");
    require(running.owned && running.status=="started" && !foreign.owned && foreign.status.empty() && foreign.host_id=="someone-else","Meeting status");
    require(refreshes==1,"Unexpired cache must not refresh");
    reject_once=true; oauth.get_me(); require(refreshes==2,"401 should refresh once");
    rejects([&] { oauth.meeting_owned_by_me("123/../me"); });
    { std::ofstream f(path); f << R"({"client_id":"public-id","access_token":"old-access","refresh_token":"public-refresh","expires_at":0})"; }
    int public_refreshes=0;
    zc::OAuthClient public_oauth({"sdk-id","sdk-secret","public-id"},{path},[&](const zc::OAuthHttpRequest& r)->zc::OAuthHttpResponse {
      if (r.method=="POST") {
        require(r.basic_id.empty() && r.basic_secret.empty() && r.bearer.empty(),"Public OAuth must not send Basic credentials");
        require(r.body=="grant_type=refresh_token&refresh_token=public-refresh&client_id=public-id","Public refresh client id");
        ++public_refreshes; return {200,R"({"access_token":"public-access","refresh_token":"public-rotated","expires_in":3600,"token_type":"bearer"})"};
      }
      require(r.bearer=="public-access","Public REST bearer"); return {200,R"({"id":"public-user","display_name":"Public User"})"};
    });
    require(public_oauth.get_me().id=="public-user" && public_refreshes==1,"Public OAuth identity and refresh");
    { std::ofstream f(path); f << R"({"client_id":"dummy-id","access_token":"new-access","refresh_token":"new-refresh","expires_at":4000000000})"; }
    struct stat st{}; require(stat(path.c_str(),&st)==0 && (st.st_mode&0777)==0600,"Token store permissions");
    chmod(path.c_str(),0644); rejects([&] { oauth.get_me(); }); chmod(path.c_str(),0600);
    zc::OAuthClient failure({"dummy-id","dummy-secret"},{path,"http://127.0.0.1:47831/oauth/callback",1},[](const auto&) { return zc::OAuthHttpResponse{403,R"({"code":4711,"message":"Scope missing; new-access new-refresh dummy-secret"})"}; });
    try { failure.get_me(); throw std::logic_error("No HTTP rejection"); }
    catch (const std::runtime_error& e) { const std::string message=e.what();
      require(message.find("Zoom code=4711")!=message.npos && message.find("Scope missing")!=message.npos,"Missing Zoom error detail");
      require(message.find("new-access")==message.npos && message.find("new-refresh")==message.npos && message.find("dummy-secret")==message.npos,"Error leaks tokens"); }
    setenv("TZ","America/Los_Angeles",1); tzset();
    bool missing_scope=false, invalid=false; int creates=0;
    zc::OAuthClient meetings({"dummy-id","dummy-secret"},{path},[&](const zc::OAuthHttpRequest& r)->zc::OAuthHttpResponse {
      require(r.bearer=="new-access" && r.basic_secret.empty(),"REST authorization");
      if (r.method=="POST") {
        require(r.url=="https://api.zoom.us/v2/users/me/meetings","Create path");
        require(r.body.find("\"type\":1")!=r.body.npos && r.body.find("\"waiting_room\":true")!=r.body.npos &&
          r.body.find("\"join_before_host\":false")!=r.body.npos && r.body.find("\"use_pmi\":false")!=r.body.npos &&
          r.body.find("Instant \\\"quoted\\\"")!=r.body.npos,"Create JSON/settings/escaping");
        ++creates; return {201,fixture("created.json")};
      }
      require(r.method=="GET","Read-only method");
      if (r.url=="https://api.zoom.us/v2/users/me") return {200,fixture("me.json")};
      if (r.url=="https://api.zoom.us/v2/meetings/98765432101") return {200,fixture("created.json")};
      require(r.url=="https://api.zoom.us/v2/users/me/meetings?type=upcoming&page_size=30","List endpoint");
      if (missing_scope) return {400,fixture("scope.json")};
      if (invalid) return {200,R"({"meetings":[{"id":1.5,"type":2}]})"};
      return {200,fixture("upcoming.json")};
    });
    const auto profile=meetings.get_me();
    require(profile.pmi=="12345678901" && profile.display_name=="Test User" && !profile.personal_meeting_url.empty(),"PMI profile");
    const auto list=meetings.list_upcoming_meetings();
    require(list.status==zc::UpcomingMeetingsStatus::Ok && list.meetings.size()==3,"List result");
    const auto& first=list.meetings.front();
    require(first.id=="98765432101" && first.topic=="Design review" && first.duration_min==45 && first.type==2 &&
      first.start_time=="2026-09-26T11:30:00-07:00" && first.passcode=="fixture","List fields/local summer time");
    require(list.meetings[1].start_time.empty() && list.meetings[1].passcode.empty() && list.meetings[1].duration_min==0 &&
      list.meetings[2].start_time=="2026-12-26T10:30:00-08:00","Optional fields/local winter time");
    const auto created=meetings.create_instant_meeting("Instant \"quoted\"");
    const auto detail=meetings.get_meeting(created.id);
    require(creates==1 && created.id==first.id && created.join_url==first.join_url && created.passcode==first.passcode &&
      detail.owned && detail.join_url==created.join_url && detail.passcode==created.passcode,"Create and copy-link fields");
    missing_scope=true;
    const auto scope=meetings.list_upcoming_meetings();
    require(scope.status==zc::UpcomingMeetingsStatus::NeedsReconsent && scope.meetings.empty(),"Typed re-consent");
    missing_scope=false; invalid=true; rejects([&] { meetings.list_upcoming_meetings(); });
    zc::OAuthClient insufficient({"dummy-id","dummy-secret"},{path},[](const auto&) {
      return zc::OAuthHttpResponse{403,R"({"error":"insufficient_scope"})"};
    });
    require(insufficient.list_upcoming_meetings().status==zc::UpcomingMeetingsStatus::NeedsReconsent,"OAuth insufficient_scope");
    zc::OAuthClient unavailable({"dummy-id","dummy-secret"},{path},[](const auto&) { return zc::OAuthHttpResponse{503,"unavailable"}; });
    rejects([&] { unavailable.list_upcoming_meetings(); });
    std::cout << "OAuth: RFC PKCE, URL/scopes, callback/state rejection, refresh rotation, 401 retry, 0600 cache, ZAK/profile/ownership and redaction passed (" << gets << " mock GETs)\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
