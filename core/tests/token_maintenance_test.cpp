#include "zc/oauth.h"
#include <cassert>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
int main() {
  char pattern[]="/tmp/zc-token-maintenance-XXXXXX";
  const auto dir=mkdtemp(pattern); assert(dir);
  const auto path=std::filesystem::path(dir)/"oauth.json";
  { std::ofstream f(path); f << R"({"client_id":"id","access_token":"expired","refresh_token":"refresh-secret","expires_at":0})"; }
  chmod(path.c_str(),0600);
  int64_t wall=10000, boot=100; int posts=0, gets=0; bool revoked=false, unauthorized=false;
  zc::OAuthOptions options; options.token_path=path;
  options.wall_seconds=[&] { return wall; }; options.boot_seconds=[&] { return boot; };
  zc::OAuthClient client({"id","secret"},options,[&](const auto& r)->zc::OAuthHttpResponse {
    if (r.method=="POST") {
      ++posts;
      if (revoked) return {400,R"({"error":"invalid_grant","reason":"refresh-secret revoked"})"};
      return {200,R"({"access_token":"fresh","refresh_token":"refresh-secret","expires_in":3600,"token_type":"bearer"})"};
    }
    assert(r.url=="https://api.zoom.us/v2/users/me"); ++gets;
    if (unauthorized) { unauthorized=false; return {401,""}; }
    return {200,R"({"id":"me"})"};
  });
  client.refresh_if_needed(); assert(posts==1 && gets==0);
  wall+=30; boot+=30; client.refresh_if_needed(); assert(posts==1);
  wall+=4000; boot+=4000; client.refresh_if_needed(); assert(posts==2); // suspend
  wall-=3600; boot+=30; client.refresh_if_needed(); assert(posts==3); // clock back
  wall+=7200; boot+=30; client.refresh_if_needed(); assert(posts==4); // clock forward
  unauthorized=true; client.get_me(); assert(posts==5 && gets==2);
  wall+=4000; boot+=4000; revoked=true;
  bool failed=false;
  try { client.refresh_if_needed(); } catch (const std::exception& e) {
    failed=true; assert(std::string(e.what()).find("refresh-secret")==std::string::npos);
  }
  assert(failed && posts==6);
  std::filesystem::remove_all(dir);
}
