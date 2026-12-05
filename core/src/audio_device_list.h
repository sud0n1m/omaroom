#pragma once
// Normalizes SDK audio device lists. Pure; shared by ZoomClient and tests.
//
// Verified against Linux SDK 7.1.5: device ids are PipeWire node names (pactl `name`, e.g.
// alsa_input.usb-Elgato_..analog-stereo, wavexlr-source), the same strings
// `pactl get-default-source/sink` and the PipeWire "default" metadata
// (default.audio.source/sink {"name": ...}) report. The SDK also lists a
// pseudo-entry "Same as System (<name>)" whose id repeats the default's id.
#include "zc/client.h"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace zc::detail {
inline constexpr std::string_view kSameAsSystemPrefix = "Same as System (";

inline bool same_as_system(const AudioDevice& d) { return d.name.starts_with(kSameAsSystemPrefix); }

// Removes "Same as System (X)" entries and returns the id they referred to
// (empty if none). A selected pseudo-entry moves its selection to the real
// entry with the same id; without one, the pseudo-entry becomes that entry.
inline std::string fold_same_as_system(std::vector<AudioDevice>& list) {
  std::string system;
  std::vector<AudioDevice> pseudo;
  for (auto it=list.begin();it!=list.end();) {
    if (same_as_system(*it)) { pseudo.push_back(*it); it=list.erase(it); } else ++it;
  }
  for (auto& p:pseudo) {
    if (system.empty()) system=p.id;
    auto real=std::find_if(list.begin(),list.end(),[&](const auto& d) { return d.id==p.id; });
    if (real!=list.end()) { real->is_selected=real->is_selected || p.is_selected; continue; }
    std::string name=p.name.substr(kSameAsSystemPrefix.size());
    if (name.ends_with(')')) name.pop_back();
    list.push_back({p.id,name,p.is_selected,false});
  }
  return system;
}

// Exact id match only. The PipeWire default wins; the SDK pseudo-entry is a
// fallback when PipeWire could not be read. No match leaves every flag false.
inline void mark_system_default(std::vector<AudioDevice>& list, const std::string& pipewire_default,
                                const std::string& sdk_default) {
  const std::string& wanted=pipewire_default.empty()?sdk_default:pipewire_default;
  for (auto& d:list) d.is_system_default=!wanted.empty() && d.id==wanted;
}
}
