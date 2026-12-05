#include "zc/product_compat.h"
#include "zc/oauth.h"
#include <picojson.h>
#include <curl/curl.h>
#include <cstdlib>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <fcntl.h>
#include <map>
#include <iostream>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <spawn.h>
#include <stdexcept>
#include <thread>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

namespace zc {
namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t max_body = 2*1024*1024;
struct FD {
  int value;
  explicit FD(int fd) : value(fd) {}
  ~FD() { if (value>=0) close(value); }
  FD(const FD&)=delete; FD& operator=(const FD&)=delete;
};
int64_t now_seconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string b64(const unsigned char* data,size_t count) {
  std::string value(4*((count+2)/3),'\0');
  EVP_EncodeBlock(reinterpret_cast<unsigned char*>(value.data()),data,static_cast<int>(count));
  while (!value.empty() && value.back()=='=') value.pop_back();
  std::replace(value.begin(),value.end(),'+','-'); std::replace(value.begin(),value.end(),'/','_');
  return value;
}
std::string random_string() {
  std::array<unsigned char,32> bytes{};
  if (RAND_bytes(bytes.data(),bytes.size())!=1) throw std::runtime_error("OAuth secure random generation failed");
  return b64(bytes.data(),bytes.size());
}
picojson::object parse(const std::string& body) {
  picojson::value value;
  if (!picojson::parse(value,body).empty() || !value.is<picojson::object>()) throw std::runtime_error("Malformed OAuth JSON response");
  return value.get<picojson::object>();
}
std::string field(const picojson::object& object,const char* key,bool required=true) {
  auto it=object.find(key);
  if (it==object.end() || !it->second.is<std::string>()) {
    if (!required) return {};
    throw std::runtime_error("Required OAuth response field is missing");
  }
  auto result=it->second.get<std::string>();
  if (required && result.empty()) throw std::runtime_error("Required OAuth response field is empty");
  return result;
}
int64_t number(const picojson::object& object,const char* key) {
  auto it=object.find(key);
  if (it==object.end() || !it->second.is<double>()) throw std::runtime_error("Invalid OAuth expiration");
  double value=it->second.get<double>();
  if (!std::isfinite(value) || value<0 || value>1e12 || std::floor(value)!=value) throw std::runtime_error("Invalid OAuth expiration");
  return static_cast<int64_t>(value);
}
std::string meeting_id(const picojson::object& object,const char* key,bool required=true) {
  auto it=object.find(key);
  if (it==object.end() || it->second.is<picojson::null>()) {
    if (!required) return {};
    throw std::runtime_error("Missing meeting ID");
  }
  if (it->second.is<double>()) return std::to_string(number(object,key));
  auto id=field(object,key);
  if (id.size()>20 || id.find_first_not_of("0123456789")!=id.npos) throw std::runtime_error("Invalid meeting ID");
  return id;
}
std::string local_time(const std::string& iso) {
  if (iso.empty()) return {};
  std::tm tm{};
  std::istringstream input(iso);
  input >> std::get_time(&tm,"%Y-%m-%dT%H:%M:%S");
  if (input.fail()) throw std::runtime_error("Invalid meeting start time");
  // Zoom returns UTC. Also accept explicit RFC3339 offsets and fractional seconds.
  if (input.peek()=='.') { input.get(); while (std::isdigit(input.peek())) input.get(); }
  int offset=0;
  char zone=0; input.get(zone);
  if (zone=='+' || zone=='-') {
    std::string rest; std::getline(input,rest);
    if (rest.size()!=5 || rest[2]!=':' || rest.find_first_not_of("0123456789:")!=rest.npos)
      throw std::runtime_error("Invalid meeting time offset");
    int hour=std::stoi(rest.substr(0,2)), minute=std::stoi(rest.substr(3,2));
    if (hour>23 || minute>59) throw std::runtime_error("Invalid meeting time offset");
    offset=(hour*60+minute)*60*(zone=='+'?1:-1);
  } else if (zone!='Z' || input.peek()!=std::char_traits<char>::eof()) throw std::runtime_error("Meeting time must include timezone");
  auto stamp=timegm(&tm)-offset;
  std::tm local{};
  if (!localtime_r(&stamp,&local)) throw std::runtime_error("Invalid local meeting time");
  char output[64];
  if (!std::strftime(output,sizeof(output),"%Y-%m-%dT%H:%M:%S%z",&local)) throw std::runtime_error("Cannot format meeting time");
  std::string result=output; result.insert(result.size()-2,":"); return result;
}
void check_status(const OAuthHttpResponse& response,const char* action,const std::vector<std::string>& secrets) {
  if (response.status>=200 && response.status<300) return;
  std::string details;
  bool needs_reconsent=false;
  try {
    const auto object=parse(response.body);
    if (auto it=object.find("code"); it!=object.end() && it->second.is<double>()) {
      const auto code=it->second.get<double>();
      needs_reconsent=code==4711;
      if (std::isfinite(code) && std::abs(code)<1e12 && std::floor(code)==code)
        details+="; Zoom code="+std::to_string(static_cast<int64_t>(code));
    }
    auto message=field(object,"message",false);
    std::string lower=message;
    std::transform(lower.begin(),lower.end(),lower.begin(),[](unsigned char c) { return std::tolower(c); });
    needs_reconsent=needs_reconsent || field(object,"error",false)=="insufficient_scope" ||
      lower.find("insufficient scope")!=lower.npos || lower.find("does not contain scopes")!=lower.npos;
    for (const auto& secret:secrets) {
      if (secret.empty()) continue;
      size_t pos=0;
      while ((pos=message.find(secret,pos))!=message.npos) { message.replace(pos,secret.size(),"[redacted]"); pos+=10; }
    }
    for (char& c:message) if (static_cast<unsigned char>(c)<32 || c==127) c=' ';
    if (!message.empty()) details+="; "+message.substr(0,512);
  } catch (const std::exception&) { /* Non-JSON errors expose only HTTP status. */ }
  const auto message=std::string(action)+" failed (HTTP "+std::to_string(response.status)+")"+details;
  if (needs_reconsent) throw OAuthNeedsReconsent(message);
  throw std::runtime_error(message);
}
size_t receive_body(char* data,size_t size,size_t count,void* target) {
  auto& body=*static_cast<std::string*>(target);
  if (size && count>max_body/size) return 0;
  const auto bytes=size*count;
  if (bytes>max_body-body.size()) return 0;
  try { body.append(data,bytes); } catch (...) { return 0; }
  return bytes;
}
OAuthTransport curl_transport() {
  static const auto init=curl_global_init(CURL_GLOBAL_DEFAULT);
  if (init!=CURLE_OK) throw std::runtime_error("OAuth HTTP initialization failed");
  auto curl=std::shared_ptr<CURL>(curl_easy_init(),curl_easy_cleanup);
  if (!curl) throw std::runtime_error("OAuth HTTP allocation failed");
  return [curl](const OAuthHttpRequest& request) {
  // Reset options (including auth/body pointers), retaining connections/DNS/TLS.
  curl_easy_reset(curl.get());
  OAuthHttpResponse response;
  curl_easy_setopt(curl.get(),CURLOPT_URL,request.url.c_str());
  curl_easy_setopt(curl.get(),CURLOPT_PROTOCOLS_STR,"https");
  curl_easy_setopt(curl.get(),CURLOPT_FOLLOWLOCATION,0L);
  curl_easy_setopt(curl.get(),CURLOPT_SSL_VERIFYPEER,1L);
  curl_easy_setopt(curl.get(),CURLOPT_SSL_VERIFYHOST,2L);
  curl_easy_setopt(curl.get(),CURLOPT_CONNECTTIMEOUT,10L);
  curl_easy_setopt(curl.get(),CURLOPT_TIMEOUT,30L);
  curl_easy_setopt(curl.get(),CURLOPT_NOSIGNAL,1L);
  curl_easy_setopt(curl.get(),CURLOPT_HTTP_VERSION,CURL_HTTP_VERSION_2TLS);
  curl_easy_setopt(curl.get(),CURLOPT_USERAGENT,"Omaroom/0.1");
  curl_easy_setopt(curl.get(),CURLOPT_WRITEFUNCTION,receive_body);
  curl_easy_setopt(curl.get(),CURLOPT_WRITEDATA,&response.body);
  curl_slist* raw_headers=nullptr;
  raw_headers=curl_slist_append(raw_headers,"Accept: application/json");
  if (request.method=="POST") {
    raw_headers=curl_slist_append(raw_headers,request.bearer.empty()?"Content-Type: application/x-www-form-urlencoded":"Content-Type: application/json");
    curl_easy_setopt(curl.get(),CURLOPT_POST,1L);
    curl_easy_setopt(curl.get(),CURLOPT_POSTFIELDS,request.body.c_str());
    curl_easy_setopt(curl.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(request.body.size()));
  }
  if (!request.bearer.empty()) {
    const auto header="Authorization: Bearer "+request.bearer;
    raw_headers=curl_slist_append(raw_headers,header.c_str());
  }
  std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> headers(raw_headers,curl_slist_free_all);
  curl_easy_setopt(curl.get(),CURLOPT_HTTPHEADER,headers.get());
  if (!request.basic_id.empty()) {
    curl_easy_setopt(curl.get(),CURLOPT_HTTPAUTH,CURLAUTH_BASIC);
    curl_easy_setopt(curl.get(),CURLOPT_USERNAME,request.basic_id.c_str());
    curl_easy_setopt(curl.get(),CURLOPT_PASSWORD,request.basic_secret.c_str());
  }
  auto result=curl_easy_perform(curl.get());
  if (std::getenv("ZC_HTTP_TIMINGS")) {
    double dns=0, connect=0, tls=0, first=0, total=0;
    long connections=0, version=0;
    curl_easy_getinfo(curl.get(),CURLINFO_NAMELOOKUP_TIME,&dns);
    curl_easy_getinfo(curl.get(),CURLINFO_CONNECT_TIME,&connect);
    curl_easy_getinfo(curl.get(),CURLINFO_APPCONNECT_TIME,&tls);
    curl_easy_getinfo(curl.get(),CURLINFO_STARTTRANSFER_TIME,&first);
    curl_easy_getinfo(curl.get(),CURLINFO_TOTAL_TIME,&total);
    curl_easy_getinfo(curl.get(),CURLINFO_NUM_CONNECTS,&connections);
    curl_easy_getinfo(curl.get(),CURLINFO_HTTP_VERSION,&version);
    const char* kind=request.url.find("/users/me/meetings?")!=std::string::npos?"list":
      request.url.ends_with("/users/me")?"profile":request.url.find("/meetings/")!=std::string::npos?"detail":"other";
    std::cerr << "[OAuth timing] kind=" << kind << " dns_ms=" << dns*1000
      << " connect_ms=" << connect*1000 << " tls_ms=" << tls*1000
      << " first_byte_ms=" << first*1000 << " total_ms=" << total*1000
      << " new_connections=" << connections << " http_version=" << version
      << " curl_code=" << static_cast<int>(result) << '\n';
  }
  if (result!=CURLE_OK) throw std::runtime_error("OAuth HTTPS request failed (curl code "+std::to_string(static_cast<int>(result))+")");
  curl_easy_getinfo(curl.get(),CURLINFO_RESPONSE_CODE,&response.status);
  return response;
  };
}
void prepare_directory(const std::filesystem::path& path) {
  std::filesystem::create_directories(path.parent_path());
  if (chmod(path.parent_path().c_str(),0700)!=0) throw std::runtime_error("Cannot secure OAuth directory");
}
struct FileLock {
  FD fd;
  explicit FileLock(const std::filesystem::path& path) : fd(open((path.string()+".lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600)) {
    if (fd.value<0 || flock(fd.value,LOCK_EX)!=0) throw std::runtime_error("Cannot lock OAuth token store");
  }
};
void write_all(int fd,const std::string& data) {
  size_t offset=0;
  while (offset<data.size()) {
    auto n=write(fd,data.data()+offset,data.size()-offset);
    if (n<0 && errno==EINTR) continue;
    if (n<=0) throw std::runtime_error("Cannot write OAuth token store");
    offset+=static_cast<size_t>(n);
  }
}
std::string decode(const std::string& value) {
  auto hex=[](char c) { if (c>='0' && c<='9') return c-'0'; if (c>='A' && c<='F') return c-'A'+10; if (c>='a' && c<='f') return c-'a'+10; return -1; };
  std::string out;
  for (size_t i=0;i<value.size();++i) {
    char c=value[i];
    if (c=='%') {
      if (i+2>=value.size() || hex(value[i+1])<0 || hex(value[i+2])<0) throw std::runtime_error("Invalid OAuth callback encoding");
      c=static_cast<char>(hex(value[i+1])*16+hex(value[i+2])); i+=2;
    } else if (c=='+') c=' ';
    if (static_cast<unsigned char>(c)<32 || c==127) throw std::runtime_error("Invalid OAuth callback character");
    out+=c;
  }
  return out;
}
void browser(const std::string& url) {
  pid_t pid;
  char command[]="xdg-open";
  char* argv[]={command,const_cast<char*>(url.c_str()),nullptr};
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,"/dev/null",O_WRONLY,0);
  posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
  const int rc=posix_spawnp(&pid,command,&actions,nullptr,argv,environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc!=0) throw std::runtime_error("Cannot launch OAuth browser with xdg-open");
  std::thread([pid] {
    int status=0; pid_t result;
    do { result=waitpid(pid,&status,0); } while (result<0 && errno==EINTR);
    if (result<0 || !WIFEXITED(status) || WEXITSTATUS(status)!=0)
      std::cerr << "OAuth browser launch failed; open the authorization URL printed above\n";
  }).detach();
}
}
std::string oauth_url_encode(const std::string& value) {
  constexpr char hex[]="0123456789ABCDEF";
  std::string out;
  for (unsigned char c:value) {
    if ((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~') out+=c;
    else { out+='%'; out+=hex[c>>4]; out+=hex[c&15]; }
  }
  return out;
}
std::string pkce_challenge(const std::string& verifier) {
  if (verifier.size()<43 || verifier.size()>128 || verifier.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~")!=std::string::npos)
    throw std::invalid_argument("Invalid PKCE verifier");
  std::array<unsigned char,EVP_MAX_MD_SIZE> digest{}; unsigned int length=0;
  if (EVP_Digest(verifier.data(),verifier.size(),digest.data(),&length,EVP_sha256(),nullptr)!=1) throw std::runtime_error("PKCE hashing failed");
  return b64(digest.data(),length);
}
PkcePair make_pkce() { auto verifier=random_string(); return {verifier,pkce_challenge(verifier)}; }
namespace {
// Scopes added in the Marketplace app later (e.g. meeting:read:local_recording_token
// or its :admin form) are requested only when listed here, so a sign-in never
// asks for a scope the app does not have. Space separated.
std::string extra_scopes() {
  const char* value=std::getenv("OMAROOM_OAUTH_EXTRA_SCOPES");
  std::string out;
  if (!value) return out;
  std::string scope;
  for (const char* c=value;;++c) {
    if (*c && *c!=' ' && *c!=',') { if (std::isalnum(static_cast<unsigned char>(*c)) || *c==':' || *c=='_') scope+=*c; continue; }
    if (!scope.empty()) out+=" "+scope;
    scope.clear();
    if (!*c) break;
  }
  return out;
}
}  // namespace
std::string oauth_authorize_url(const std::string& id,const std::string& redirect,const std::string& state,const std::string& challenge) {
  return "https://zoom.us/oauth/authorize?response_type=code&client_id="+oauth_url_encode(id)+"&redirect_uri="+oauth_url_encode(redirect)
    +"&scope="+oauth_url_encode(std::string("user:read:zak meeting:read:meeting user:read:user meeting:read:list_meetings meeting:write:meeting")+extra_scopes())+"&state="+oauth_url_encode(state)+"&code_challenge="+oauth_url_encode(challenge)+"&code_challenge_method=S256";
}
std::string oauth_callback_code(const std::string& target,const std::string& state) {
  if (!target.starts_with("/oauth/callback?")) throw std::runtime_error("Unexpected OAuth callback path");
  std::map<std::string,std::string> query;
  size_t pos=target.find('?')+1;
  while (pos<=target.size()) {
    const auto end=target.find('&',pos); const auto pair=target.substr(pos,end==target.npos?target.npos:end-pos);
    const auto eq=pair.find('=');
    if (eq==pair.npos || !query.emplace(decode(pair.substr(0,eq)),decode(pair.substr(eq+1))).second) throw std::runtime_error("Malformed OAuth callback query");
    if (end==target.npos) break;
    pos=end+1;
  }
  const auto it=query.find("state");
  if (state.empty() || it==query.end() || it->second.size()!=state.size() || CRYPTO_memcmp(it->second.data(),state.data(),state.size())!=0)
    throw std::runtime_error("OAuth state mismatch");
  if (query.contains("error")) throw std::runtime_error("Zoom authorization denied or app configuration rejected");
  auto code=query.find("code");
  if (code==query.end() || code->second.empty()) throw std::runtime_error("OAuth code missing");
  return code->second;
}
OAuthClient::OAuthClient(SdkCredentials c,OAuthOptions o,OAuthTransport transport)
    : credentials_(std::move(c)), options_(std::move(o)), transport_(transport?std::move(transport):curl_transport()) {
  if (!credentials_.oauth_client_id.empty()) credentials_.client_id=credentials_.oauth_client_id;
  if (credentials_.client_id.empty() || (!options_.public_client && credentials_.client_secret.empty())) throw std::invalid_argument("OAuth credentials are missing");
  if (options_.token_path.empty()) {
    const auto* home=std::getenv("HOME");
    if (!home || !*home) throw std::runtime_error("HOME unavailable for OAuth token store");
    options_.token_path=zc::product_config(home, "oauth.json");
  }
  if (options_.redirect_uri!="http://localhost:47831/oauth/callback" && options_.redirect_uri!="http://127.0.0.1:47831/oauth/callback")
    throw std::invalid_argument("OAuth redirect must use localhost or 127.0.0.1 on port 47831 at /oauth/callback");
}
OAuthClient::Tokens OAuthClient::read_tokens() {
  FD fd(open(options_.token_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
  if (fd.value<0) throw std::runtime_error("OAuth login required; run zc-spike --zak-login");
  struct stat st{};
  if (fstat(fd.value,&st)!=0 || !S_ISREG(st.st_mode) || st.st_uid!=geteuid() || (st.st_mode&077)!=0 || st.st_size<0 || st.st_size>static_cast<off_t>(max_body))
    throw std::runtime_error("OAuth token store must be an owned regular file with mode 0600");
  std::string body; std::array<char,4096> buffer{};
  for (;;) {
    auto n=read(fd.value,buffer.data(),buffer.size());
    if (n<0 && errno==EINTR) continue;
    if (n<0) throw std::runtime_error("Cannot read OAuth token store");
    if (!n) break;
    body.append(buffer.data(),static_cast<size_t>(n));
    if (body.size()>max_body) throw std::runtime_error("OAuth token store too large");
  }
  const auto object=parse(body);
  if (field(object,"client_id")!=credentials_.client_id) throw std::runtime_error("OAuth token store belongs to another app; authorize again");
  return {field(object,"access_token"),field(object,"refresh_token"),number(object,"expires_at")};
}
void OAuthClient::save_tokens(const Tokens& tokens) {
  picojson::object o;
  o["client_id"]=picojson::value(credentials_.client_id); o["access_token"]=picojson::value(tokens.access);
  o["refresh_token"]=picojson::value(tokens.refresh); o["expires_at"]=picojson::value(static_cast<double>(tokens.expires_at));
  auto temporary=options_.token_path.string()+".tmp-"+random_string();
  FD fd(open(temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));
  if (fd.value<0) throw std::runtime_error("Cannot create private OAuth token store");
  if (fchmod(fd.value,0600)!=0) { unlink(temporary.c_str()); throw std::runtime_error("Cannot secure OAuth token store"); }
  try {
    write_all(fd.value,picojson::value(o).serialize()+"\n");
    if (fsync(fd.value)!=0 || rename(temporary.c_str(),options_.token_path.c_str())!=0) throw std::runtime_error("Cannot commit OAuth token store");
  } catch (...) { unlink(temporary.c_str()); throw; }
}
OAuthClient::Tokens OAuthClient::exchange(const std::string& body) {
  const auto form=body+"&client_id="+oauth_url_encode(credentials_.client_id);
  auto response=transport_({"POST","https://zoom.us/oauth/token",form,"",
    options_.public_client?"":credentials_.client_id,options_.public_client?"":credentials_.client_secret});
  std::vector<std::string> secrets{credentials_.client_secret,credentials_.client_id};
  size_t pos=0;
  while (pos<form.size()) {
    const auto end=form.find('&',pos), eq=form.find('=',pos);
    if (eq!=form.npos && (end==form.npos || eq<end)) secrets.push_back(decode(form.substr(eq+1,end==form.npos?form.npos:end-eq-1)));
    if (end==form.npos) break;
    pos=end+1;
  }
  check_status(response,"OAuth token exchange",secrets);
  auto object=parse(response.body); auto expires=number(object,"expires_in");
  if (expires==0 || expires>172800) throw std::runtime_error("Invalid OAuth token lifetime");
  if (field(object,"token_type")!="bearer" && field(object,"token_type")!="Bearer") throw std::runtime_error("Unsupported OAuth token type");
  return {field(object,"access_token"),field(object,"refresh_token"),wall_seconds()+expires};
}
int64_t OAuthClient::wall_seconds() const {
  return options_.wall_seconds ? options_.wall_seconds() : now_seconds();
}
int64_t OAuthClient::boot_seconds() const {
  if (options_.boot_seconds) return options_.boot_seconds();
  timespec time{};
  if (clock_gettime(CLOCK_BOOTTIME,&time)!=0) throw std::runtime_error("Cannot read suspend-aware clock");
  return time.tv_sec;
}
OAuthClient::Tokens OAuthClient::valid_tokens(bool force) {
  auto tokens=read_tokens();
  const auto wall=wall_seconds(), boot=boot_seconds();
  const bool same=tokens.access==observed_access_ && !observed_access_.empty();
  // A wall clock correction must not extend a bearer lifetime. BOOTTIME also
  // advances while suspended, unlike steady_clock on Linux.
  const bool jumped=same && std::abs((wall-observed_wall_)-(boot-observed_boot_))>5;
  if (force || jumped || tokens.expires_at<=wall+60) {
    tokens=exchange("grant_type=refresh_token&refresh_token="+oauth_url_encode(tokens.refresh));
    save_tokens(tokens);
  }
  observed_access_=tokens.access; observed_wall_=wall_seconds(); observed_boot_=boot_seconds();
  return tokens;
}
void OAuthClient::refresh_if_needed() {
  std::lock_guard lock(mutex_); prepare_directory(options_.token_path); FileLock file_lock(options_.token_path);
  (void)valid_tokens();
}
OAuthHttpResponse OAuthClient::api(const std::string& path,const std::string& method,const std::string& body) {
  std::lock_guard lock(mutex_); prepare_directory(options_.token_path); FileLock file_lock(options_.token_path);
  auto tokens=valid_tokens();
  auto response=transport_({method,"https://api.zoom.us/v2"+path,body,tokens.access,"",""});
  if (response.status==401) { tokens=valid_tokens(true); response=transport_({method,"https://api.zoom.us/v2"+path,body,tokens.access,"",""}); }
  check_status(response,"Zoom REST request",{tokens.access,tokens.refresh,credentials_.client_secret}); return response;
}
OAuthUser OAuthClient::get_me() {
  auto object=parse(api("/users/me").body);
  auto display=field(object,"display_name",false);
  if (display.empty()) { display=field(object,"first_name",false); const auto last=field(object,"last_name",false); if (!last.empty()) display+=(display.empty()?"":" ")+last; }
  return {field(object,"id"),display,meeting_id(object,"pmi",false),field(object,"personal_meeting_url",false)};
}
std::string OAuthClient::get_zak() { return field(parse(api("/users/me/zak").body),"token"); }
std::string OAuthClient::get_local_recording_token(const std::string& meeting) {
  if (meeting.empty() || meeting.size()>20 || meeting.find_first_not_of("0123456789")!=meeting.npos) throw std::invalid_argument("Invalid meeting number for local recording token");
  return field(parse(api("/meetings/"+meeting+"/jointoken/local_recording").body),"token");
}
OAuthMeeting OAuthClient::get_meeting(const std::string& meeting) {
  if (meeting.empty() || meeting.size()>20 || meeting.find_first_not_of("0123456789")!=meeting.npos) throw std::invalid_argument("Invalid meeting number for ownership check");
  auto me=get_me(); auto object=parse(api("/meetings/"+meeting).body);
  OAuthMeeting result{field(object,"host_id"),field(object,"status",false),false,field(object,"join_url",false),field(object,"password",false)};
  result.owned=result.host_id==me.id; return result;
}
UpcomingMeetingsResult OAuthClient::list_upcoming_meetings() {
  UpcomingMeetingsResult result;
  try {
    const auto object=parse(api("/users/me/meetings?type=upcoming&page_size=30").body);
    const auto it=object.find("meetings");
    if (it==object.end() || !it->second.is<picojson::array>()) throw std::runtime_error("Missing meetings array");
    for (const auto& value:it->second.get<picojson::array>()) {
      if (!value.is<picojson::object>()) throw std::runtime_error("Invalid meeting entry");
      const auto& row=value.get<picojson::object>();
      const auto duration=row.contains("duration")?number(row,"duration"):0;
      const auto type=number(row,"type");
      if (duration>2147483647 || type>2147483647) throw std::runtime_error("Invalid meeting duration/type");
      result.meetings.push_back({meeting_id(row,"id"),field(row,"topic",false),local_time(field(row,"start_time",false)),
        static_cast<int>(duration),field(row,"join_url",false),field(row,"password",false),static_cast<int>(type)});
    }
  } catch (const OAuthNeedsReconsent&) { result.status=UpcomingMeetingsStatus::NeedsReconsent; }
  return result;
}
CreatedMeeting OAuthClient::create_instant_meeting(const std::string& topic) {
  const picojson::object settings{{"join_before_host",picojson::value(false)},{"waiting_room",picojson::value(true)},
    {"use_pmi",picojson::value(false)}};
  const picojson::object body{{"topic",picojson::value(topic)},{"type",picojson::value(1.0)},{"settings",picojson::value(settings)}};
  const auto object=parse(api("/users/me/meetings","POST",picojson::value(body).serialize()).body);
  return {meeting_id(object,"id"),field(object,"join_url"),field(object,"password",false)};
}
bool OAuthClient::meeting_owned_by_me(const std::string& meeting) { return get_meeting(meeting).owned; }
void OAuthClient::authorize() {
  std::lock_guard lock(mutex_);
  if (options_.login_timeout_seconds<1) throw std::invalid_argument("Invalid OAuth login timeout");
  FD listener(socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0));
  sockaddr_in address{}; address.sin_family=AF_INET; address.sin_port=htons(47831); address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
  if (listener.value<0 || bind(listener.value,reinterpret_cast<sockaddr*>(&address),sizeof(address))!=0 || listen(listener.value,4)!=0)
    throw std::runtime_error("Cannot listen for OAuth on 127.0.0.1:47831; another login may be active");
  auto pkce=make_pkce(); auto state=random_string();
  const auto url=oauth_authorize_url(credentials_.client_id,options_.redirect_uri,state,pkce.challenge);
  std::cerr << "[OAuth] Authorize URL: " << url << std::endl;
  if (options_.on_authorize_url) options_.on_authorize_url(url);
  try { browser(url); }
  catch (const std::exception&) { std::cerr << "OAuth browser unavailable; open the authorization URL above\n"; }
  const auto deadline=Clock::now()+std::chrono::seconds(options_.login_timeout_seconds);
  std::string code;
  while (Clock::now()<deadline && code.empty()) {
    pollfd pending{listener.value,POLLIN,0};
    if (poll(&pending,1,200)<=0) continue;
    FD connection(accept4(listener.value,nullptr,nullptr,SOCK_CLOEXEC));
    if (connection.value<0) continue;
    timeval timeout{2,0}; setsockopt(connection.value,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    std::string request; std::array<char,2048> buffer{};
    while (request.find("\r\n\r\n")==std::string::npos && request.size()<8192 && Clock::now()<deadline) {
      auto count=recv(connection.value,buffer.data(),buffer.size(),0);
      if (count<=0) break;
      request.append(buffer.data(),static_cast<size_t>(count));
    }
    const auto first=request.find(' '), second=first==request.npos?request.npos:request.find(' ',first+1);
    bool accepted=false;
    std::string problem;
    if (request.starts_with("GET ") && second!=request.npos) {
      try { code=oauth_callback_code(request.substr(first+1,second-first-1),state); accepted=true; }
      catch (const std::exception& e) { problem=e.what(); }
    }
    const std::string page=accepted?"Omaroom received your authorization. You may close this tab.":"Omaroom could not validate this authorization callback.";
    const auto reply=std::string("HTTP/1.1 ")+(accepted?"200 OK":"400 Bad Request")+"\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: "+std::to_string(page.size())+"\r\n\r\n"+page;
    send(connection.value,reply.data(),reply.size(),MSG_NOSIGNAL);
    if (!accepted && problem=="Zoom authorization denied or app configuration rejected") throw std::runtime_error(problem);
  }
  if (code.empty()) throw std::runtime_error("OAuth authorization timed out; verify the registered redirect and approve the browser consent");
  // Stop accepting redirects before exchanging; never expose the code in an error.
  close(listener.value); listener.value=-1;
  auto tokens=exchange("grant_type=authorization_code&code="+oauth_url_encode(code)+"&redirect_uri="+oauth_url_encode(options_.redirect_uri)
    +"&code_verifier="+oauth_url_encode(pkce.verifier));
  prepare_directory(options_.token_path); FileLock file_lock(options_.token_path); save_tokens(tokens);
}
}
