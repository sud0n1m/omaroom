#include "memorytelemetry.h"
#include <cassert>
#include <unistd.h>
int main() {
  namespace fs=std::filesystem;
  const auto root=fs::temp_directory_path()/("omaroom-mem-test-"+std::to_string(getpid()));
  fs::create_directories(root/"proc/self"); fs::create_directories(root/"proc/pressure");
  fs::create_directories(root/"sys/block/zram0");
  std::ofstream(root/"proc/meminfo")<<"MemAvailable: 3000000 kB\nSwapTotal: 25000000 kB\nSwapFree: 2000000 kB\n";
  std::ofstream(root/"proc/self/smaps_rollup")<<"Rss: 400000 kB\nPss: 300000 kB\n";
  std::ofstream(root/"proc/pressure/memory")<<"some avg10=12.50 avg60=4\nfull avg10=2.00 avg60=1\n";
  std::ofstream(root/"sys/block/zram0/mm_stat")<<"2048000 512000 614400 0 0 0\n";
  std::ofstream(root/"proc/self/stat")<<"42 (name with ) spaces) S 0 0 0 0 0 0 0 0 123 0 0\n";
  omaroom::MemoryTelemetry memory;
  const auto first=memory.sample(root/"proc",root/"sys");
  for (const auto* expected:{"mem_available_kb=3000000", "swap_used_kb=23000000", "rss_kb=400000", "pss_kb=300000", "psi_some_avg10=12.50", "psi_full_avg10=2.00", "zram_used_kb=2000", "zram_mem_used_kb=600", "major_faults_delta=unknown"}) assert(first.find(expected)!=std::string::npos);
  std::ofstream(root/"proc/self/stat")<<"42 (name) S 0 0 0 0 0 0 0 0 130 0 0\n";
  assert(memory.sample(root/"proc",root/"sys").find("major_faults_delta=7")!=std::string::npos);
  fs::remove_all(root);
  auto missing=memory.sample(root/"proc",root/"sys");
  assert(missing.find("rss_kb=unknown")!=std::string::npos);
  assert(missing.find("zram_used_kb=unknown")!=std::string::npos);
  assert(missing.find("psi_some_avg10=unknown")!=std::string::npos);
}
