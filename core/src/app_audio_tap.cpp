#include "app_audio_tap.h"
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <unistd.h>
namespace zc::detail {
namespace {
using Clock=std::chrono::steady_clock;
std::string prop(const spa_dict* p,const char* k) { const auto* v=p?spa_dict_lookup(p,k):nullptr; return v?v:""; }

}
std::string audio_app_key(const AppAudioIdentity& a) {
  return (a.binary.empty()?"app":a.binary)+":"+a.name;
}
bool include_audio_app(const AppAudioIdentity& a,unsigned own_pid) {
  return !a.name.empty() && !a.pid.empty() && a.pid!=std::to_string(own_pid);
}
bool follow_audio_node(const AppAudioIdentity& a,unsigned own_pid,const std::vector<std::string>& selected) {
  return include_audio_app(a,own_pid) && std::find(selected.begin(),selected.end(),audio_app_key(a))!=selected.end();
}
bool should_tap_audio_node(const AppAudioIdentity& app,unsigned own_pid,bool meter_all,
                           const std::vector<std::string>& selected) {
  return !app.serial.empty() && include_audio_app(app,own_pid) &&
    (meter_all || follow_audio_node(app,own_pid,selected));
}
struct AppAudioTap::Impl {
  struct Tap {
    Impl* owner;
    AppAudioIdentity app;
    pw_stream* stream=nullptr;
    spa_hook hook{};
    ShareRing ring;
    float level=0;
    Clock::time_point updated{};
    std::string error;
  };
  struct ClientInfo {
    Impl* owner; uint32_t id;
    pw_client* proxy=nullptr; spa_hook hook{};
    std::string pid, binary, name;
  };
  struct NodeInfo {
    Impl* owner; uint32_t client;
    AppAudioIdentity app;
    pw_node* proxy=nullptr; spa_hook hook{};
    bool ready=false;
  };
  std::map<uint32_t,std::unique_ptr<ClientInfo>> clients;
  std::map<uint32_t,std::unique_ptr<NodeInfo>> nodes;
  mutable std::mutex mutex;
  pw_thread_loop* loop=nullptr;
  pw_context* context=nullptr;
  pw_core* core=nullptr;
  pw_registry* registry=nullptr;
  spa_hook registry_hook{},core_hook{};
  std::map<uint32_t,std::unique_ptr<Tap>> taps;
  std::map<uint32_t,AppAudioIdentity> available; // snapshot without requiring capture
  bool metering=false; // PipeWire loop lock protects scope changes
  std::vector<std::string> selected;
  ShareAudioState reading;
  std::string failure, only_app;
  float db=0;
  Clock::time_point silence=Clock::now();
  static void core_error(void* data,uint32_t,int,int result,const char* message) {
    if (result>=0) return;
    auto& s=*static_cast<Impl*>(data); std::lock_guard lock(s.mutex);
    s.failure=std::string("PipeWire: ")+(message?message:"connection failed");
  }
  static void stream_state(void* data,pw_stream_state,pw_stream_state state,const char* error) {
    auto& t=*static_cast<Tap*>(data); std::lock_guard lock(t.owner->mutex);
    t.error=state==PW_STREAM_STATE_ERROR ? (error?error:"App capture failed") : "";
  }
  static void process(void* data) {
    auto& t=*static_cast<Tap*>(data);
    auto* b=pw_stream_dequeue_buffer(t.stream); if (!b) return;
    const auto* buf=b->buffer;
    if (buf->n_datas && buf->datas[0].data && buf->datas[0].chunk) {
      const auto& d=buf->datas[0];
      const auto offset=std::min(d.chunk->offset,d.maxsize);
      const auto bytes=std::min(d.chunk->size,d.maxsize-offset);
      const auto* pcm=reinterpret_cast<const int16_t*>(static_cast<const uint8_t*>(d.data)+offset);
      double energy=0;
      { std::lock_guard lock(t.owner->mutex);
        for (size_t i=0;i+1<bytes/2;i+=2) {
          energy+=double(pcm[i])*pcm[i]+double(pcm[i+1])*pcm[i+1];
        }
        // 60 ms hard cap. Unselected streams are metered but never sent.
        t.ring.push({pcm,bytes/2});
        t.level=share_meter(energy,bytes/2); t.updated=Clock::now();
      }
    }
    pw_stream_queue_buffer(t.stream,b);
  }
  void reconcile(NodeInfo& node) {
    if (!node.ready) return;
    auto app=node.app;
    const auto client=clients.find(node.client);
    if (client!=clients.end()) {
      if (app.pid.empty()) app.pid=client->second->pid;
      if (app.binary.empty()) app.binary=client->second->binary;
      if (app.name.empty()) app.name=client->second->name;
    }
    // Global node properties often omit PID. Resolve the owning Client's
    // info (or Pulse's node info) before capturing, never guess by app name.
    bool wanted;
    { std::lock_guard lock(mutex);
      if (include_audio_app(app,getpid()) && (only_app.empty() || app.name==only_app)) available[app.node]=app;
      else available.erase(app.node);
      wanted=should_tap_audio_node(app,getpid(),metering,selected) && (only_app.empty() || app.name==only_app);
    }
    if (!wanted) { remove_tap(app.node); return; }
    { std::lock_guard lock(mutex);
      const auto tap=taps.find(app.node);
      if (tap!=taps.end()) { tap->second->app=app; return; }
    }
    add_tap(app);
  }
  static void client_info(void* data,const pw_client_info* info) {
    if (!info || !info->props) return;
    auto& c=*static_cast<ClientInfo*>(data); auto& s=*c.owner;
    c.pid=prop(info->props,PW_KEY_APP_PROCESS_ID);
    c.binary=prop(info->props,PW_KEY_APP_PROCESS_BINARY); c.name=prop(info->props,PW_KEY_APP_NAME);
    for (auto& [id,node]:s.nodes) { (void)id; if (node->client==c.id) s.reconcile(*node); }
  }
  static void node_info(void* data,const pw_node_info* info) {
    if (!info || !info->props) return;
    auto& n=*static_cast<NodeInfo*>(data);
    auto update=[&](std::string& into,const char* key) { const auto v=prop(info->props,key); if (!v.empty()) into=v; };
    update(n.app.name,PW_KEY_APP_NAME); update(n.app.pid,PW_KEY_APP_PROCESS_ID);
    update(n.app.binary,PW_KEY_APP_PROCESS_BINARY); update(n.app.media,PW_KEY_MEDIA_NAME);
    n.ready=true; n.owner->reconcile(n);
  }
  static void global(void* data,uint32_t id,uint32_t,const char* type,uint32_t version,const spa_dict* p) {
    auto& s=*static_cast<Impl*>(data);
    if (std::string_view(type)==PW_TYPE_INTERFACE_Client) {
      auto c=std::make_unique<ClientInfo>(); c->owner=&s; c->id=id;
      c->proxy=static_cast<pw_client*>(pw_registry_bind(s.registry,id,type,std::min(version,uint32_t(PW_VERSION_CLIENT)),0));
      if (!c->proxy) return;
      static const pw_client_events events=[] { pw_client_events e{}; e.version=PW_VERSION_CLIENT_EVENTS; e.info=client_info; return e; }();
      auto* raw=c.get(); s.clients.emplace(id,std::move(c));
      pw_client_add_listener(raw->proxy,&raw->hook,&events,raw);
      return;
    }
    if (std::string_view(type)!=PW_TYPE_INTERFACE_Node || prop(p,PW_KEY_MEDIA_CLASS)!="Stream/Output/Audio") return;
    auto node=std::make_unique<NodeInfo>(); node->owner=&s;
    node->app={id,prop(p,PW_KEY_OBJECT_SERIAL),prop(p,PW_KEY_APP_NAME),
      prop(p,PW_KEY_APP_PROCESS_BINARY),prop(p,PW_KEY_APP_PROCESS_ID),prop(p,PW_KEY_MEDIA_NAME)};
    const auto client=prop(p,PW_KEY_CLIENT_ID);
    node->client=client.empty()?PW_ID_ANY:static_cast<uint32_t>(std::strtoul(client.c_str(),nullptr,10));
    node->proxy=static_cast<pw_node*>(pw_registry_bind(s.registry,id,type,std::min(version,uint32_t(PW_VERSION_NODE)),0));
    if (!node->proxy) return;
    static const pw_node_events events=[] { pw_node_events e{}; e.version=PW_VERSION_NODE_EVENTS; e.info=node_info; return e; }();
    auto* raw=node.get(); s.nodes.emplace(id,std::move(node));
    pw_node_add_listener(raw->proxy,&raw->hook,&events,raw);
  }
  void add_tap(const AppAudioIdentity& app) {
    auto& s=*this; const auto id=app.node;
    if (app.serial.empty()) return; // never let an unspecified target select a device
    if (!include_audio_app(app,getpid()) || (!s.only_app.empty() && app.name!=s.only_app)) return;
    auto t=std::make_unique<Tap>(); t->owner=&s; t->app=app;
    // WirePlumber connects to the app's output ports, preserving its existing
    // speaker/headphone links. Explicit serial prevents any default sink tap.
    auto* properties=pw_properties_new(PW_KEY_MEDIA_TYPE,"Audio",PW_KEY_MEDIA_CATEGORY,"Capture",
      PW_KEY_MEDIA_ROLE,"Production",PW_KEY_NODE_NAME,"omaroom-app-sound",PW_KEY_TARGET_OBJECT,app.serial.c_str(),
      "stream.capture.sink","true","node.dont-fallback","true","node.dont-reconnect","true",PW_KEY_NODE_LATENCY,"480/48000",nullptr);
    t->stream=pw_stream_new(s.core,"Omaroom app sound",properties);
    if (!t->stream) return;
    static const pw_stream_events events=[] { pw_stream_events e{}; e.version=PW_VERSION_STREAM_EVENTS;
      e.process=process; e.state_changed=stream_state; return e; }();
    pw_stream_add_listener(t->stream,&t->hook,&events,t.get());
    uint8_t storage[1024]; spa_pod_builder builder=SPA_POD_BUILDER_INIT(storage,sizeof(storage));
    spa_audio_info_raw format{}; format.format=SPA_AUDIO_FORMAT_S16_LE; format.rate=48000; format.channels=2;
    format.position[0]=SPA_AUDIO_CHANNEL_FL; format.position[1]=SPA_AUDIO_CHANNEL_FR;
    const spa_pod* params[]={spa_format_audio_raw_build(&builder,SPA_PARAM_EnumFormat,&format)};
    auto* raw=t.get();
    { std::lock_guard lock(s.mutex); s.taps.emplace(id,std::move(t)); }
    const int result=pw_stream_connect(raw->stream,PW_DIRECTION_INPUT,PW_ID_ANY,
      static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT|PW_STREAM_FLAG_MAP_BUFFERS),params,1);
    if (result<0) { std::lock_guard lock(s.mutex); raw->error="Cannot connect app audio stream"; }
  }
  void reconcile_all() { for (auto& [id,node]:nodes) { (void)id; reconcile(*node); } }
  void remove_tap(uint32_t id) {
    std::unique_ptr<Tap> t;
    { std::lock_guard lock(mutex); auto it=taps.find(id); if (it==taps.end()) return;
      t=std::move(it->second); taps.erase(it); }
    spa_hook_remove(&t->hook); pw_stream_destroy(t->stream);
  }
  static void removed(void* data,uint32_t id) {
    auto& s=*static_cast<Impl*>(data);
    if (const auto n=s.nodes.find(id); n!=s.nodes.end()) {
      spa_hook_remove(&n->second->hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(n->second->proxy)); s.nodes.erase(n);
    }
    if (const auto c=s.clients.find(id); c!=s.clients.end()) {
      spa_hook_remove(&c->second->hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(c->second->proxy)); s.clients.erase(c);
    }
    { std::lock_guard lock(s.mutex); s.available.erase(id); }
    s.remove_tap(id);
  }
};
AppAudioTap::AppAudioTap():impl_(std::make_unique<Impl>()) {}
AppAudioTap::~AppAudioTap() { stop(); }
bool AppAudioTap::start(const std::string& only_app) {
  auto& s=*impl_; if (s.loop) return s.core!=nullptr;
  s.only_app=only_app;
  pw_init(nullptr,nullptr);
  s.loop=pw_thread_loop_new("zc-app-sound",nullptr); if (!s.loop) return false;
  s.context=pw_context_new(pw_thread_loop_get_loop(s.loop),nullptr,0);
  if (s.context) s.core=pw_context_connect(s.context,nullptr,0);
  if (!s.core) { { std::lock_guard lock(s.mutex); s.failure="Cannot connect to PipeWire"; } stop(); return false; }
  static const pw_core_events core_events=[] { pw_core_events e{}; e.version=PW_VERSION_CORE_EVENTS; e.error=Impl::core_error; return e; }();
  pw_core_add_listener(s.core,&s.core_hook,&core_events,&s);
  s.registry=pw_core_get_registry(s.core,PW_VERSION_REGISTRY,0);
  static const pw_registry_events events=[] { pw_registry_events e{}; e.version=PW_VERSION_REGISTRY_EVENTS;
    e.global=Impl::global; e.global_remove=Impl::removed; return e; }();
  pw_registry_add_listener(s.registry,&s.registry_hook,&events,&s);
  if (pw_thread_loop_start(s.loop)<0) { stop(); return false; }
  return true;
}
void AppAudioTap::stop() {
  auto& s=*impl_; if (!s.loop) return;
  pw_thread_loop_stop(s.loop);
  for (auto& [id,t]:s.taps) { (void)id; spa_hook_remove(&t->hook); pw_stream_destroy(t->stream); }
  { std::lock_guard lock(s.mutex); s.taps.clear(); s.available.clear(); }
  for (auto& [id,n]:s.nodes) { (void)id; spa_hook_remove(&n->hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(n->proxy)); }
  s.nodes.clear();
  for (auto& [id,c]:s.clients) { (void)id; spa_hook_remove(&c->hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(c->proxy)); }
  s.clients.clear();
  if (s.registry) { spa_hook_remove(&s.registry_hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(s.registry)); s.registry=nullptr; }
  if (s.core) { spa_hook_remove(&s.core_hook); pw_core_disconnect(s.core); s.core=nullptr; }
  if (s.context) { pw_context_destroy(s.context); s.context=nullptr; }
  pw_thread_loop_destroy(s.loop); s.loop=nullptr;
}
std::vector<AudioApp> AppAudioTap::apps() const {
  auto& s=*impl_; std::lock_guard lock(s.mutex); std::map<std::string,AudioApp> grouped;
  for (const auto& [id,app]:s.available) {
    const auto key=audio_app_key(app); auto& a=grouped[key];
    a.key=key; a.name=app.name; a.media=app.media;
    const auto tap=s.taps.find(id);
    const auto level=tap!=s.taps.end() && Clock::now()-tap->second->updated<std::chrono::milliseconds(500)?tap->second->level:0;
    a.level=std::max(a.level,level); a.active=a.active||level>0;
  }
  std::vector<AudioApp> result; for (auto& [key,a]:grouped) { (void)key; result.push_back(std::move(a)); } return result;
}
void AppAudioTap::select(const std::vector<std::string>& keys) {
  auto& s=*impl_;
  if (s.loop) pw_thread_loop_lock(s.loop);
  { std::lock_guard lock(s.mutex);
    // Drain on every edit; unticking/re-ticking never replays buffered music.
    if (keys!=s.selected) { for (auto& [id,t]:s.taps) { (void)id; t->ring.clear(); } s.silence=Clock::now(); }
    s.selected=keys;
  }
  s.reconcile_all();
  if (s.loop) pw_thread_loop_unlock(s.loop);
}
void AppAudioTap::meter_all(bool enabled) {
  auto& s=*impl_;
  if (s.loop) pw_thread_loop_lock(s.loop);
  s.metering=enabled;
  s.reconcile_all();
  if (s.loop) pw_thread_loop_unlock(s.loop);
}
void AppAudioTap::gain(float db) { std::lock_guard lock(impl_->mutex); impl_->db=std::clamp(db,-60.f,12.f); }
ShareAudioBlock AppAudioTap::read() {
  auto& s=*impl_; std::lock_guard lock(s.mutex); ShareMixer mixer;
  bool any=false; std::string failure=s.failure;
  for (auto& [id,t]:s.taps) {
    (void)id; if (!follow_audio_node(t->app,getpid(),s.selected)) continue;
    any=true; if (!t->error.empty()) failure=t->error;
    mixer.add(t->ring.read());
  }
  const auto out=mixer.finish(s.db); double left=0,right=0;
  for (size_t i=0;i<out.size();i+=2) {
    left+=double(out[i])*out[i]; right+=double(out[i+1])*out[i+1];
  }
  if (left+right>0) s.silence=Clock::now();
  s.reading={s.selected,false,!s.selected.empty()&&!any,share_meter(left,480),share_meter(right,480),s.db,
    static_cast<unsigned>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now()-s.silence).count()),failure};
  return out;
}
ShareAudioState AppAudioTap::state() const {
  std::lock_guard lock(impl_->mutex); auto state=impl_->reading;
  state.apps=impl_->selected; state.gain_db=impl_->db;
  if (!impl_->failure.empty()) state.error=impl_->failure;
  return state;
}
std::string AppAudioTap::error() const { std::lock_guard lock(impl_->mutex); return impl_->failure; }
}
