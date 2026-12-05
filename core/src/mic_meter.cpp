#include "mic_meter.h"
#include "audio_level.h"
#include "mic_mix.h"
#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <picojson.h>
#include <spa/param/audio/format-utils.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace zc::detail {
namespace {
int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::string prop(const spa_dict* props,const char* key) { const char* s=props?spa_dict_lookup(props,key):nullptr; return s?s:""; }
}
struct MicMeter::Impl {
  pw_thread_loop* loop=nullptr;
  pw_context* context=nullptr;
  pw_core* core=nullptr;
  pw_registry* registry=nullptr;
  pw_stream* stream=nullptr;
  spa_hook registry_hook{}, core_hook{}, stream_hook{}, node_hook{}, metadata_hook{};
  pw_node* node=nullptr;
  pw_metadata* metadata=nullptr;
  spa_audio_info_raw native{}, format{};
  std::string default_source, selected_source;
  uint32_t selected_id=PW_ID_ANY;
  std::atomic<unsigned> sample_rate{0}, channel_count{0};
  struct Source { std::string name, description, serial; uint32_t id; };
  std::vector<Source> sources;
  int sync_seq=0; bool synced=false, running=false;
  AudioRms rms;
  bool capture_pcm=false;
  std::mutex pcm_mutex; MonoRing pcm;
  AudioReading reading;
  mutable std::mutex reading_mutex;
  std::atomic<float> current{0}; std::atomic<int64_t> updated{0};
  mutable std::mutex error_mutex; std::string failure;
  void fail(std::string message) { std::lock_guard lock(error_mutex); failure=std::move(message); }
  static int property(void* data,uint32_t,const char* key,const char*,const char* value) {
    auto& self=*static_cast<Impl*>(data);
    if (key && std::string_view(key)=="default.audio.source" && value) {
      picojson::value v;
      if (picojson::parse(v,value).empty() && v.is<picojson::object>()) {
        const auto& name=v.get("name");
        if (name.is<std::string>()) self.default_source=name.get<std::string>();
      }
    }
    return 0;
  }
  static void node_param(void* data,int,uint32_t id,uint32_t,uint32_t,const spa_pod* param) {
    auto& self=*static_cast<Impl*>(data);
    if (!param || (id!=SPA_PARAM_Format && id!=SPA_PARAM_EnumFormat)) return;
    if (id==SPA_PARAM_EnumFormat && self.native.channels) return;
    auto* copy=spa_pod_copy(param);
    if (!copy) return;
    spa_pod_fixate(copy);
    spa_audio_info_raw info{};
    if (spa_format_audio_raw_parse(copy,&info)>=0 && info.channels) self.native=info;
    free(copy);
  }
  static void format_changed(void* data,uint32_t id,const spa_pod* param) {
    auto& self=*static_cast<Impl*>(data);
    if (id!=SPA_PARAM_Format) return;
    self.format={};
    if (param) spa_format_audio_raw_parse(param,&self.format);
    self.sample_rate=self.format.rate; self.channel_count=self.format.channels;
    if (param && self.capture_pcm && (self.format.format!=SPA_AUDIO_FORMAT_S16_LE || self.format.rate!=48000 || self.format.channels!=1))
      self.fail("Microphone capture did not negotiate PCM16 mono 48000");
  }
  static void global(void* data,uint32_t id,uint32_t,const char* type,uint32_t,const spa_dict* props) {
    auto& self=*static_cast<Impl*>(data);
    if (std::string_view(type)==PW_TYPE_INTERFACE_Metadata && prop(props,PW_KEY_METADATA_NAME)=="default") {
      self.metadata=static_cast<pw_metadata*>(pw_registry_bind(self.registry,id,type,PW_VERSION_METADATA,0));
      static const pw_metadata_events events=[] { pw_metadata_events e{}; e.version=PW_VERSION_METADATA_EVENTS; e.property=property; return e; }();
      if (self.metadata) pw_metadata_add_listener(self.metadata,&self.metadata_hook,&events,&self);
    }
    if (std::string_view(type)!=PW_TYPE_INTERFACE_Node || prop(props,PW_KEY_MEDIA_CLASS)!="Audio/Source") return;
    self.sources.push_back({prop(props,PW_KEY_NODE_NAME),prop(props,PW_KEY_NODE_DESCRIPTION),prop(props,PW_KEY_OBJECT_SERIAL),id});
  }
  static void removed(void* data,uint32_t id) {
    auto& self=*static_cast<Impl*>(data);
    std::erase_if(self.sources,[id](const auto& source) { return source.id==id; });
    if (id==self.selected_id) {
      self.current=0; self.updated=0;
      self.fail("Selected microphone disconnected");
    }
  }
  static void core_error(void* data,uint32_t id,int,int result,const char*) {
    if (id!=PW_ID_CORE || (result!=-EPIPE && result!=-ECONNRESET)) return;
    auto& self=*static_cast<Impl*>(data);
    self.current=0; self.updated=0; self.fail("PipeWire connection interrupted");
  }
  static void done(void* data,uint32_t id,int seq) {
    auto& self=*static_cast<Impl*>(data);
    if (id==PW_ID_CORE && seq==self.sync_seq) { self.synced=true; pw_thread_loop_signal(self.loop,false); }
  }
  static void state(void* data,pw_stream_state,pw_stream_state next,const char* error) {
    auto& self=*static_cast<Impl*>(data);
    if (next==PW_STREAM_STATE_ERROR || next==PW_STREAM_STATE_UNCONNECTED) { self.current=0; self.updated=0; self.fail(error?error:"PipeWire stream error"); }
  }
  static void process(void* data) {
    auto& self=*static_cast<Impl*>(data);
    auto* buffer=pw_stream_dequeue_buffer(self.stream);
    if (!buffer) return;
    auto* b=buffer->buffer;
    if (b && b->n_datas) {
      const auto& d=b->datas[0];
      if (d.data && d.chunk && d.chunk->offset<=d.maxsize) {
        const auto size=std::min(d.chunk->size,d.maxsize-d.chunk->offset);
        if (self.capture_pcm && self.format.format==SPA_AUDIO_FORMAT_S16_LE && self.format.rate==48000 && self.format.channels==1 && d.chunk->offset%alignof(int16_t)==0) {
          const auto* samples=reinterpret_cast<const int16_t*>(static_cast<const char*>(d.data)+d.chunk->offset);
          { std::lock_guard lock(self.pcm_mutex); self.pcm.push({samples,size/sizeof(int16_t)}); }
          self.rms.pcm16(reinterpret_cast<const char*>(samples),size,48000,1,[&](float) {
            const auto reading=self.rms.reading();
            { std::lock_guard lock(self.reading_mutex); self.reading=reading; }
            self.current=reading.rms_level; self.updated=now_ms();
          });
        } else if (!self.capture_pcm && d.chunk->offset%alignof(float)==0)
          self.rms.floats(reinterpret_cast<const float*>(static_cast<const char*>(d.data)+d.chunk->offset),size/sizeof(float),self.format.rate,self.format.channels,
            [&](float) {
              const auto reading=self.rms.reading();
              { std::lock_guard lock(self.reading_mutex); self.reading=reading; }
              self.current=reading.rms_level; self.updated=now_ms();
            });
      }
    }
    pw_stream_queue_buffer(self.stream,buffer);
  }
  void stop() {
    if (loop && running) pw_thread_loop_stop(loop);
    running=false;
    if (stream) pw_stream_destroy(stream);
    if (node) { spa_hook_remove(&node_hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(node)); }
    if (metadata) { spa_hook_remove(&metadata_hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(metadata)); }
    node=nullptr; metadata=nullptr;
    if (registry) { spa_hook_remove(&registry_hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry)); }
    if (core) { spa_hook_remove(&core_hook); pw_core_disconnect(core); }
    if (context) pw_context_destroy(context);
    if (loop) pw_thread_loop_destroy(loop);
    loop=nullptr; context=nullptr; core=nullptr; registry=nullptr; stream=nullptr;
    { std::lock_guard lock(pcm_mutex); pcm.clear(); }
    sources.clear(); native={}; format={}; sample_rate=0; channel_count=0; selected_id=PW_ID_ANY; selected_source.clear(); default_source.clear(); synced=false; current=0; updated=0; rms=AudioRms{};
  }
  ~Impl() { stop(); }
};
MicMeter::MicMeter():impl_(std::make_unique<Impl>()) {}
MicMeter::~MicMeter()=default;
void MicMeter::stop() { impl_->stop(); }
AudioBlock MicMeter::read_pcm() { std::lock_guard lock(impl_->pcm_mutex); return impl_->pcm.read(); }
float MicMeter::level() const { return now_ms()-impl_->updated.load()>300?0:impl_->current.load(); }
AudioReading MicMeter::reading() const {
  if (now_ms()-impl_->updated.load()>300) return {};
  std::lock_guard lock(impl_->reading_mutex); return impl_->reading;
}
std::string MicMeter::source() const { return impl_->selected_source; }
bool MicMeter::has_audio() const { return impl_->updated.load()>0 && now_ms()-impl_->updated.load()<=300; }
unsigned MicMeter::rate() const { return impl_->sample_rate; }
unsigned MicMeter::channels() const { return impl_->channel_count; }
std::string MicMeter::error() const { std::lock_guard lock(impl_->error_mutex); return impl_->failure; }
bool MicMeter::start(const std::string& id,const std::string& name,bool capture_pcm) {
  auto& p=*impl_; p.stop(); p.fail({}); p.capture_pcm=capture_pcm;
  static std::once_flag init; std::call_once(init,[] { pw_init(nullptr,nullptr); });
  auto failed=[&](const char* message) { p.fail(message); p.stop(); return false; };
  p.loop=pw_thread_loop_new("omaroom-mic-meter",nullptr);
  if (!p.loop) return failed("Cannot create PipeWire loop");
  p.context=pw_context_new(pw_thread_loop_get_loop(p.loop),nullptr,0);
  if (!p.context) return failed("Cannot create PipeWire context");
  p.core=pw_context_connect(p.context,nullptr,0);
  if (!p.core) return failed("Cannot connect to PipeWire");
  static const pw_core_events core_events=[] { pw_core_events e{}; e.version=PW_VERSION_CORE_EVENTS; e.done=Impl::done; e.error=Impl::core_error; return e; }();
  static const pw_registry_events registry_events=[] { pw_registry_events e{}; e.version=PW_VERSION_REGISTRY_EVENTS; e.global=Impl::global; e.global_remove=Impl::removed; return e; }();
  static const pw_stream_events stream_events=[] { pw_stream_events e{}; e.version=PW_VERSION_STREAM_EVENTS; e.state_changed=Impl::state; e.process=Impl::process; e.param_changed=Impl::format_changed; return e; }();
  pw_core_add_listener(p.core,&p.core_hook,&core_events,&p);
  p.registry=pw_core_get_registry(p.core,PW_VERSION_REGISTRY,0);
  if (!p.registry) return failed("Cannot enumerate PipeWire sources");
  pw_registry_add_listener(p.registry,&p.registry_hook,&registry_events,&p);
  p.sync_seq=pw_core_sync(p.core,PW_ID_CORE,0);
  if (pw_thread_loop_start(p.loop)<0) return failed("Cannot start PipeWire loop");
  p.running=true;
  pw_thread_loop_lock(p.loop);
  timespec deadline{}; pw_thread_loop_get_time(p.loop,&deadline,1000000000);
  while (!p.synced && pw_thread_loop_timed_wait_full(p.loop,&deadline)>=0) {}
  // A second roundtrip delivers metadata bound during registry enumeration.
  auto sync=[&] {
    p.synced=false; p.sync_seq=pw_core_sync(p.core,PW_ID_CORE,0);
    pw_thread_loop_get_time(p.loop,&deadline,1000000000);
    while (!p.synced && pw_thread_loop_timed_wait_full(p.loop,&deadline)>=0) {}
    return p.synced;
  };
  sync();
  const std::string wanted=(id.empty() || id=="default")?p.default_source:id;
  const Impl::Source* source=nullptr;
  for (const auto& s:p.sources) if (s.name==wanted || s.serial==wanted) { source=&s; break; }
  if (!source && !name.empty() && !capture_pcm) for (const auto& s:p.sources)
    if (s.description==name || s.name==name) { source=&s; break; }
  if (!source) {
    pw_thread_loop_unlock(p.loop); return failed("Selected microphone has no matching PipeWire Audio/Source");
  }
  const auto target=source->serial;
  if (target.empty()) { pw_thread_loop_unlock(p.loop); return failed("Microphone target serial unavailable"); }
  p.selected_source=source->name;
  p.selected_id=source->id;
  p.node=static_cast<pw_node*>(pw_registry_bind(p.registry,source->id,PW_TYPE_INTERFACE_Node,PW_VERSION_NODE,0));
  if (!p.node) { pw_thread_loop_unlock(p.loop); return failed("Cannot inspect microphone format"); }
  static const pw_node_events node_events=[] { pw_node_events e{}; e.version=PW_VERSION_NODE_EVENTS; e.param=Impl::node_param; return e; }();
  pw_node_add_listener(p.node,&p.node_hook,&node_events,&p);
  pw_node_enum_params(p.node,0,SPA_PARAM_Format,0,1,nullptr);
  pw_node_enum_params(p.node,0,SPA_PARAM_EnumFormat,0,1,nullptr);
  if ((!sync() || !p.native.channels) && !capture_pcm) {
    pw_thread_loop_unlock(p.loop); return failed("Microphone native rate/channels unavailable");
  }
  auto* props=pw_properties_new(PW_KEY_MEDIA_TYPE,"Audio",PW_KEY_MEDIA_CATEGORY,"Capture",PW_KEY_MEDIA_ROLE,"Communication",
    PW_KEY_NODE_NAME,"omaroom-mic-meter",PW_KEY_NODE_DONT_RECONNECT,"true",
    "node.dont-fallback","true","stream.capture.sink","false","resample.disable",capture_pcm?"false":"true","channelmix.disable",capture_pcm?"false":"true",PW_KEY_NODE_LATENCY,"480/48000",nullptr);
  if (!target.empty()) pw_properties_set(props,PW_KEY_TARGET_OBJECT,target.c_str());
  p.stream=pw_stream_new(p.core,"Omaroom microphone level",props);
  if (!p.stream) { pw_thread_loop_unlock(p.loop); return failed("Cannot create microphone stream"); }
  pw_stream_add_listener(p.stream,&p.stream_hook,&stream_events,&p);
  uint8_t buffer[1024]; spa_pod_builder builder=SPA_POD_BUILDER_INIT(buffer,sizeof(buffer));
  // Bluetooth loopback sources may omit rate even in their current Format.
  // Leave it unconstrained (the builder omits zero) and use the rate delivered
  // by format_changed once PipeWire negotiates the capture stream.
  spa_audio_info_raw info=p.native; info.format=SPA_AUDIO_FORMAT_F32;
  if (capture_pcm) { info={}; info.format=SPA_AUDIO_FORMAT_S16_LE; info.rate=48000; info.channels=1; info.position[0]=SPA_AUDIO_CHANNEL_MONO; }
  const spa_pod* params[]={spa_format_audio_raw_build(&builder,SPA_PARAM_EnumFormat,&info)};
  const int result=pw_stream_connect(p.stream,PW_DIRECTION_INPUT,PW_ID_ANY,
    static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT|PW_STREAM_FLAG_MAP_BUFFERS),params,1);
  pw_thread_loop_unlock(p.loop);
  if (result<0) return failed("Cannot connect microphone stream");
  return true;
}
}
