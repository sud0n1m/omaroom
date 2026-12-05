#include "mic_meter.h"
#include <chrono>
#include <iostream>
#include <thread>
#include <cmath>
int main() {
  using namespace std::chrono_literals;
  zc::detail::MicMeter meter;
  if (!meter.start("reliability-source","")) { std::cerr << meter.error(); return 1; }
  std::cout << "READY" << std::endl;
  const auto deadline=std::chrono::steady_clock::now()+10s;
  while (meter.error().empty() && std::chrono::steady_clock::now()<deadline) std::this_thread::sleep_for(20ms);
  if (meter.error().empty() || meter.level()!=0 || !std::isfinite(meter.reading().rms_level)) return 2;
  std::cout << "REMOVED" << std::endl;
  while (std::chrono::steady_clock::now()<deadline) {
    if (meter.start("reliability-source","")) { std::cout << "RECOVERED" << std::endl; return 0; }
    std::cerr << meter.error() << std::endl;
    std::this_thread::sleep_for(100ms);
  }
  return 3;
}
