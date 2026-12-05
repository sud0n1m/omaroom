#include "pipewire_audio.h"
#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <picojson.h>
#include <spa/param/audio/format-utils.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <string_view>

namespace zc::detail {
namespace {
std::string prop(const spa_dict* props,const char* key) { const char* s=props?spa_dict_lookup(props,key):nullptr; return s?s:""; }
void init_pipewire() { static std::once_flag once; std::call_once(once,[] { pw_init(nullptr,nullptr); }); }

// Thread loop + context + core + registry, torn down in reverse order.
struct Connection {
  pw_thread_loop* loop=nullptr; pw_context* context=nullptr; pw_core* core=nullptr; pw_registry* registry=nullptr;
  spa_hook core_hook{}, registry_hook{};
  int seq=0; bool synced=false, running=false;
  static void done(void* data,uint32_t id,int seq) {
    auto& self=*static_cast<Connection*>(data);
    if (id==PW_ID_CORE && seq==self.seq) { self.synced=true; pw_thread_loop_signal(self.loop,false); }
  }
  bool open(const char* name,void* owner,const pw_registry_events* events,spa_hook* hook) {
    init_pipewire();
    loop=pw_thread_loop_new(name,nullptr);
    if (!loop) return false;
    context=pw_context_new(pw_thread_loop_get_loop(loop),nullptr,0);
    if (!context) return false;
    core=pw_context_connect(context,nullptr,0);
    if (!core) return false;
    static const pw_core_events core_events=[] { pw_core_events e{}; e.version=PW_VERSION_CORE_EVENTS; e.done=done; return e; }();
    pw_core_add_listener(core,&core_hook,&core_events,this);
    registry=pw_core_get_registry(core,PW_VERSION_REGISTRY,0);
    if (!registry) return false;
    pw_registry_add_listener(registry,hook,events,owner);
    if (pw_thread_loop_start(loop)<0) return false;
    running=true;
    return true;
  }
  // Call with the loop locked.
  bool sync(int timeout_ms) {
    synced=false; seq=pw_core_sync(core,PW_ID_CORE,seq);
    timespec deadline{}; pw_thread_loop_get_time(loop,&deadline,int64_t(timeout_ms)*1000000);
    while (!synced && pw_thread_loop_timed_wait_full(loop,&deadline)>=0) {}
    return synced;
  }
  void close(spa_hook* registry_listener) {
    if (loop && running) pw_thread_loop_stop(loop);
    running=false;
    if (registry) { spa_hook_remove(registry_listener); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry)); }
    if (core) { spa_hook_remove(&core_hook); pw_core_disconnect(core); }
    if (context) pw_context_destroy(context);
    if (loop) pw_thread_loop_destroy(loop);
    loop=nullptr; context=nullptr; core=nullptr; registry=nullptr;
  }
};
}

std::string default_metadata_name(const std::string& json) {
  picojson::value v;
  if (!picojson::parse(v,json).empty() || !v.is<picojson::object>()) return {};
  const auto& name=v.get("name");
  return name.is<std::string>()?name.get<std::string>():std::string{};
}

namespace {
struct DefaultsReader {
  Connection pw; spa_hook registry_hook{}, metadata_hook{};
  pw_metadata* metadata=nullptr;
  PipeWireDefaults result;
  static int property(void* data,uint32_t,const char* key,const char*,const char* value) {
    auto& self=*static_cast<DefaultsReader*>(data);
    if (!key || !value) return 0;
    const std::string_view k(key);
    if (k=="default.audio.source") self.result.source=default_metadata_name(value);
    if (k=="default.audio.sink") self.result.sink=default_metadata_name(value);
    return 0;
  }
  static void global(void* data,uint32_t id,uint32_t,const char* type,uint32_t,const spa_dict* props) {
    auto& self=*static_cast<DefaultsReader*>(data);
    if (self.metadata || std::string_view(type)!=PW_TYPE_INTERFACE_Metadata || prop(props,PW_KEY_METADATA_NAME)!="default") return;
    self.metadata=static_cast<pw_metadata*>(pw_registry_bind(self.pw.registry,id,type,PW_VERSION_METADATA,0));
    static const pw_metadata_events events=[] { pw_metadata_events e{}; e.version=PW_VERSION_METADATA_EVENTS; e.property=property; return e; }();
    if (self.metadata) pw_metadata_add_listener(self.metadata,&self.metadata_hook,&events,&self);
  }
  ~DefaultsReader() {
    if (pw.loop && pw.running) pw_thread_loop_lock(pw.loop);
    if (metadata) { spa_hook_remove(&metadata_hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(metadata)); }
    if (pw.loop && pw.running) pw_thread_loop_unlock(pw.loop);
    pw.close(&registry_hook);
  }
};
}

PipeWireDefaults read_pipewire_defaults(int timeout_ms) {
  DefaultsReader reader;
  static const pw_registry_events events=[] { pw_registry_events e{}; e.version=PW_VERSION_REGISTRY_EVENTS; e.global=DefaultsReader::global; return e; }();
  if (!reader.pw.open("omaroom-pw-defaults",&reader,&events,&reader.registry_hook)) return {};
  pw_thread_loop_lock(reader.pw.loop);
  // First round trip enumerates globals; the second delivers bound metadata.
  const bool ok=reader.pw.sync(timeout_ms) && reader.metadata && reader.pw.sync(timeout_ms);
  PipeWireDefaults result=reader.result; result.ok=ok;
  pw_thread_loop_unlock(reader.pw.loop);
  if (!ok) return {};
  return result;
}

std::vector<float> chime_samples(unsigned rate) {
  // Three bell partials (E6, G#6, B6 arpeggio), each with an exponential decay;
  // a 5 ms attack avoids clicks and the tail is faded to exact silence at 2 s.
  const size_t total=size_t(rate)*2;
  std::vector<float> out(total,0.0f);
  const struct { double start, freq; } notes[]={{0.0,1318.51},{0.18,1661.22},{0.36,1975.53}};
  for (const auto& n:notes) {
    const size_t first=size_t(n.start*rate);
    for (size_t i=first;i<total;++i) {
      const double t=double(i-first)/rate;
      const double attack=std::min(1.0,t/0.005);
      const double envelope=attack*std::exp(-t/0.32);
      out[i]+=float(envelope*(std::sin(2*M_PI*n.freq*t)+0.25*std::sin(4*M_PI*n.freq*t)));
    }
  }
  float peak=0; for (float s:out) peak=std::max(peak,std::fabs(s));
  const size_t fade=rate/10;
  for (size_t i=0;i<total;++i) {
    float s=peak>0?out[i]*0.45f/peak:0;
    if (i+fade>=total) s*=float(total-1-i)/float(fade);
    out[i]=s;
  }
  return out;
}

struct SpeakerChime::Impl {
  Connection pw; spa_hook registry_hook{}, stream_hook{};
  pw_stream* stream=nullptr;
  spa_source* watchdog=nullptr;
  struct Sink { std::string name, serial; };
  std::vector<Sink> sinks;
  std::vector<float> samples;
  size_t position=0;
  bool draining=false, started=false;
  std::atomic<bool> active{false};
  std::function<void(const std::string&)> finished;
  mutable std::mutex error_mutex; std::string failure;
  void finish(const std::string& error) {
    if (!active.exchange(false)) return;
    { std::lock_guard lock(error_mutex); failure=error; }
    if (finished) finished(error);
  }
  static void global(void* data,uint32_t,uint32_t,const char* type,uint32_t,const spa_dict* props) {
    auto& self=*static_cast<Impl*>(data);
    if (std::string_view(type)!=PW_TYPE_INTERFACE_Node || prop(props,PW_KEY_MEDIA_CLASS)!="Audio/Sink") return;
    self.sinks.push_back({prop(props,PW_KEY_NODE_NAME),prop(props,PW_KEY_OBJECT_SERIAL)});
  }
  static void process(void* data) {
    auto& self=*static_cast<Impl*>(data);
    auto* buffer=pw_stream_dequeue_buffer(self.stream);
    if (!buffer) return;
    self.started=true;
    auto& d=buffer->buffer->datas[0];
    if (!d.data) { pw_stream_queue_buffer(self.stream,buffer); return; }
    size_t frames=d.maxsize/sizeof(float);
    if (buffer->requested) frames=std::min<size_t>(frames,buffer->requested);
    auto* out=static_cast<float*>(d.data);
    const size_t left=self.samples.size()-std::min(self.position,self.samples.size());
    const size_t n=std::min(frames,left);
    std::copy_n(self.samples.data()+self.position,n,out);
    std::fill(out+n,out+frames,0.0f);
    self.position+=n;
    d.chunk->offset=0; d.chunk->stride=sizeof(float); d.chunk->size=uint32_t(frames*sizeof(float));
    pw_stream_queue_buffer(self.stream,buffer);
    if (self.position>=self.samples.size() && !self.draining) { self.draining=true; pw_stream_flush(self.stream,true); }
  }
  static void drained(void* data) { static_cast<Impl*>(data)->finish(""); }
  static void state(void* data,pw_stream_state,pw_stream_state next,const char* error) {
    auto& self=*static_cast<Impl*>(data);
    if (next==PW_STREAM_STATE_ERROR) self.finish(error?error:"PipeWire playback error");
    else if (next==PW_STREAM_STATE_UNCONNECTED && self.active) self.finish("Speaker disconnected");
  }
  static void timeout(void* data,uint64_t) {
    auto& self=*static_cast<Impl*>(data);
    if (!self.started) self.finish("PipeWire did not start playback on this speaker");
    else if (self.active) self.finish("");  // Never outlive the chime by much.
  }
  void close() {
    if (pw.loop && pw.running) pw_thread_loop_lock(pw.loop);
    if (watchdog) { pw_loop_destroy_source(pw_thread_loop_get_loop(pw.loop),watchdog); watchdog=nullptr; }
    if (stream) { spa_hook_remove(&stream_hook); pw_stream_destroy(stream); stream=nullptr; }
    if (pw.loop && pw.running) pw_thread_loop_unlock(pw.loop);
    pw.close(&registry_hook);
    sinks.clear(); position=0; draining=false; started=false;
  }
};

SpeakerChime::SpeakerChime():impl_(std::make_unique<Impl>()) {}
SpeakerChime::~SpeakerChime() { stop(); }
bool SpeakerChime::playing() const { return impl_->active; }
std::string SpeakerChime::error() const { std::lock_guard lock(impl_->error_mutex); return impl_->failure; }
void SpeakerChime::stop() {
  auto& p=*impl_;
  p.active=false;  // stop() is not a failure and does not call finished.
  p.close();
}
bool SpeakerChime::start(const std::string& sink,std::function<void(const std::string&)> finished) {
  stop();
  auto& p=*impl_;
  { std::lock_guard lock(p.error_mutex); p.failure.clear(); }
  auto failed=[&](const char* message) { { std::lock_guard lock(p.error_mutex); p.failure=message; } p.close(); return false; };
  if (sink.empty()) return failed("No speaker selected");
  static const pw_registry_events registry_events=[] { pw_registry_events e{}; e.version=PW_VERSION_REGISTRY_EVENTS; e.global=Impl::global; return e; }();
  if (!p.pw.open("omaroom-speaker-test",&p,&registry_events,&p.registry_hook)) return failed("Cannot connect to PipeWire");
  pw_thread_loop_lock(p.pw.loop);
  if (!p.pw.sync(1000)) { pw_thread_loop_unlock(p.pw.loop); return failed("PipeWire did not answer"); }
  const auto match=std::find_if(p.sinks.begin(),p.sinks.end(),[&](const auto& s) { return s.name==sink || s.serial==sink; });
  if (match==p.sinks.end()) { pw_thread_loop_unlock(p.pw.loop); return failed("Speaker has no matching PipeWire sink"); }
  p.samples=chime_samples(48000); p.position=0; p.draining=false; p.started=false;
  p.finished=std::move(finished);
  auto* props=pw_properties_new(PW_KEY_MEDIA_TYPE,"Audio",PW_KEY_MEDIA_CATEGORY,"Playback",
    PW_KEY_NODE_NAME,"omaroom-speaker-test",PW_KEY_APP_NAME,"Omaroom",PW_KEY_NODE_DONT_RECONNECT,"true",
    PW_KEY_TARGET_OBJECT,match->name.c_str(),nullptr);
  p.stream=pw_stream_new(p.pw.core,"Omaroom speaker test",props);
  if (!p.stream) { pw_thread_loop_unlock(p.pw.loop); return failed("Cannot create speaker test stream"); }
  static const pw_stream_events stream_events=[] { pw_stream_events e{}; e.version=PW_VERSION_STREAM_EVENTS; e.state_changed=Impl::state; e.process=Impl::process; e.drained=Impl::drained; return e; }();
  pw_stream_add_listener(p.stream,&p.stream_hook,&stream_events,&p);
  uint8_t buffer[512]; spa_pod_builder builder=SPA_POD_BUILDER_INIT(buffer,sizeof(buffer));
  spa_audio_info_raw info{}; info.format=SPA_AUDIO_FORMAT_F32; info.rate=48000; info.channels=1; info.position[0]=SPA_AUDIO_CHANNEL_MONO;
  const spa_pod* params[]={spa_format_audio_raw_build(&builder,SPA_PARAM_EnumFormat,&info)};
  p.active=true;
  const int result=pw_stream_connect(p.stream,PW_DIRECTION_OUTPUT,PW_ID_ANY,
    static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT|PW_STREAM_FLAG_MAP_BUFFERS),params,1);
  if (result<0) { p.active=false; pw_thread_loop_unlock(p.pw.loop); return failed("Cannot connect speaker test stream"); }
  // Fail if playback never starts (1.5 s); otherwise end at chime length + 1 s.
  p.watchdog=pw_loop_add_timer(pw_thread_loop_get_loop(p.pw.loop),Impl::timeout,&p);
  timespec first{1,500000000}, interval{1,500000000};
  if (p.watchdog) pw_loop_update_timer(pw_thread_loop_get_loop(p.pw.loop),p.watchdog,&first,&interval,false);
  pw_thread_loop_unlock(p.pw.loop);
  return true;
}
}
