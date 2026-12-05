#include "pipewire_audio_graph.h"
#include <picojson.h>
#include <map>
#include <set>
namespace zc::detail {
std::vector<std::string> describe_audio_graph(const std::string& json,unsigned pid) {
  picojson::value root;
  if (!picojson::parse(root,json).empty() || !root.is<picojson::array>()) return {"PipeWire graph probe: invalid JSON"};
  auto str=[](const picojson::value& v) { if (v.is<std::string>()) return v.get<std::string>(); if (v.is<double>()) return std::to_string(static_cast<unsigned>(v.get<double>())); return std::string(); };
  std::map<std::string,picojson::value> nodes,ports;
  std::vector<picojson::value> links;
  std::set<std::string> clients,own;
  const auto& all=root.get<picojson::array>();
  for (const auto& o:all) if (str(o.get("type"))=="PipeWire:Interface:Client" &&
    str(o.get("info").get("props").get("application.process.id"))==std::to_string(pid)) clients.insert(str(o.get("id")));
  for (const auto& o:all) {
    if (!o.is<picojson::object>() || !o.get("info").is<picojson::object>()) continue;
    const auto type=str(o.get("type")),id=str(o.get("id")); const auto props=o.get("info").get("props");
    if (type=="PipeWire:Interface:Node" && props.is<picojson::object>()) {
      nodes[id]=o;
      if (clients.contains(str(props.get("client.id"))) || str(props.get("application.process.id"))==std::to_string(pid)) own.insert(id);
    } else if (type=="PipeWire:Interface:Port" && props.is<picojson::object>()) ports[id]=o;
    else if (type=="PipeWire:Interface:Link") links.push_back(o.get("info"));
  }
  auto node_name=[&](const std::string& id) { const auto it=nodes.find(id); return it==nodes.end()?id:str(it->second.get("info").get("props").get("node.name")); };
  auto endpoint=[&](const std::string& node,const std::string& port) {
    const auto it=ports.find(port); return node_name(node)+":"+(it==ports.end()?port:str(it->second.get("info").get("props").get("port.name")));
  };
  std::vector<std::string> lines;
  for (const auto& id:own) {
    const auto props=nodes.at(id).get("info").get("props");
    lines.push_back("PipeWire own node id="+id+" media.class="+str(props.get("media.class"))+" node.name="+node_name(id)+" target.object="+str(props.get("target.object"))+" node.target="+str(props.get("node.target")));
    for (const auto& [port,p]:ports) if (str(p.get("info").get("props").get("node.id"))==id) {
      bool linked=false;
      for (const auto& l:links) if (str(l.get("input-port-id"))==port || str(l.get("output-port-id"))==port) {
        linked=true;
        lines.push_back("PipeWire port "+endpoint(str(l.get("output-node-id")),str(l.get("output-port-id")))+" -> "+endpoint(str(l.get("input-node-id")),str(l.get("input-port-id"))));
      }
      if (!linked) lines.push_back("PipeWire port "+endpoint(id,port)+" unlinked");
    }
  }
  if (lines.empty()) lines.push_back("PipeWire graph probe: no nodes owned by pid="+std::to_string(pid));
  return lines;
}
}
