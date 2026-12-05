#include "perf_options.h"
#include "zc/media_settings.h"
#include <cassert>
#include <vector>
int main() {
  assert(zc::microphone_noise_level(-1,"Elgato Wave XLR")==0);
  assert(zc::microphone_noise_level(-1,"Elgato Wave:XLR Mono")==0);
  assert(zc::microphone_noise_level(-1,"Built-in microphone")==1);
  assert(zc::microphone_noise_level(4,"Wave XLR")==4);
  assert(zc::microphone_noise_level(0,"Built-in microphone")==0);
  std::vector<std::string> messages;
  auto log=[&](const std::string& message) { messages.push_back(message); };
  unsetenv("OMAROOM_TEST_CHOICE");
  assert(!zc::detail::perf_choice("OMAROOM_TEST_CHOICE",{"0","1"},log));
  assert(messages.empty());
  setenv("OMAROOM_TEST_CHOICE","0",1);
  assert(zc::detail::perf_choice("OMAROOM_TEST_CHOICE",{"0","1"},log)==0);
  setenv("OMAROOM_TEST_CHOICE","1junk",1);
  assert(!zc::detail::perf_choice("OMAROOM_TEST_CHOICE",{"0","1"},log));
  assert(messages.back().find("invalid")!=std::string::npos);
}
