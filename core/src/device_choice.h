#pragma once
#include <string>
#include <vector>
#include <algorithm>
namespace zc::detail {
// Preferred identity is never replaced by a temporary fallback. An empty
// preference adopts the SDK-selected device at first enumeration.
template<class Device, class Selected>
int choose_device(const std::vector<Device>& devices, std::string& preferred, Selected selected) {
  auto active=std::find_if(devices.begin(),devices.end(),selected);
  if (preferred.empty() && active!=devices.end()) preferred=active->id;
  auto wanted=std::find_if(devices.begin(),devices.end(),[&](const auto& d) { return d.id==preferred; });
  if (wanted!=devices.end()) return static_cast<int>(wanted-devices.begin());
  if (active!=devices.end()) return static_cast<int>(active-devices.begin());
  return devices.empty()?-1:0;
}
}
