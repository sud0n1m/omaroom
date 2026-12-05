#pragma once
#include <string_view>
#include <string>
#include <cctype>
namespace zc {
// Quality-first product policy. Zero resolution/rate lets Zoom use its maximum
// account/device/bandwidth capability. Exact size only applies to external sources.
struct MediaSettings {
  unsigned send_resolution=0, send_fps=0;
  unsigned raw_video_memory=0, raw_share_memory=0, raw_audio_memory=0; // 0 stack, 1 heap; next SDK initialization.
  bool hd=true, original_sound=true, video_denoise=true, original_size=true;
  int share_hardware=-1, annotation_hardware=-1; // -1 SDK startup value, 0 off, 1 on.
  int noise=-1; // -1: Wave XLR None, other devices Auto; 0 Off via original input; 1..4 Auto/Low/Medium/High.
  int echo=0;   // 0 Auto, 1 Low, 2 High, 3 disabled (requires original input).
};
inline int microphone_noise_level(int preference, std::string_view device) {
  if (preference>=0) return preference;
  std::string normalized;
  for (unsigned char c:device) if (std::isalnum(c)) normalized+=static_cast<char>(std::tolower(c));
  return normalized.find("wavexlr")!=std::string::npos?0:1;
}
}
