#include "mic_mix.h"
#include "sound_send_health.h"
#include "pipewire_audio_graph.h"
#include <cassert>
#include <iostream>
int main() {
  using namespace zc; using namespace zc::detail;
  AudioBlock mic{}; mic.fill(5000); ShareAudioBlock apps{};
  for (size_t i=0;i<apps.size();i+=2) { apps[i]=12000; apps[i+1]=-4000; }
  auto mix=mix_microphone_apps(mic,apps); assert(mix[0]==9000 && mix.back()==9000);
  assert(mix_microphone_apps(mic,{})==mic); // unticking music retains full-strength voice
  mic.fill(30000); apps.fill(20000); assert(mix_microphone_apps(mic,apps)[0]==32767);
  mic.fill(-30000); apps.fill(-20000); assert(mix_microphone_apps(mic,apps)[0]==-32768);
  MonoRing ring; assert(ring.read()==AudioBlock{}); ring.push(mic);
  auto block=ring.read(); assert(block[0]==0 && block[1]==-30000);
  ring.clear(); assert(ring.read()==AudioBlock{});
  SoundSendHealth health; assert(!health.healthy());
  for (int i=0;i<50;++i) health.record(3);
  assert(!health.healthy() && health.error().find("SDKError=3")!=std::string::npos);
  health.record(0); assert(!health.healthy());
  for (int i=0;i<9;++i) health.record(0);
  assert(health.healthy() && health.error().empty());
  health.record(3); assert(!health.healthy());
  const auto graph=describe_audio_graph(R"([
    {"id":1,"type":"PipeWire:Interface:Client","info":{"props":{"application.process.id":123}}},
    {"id":2,"type":"PipeWire:Interface:Node","info":{"props":{"client.id":1,"node.name":"sdk-capture","media.class":"Stream/Input/Audio"}}},
    {"id":3,"type":"PipeWire:Interface:Node","info":{"props":{"node.name":"monitor","media.class":"Audio/Source"}}},
    {"id":4,"type":"PipeWire:Interface:Port","info":{"props":{"node.id":2,"port.name":"input_MONO"}}},
    {"id":5,"type":"PipeWire:Interface:Port","info":{"props":{"node.id":3,"port.name":"output_MONO"}}},
    {"id":6,"type":"PipeWire:Interface:Link","info":{"input-node-id":2,"input-port-id":4,"output-node-id":3,"output-port-id":5}}
  ])",123);
  assert(graph.size()==2 && graph[0].find("Stream/Input/Audio")!=std::string::npos);
  assert(graph[1].find("monitor:output_MONO -> sdk-capture:input_MONO")!=std::string::npos);
  std::cout<<"mono mix, retained voice, saturation, buffer, send health and probe graph passed\n";
}
