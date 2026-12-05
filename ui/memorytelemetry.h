#pragma once
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>

namespace omaroom {
class MemoryTelemetry {
  std::optional<long long> faults_;
  static std::string read(const std::filesystem::path& path) {
    std::ifstream f(path); return {std::istreambuf_iterator<char>(f),{}};
  }
  static std::map<std::string,long long> kb(const std::string& text) {
    std::map<std::string,long long> values;
    std::istringstream input(text);
    for (std::string line;std::getline(input,line);) {
      std::istringstream row(line); std::string key; long long value;
      if (row>>key>>value) values[key]=value;
    }
    return values;
  }
 public:
  void reset() { faults_.reset(); }
  std::string sample(const std::filesystem::path& proc="/proc", const std::filesystem::path& sys="/sys") {
    std::ostringstream out;
    auto field=[&](const std::string& name, auto value) { out<<name<<'='<<value<<' '; };
    auto mem=kb(read(proc/"meminfo")), process=kb(read(proc/"self/smaps_rollup"));
    auto emit_kb=[&](auto& values,const char* key,const char* name) {
      if (values.contains(key)) field(name,values[key]); else field(name,"unknown");
    };
    emit_kb(mem,"MemAvailable:","mem_available_kb");
    if (mem.contains("SwapTotal:") && mem.contains("SwapFree:")) field("swap_used_kb",mem["SwapTotal:"]-mem["SwapFree:"]);
    else field("swap_used_kb","unknown");
    emit_kb(process,"Rss:","rss_kb"); emit_kb(process,"Pss:","pss_kb");
    std::map<std::string,std::string> psi;
    std::istringstream pressure(read(proc/"pressure/memory"));
    for (std::string line;std::getline(pressure,line);) {
      std::istringstream row(line); std::string kind,token; row>>kind;
      while (row>>token) if (token.starts_with("avg10=")) psi[kind]=token.substr(6);
    }
    for (const auto* kind:{"some","full"}) field(std::string("psi_")+kind+"_avg10",psi.contains(kind)?psi[kind]:"unknown");
    long long logical=0,physical=0; bool valid=true;
    std::error_code ec;
    auto entries=std::filesystem::directory_iterator(sys/"block",ec);
    if (ec) valid=false;
    for (const auto& entry:entries) if (entry.path().filename().string().starts_with("zram")) {
      long long original,compressed,total;
      std::istringstream stats(read(entry.path()/"mm_stat"));
      if (stats>>original>>compressed>>total) { logical+=original; physical+=total; } else valid=false;
    }
    if (valid) { field("zram_used_kb",logical/1024); field("zram_mem_used_kb",physical/1024); }
    else { field("zram_used_kb","unknown"); field("zram_mem_used_kb","unknown"); }
    const auto stat=read(proc/"self/stat");
    const auto end=stat.rfind(')');
    std::optional<long long> faults;
    if (end!=std::string::npos) {
      std::istringstream values(stat.substr(end+1)); std::string token;
      for (int i=0;i<=9 && values>>token;++i) if (i==9) {
        try { faults=std::stoll(token); } catch (...) {}
      }
    }
    if (faults && faults_ && *faults>=*faults_) field("major_faults_delta",*faults-*faults_);
    else field("major_faults_delta","unknown");
    faults_=faults;
    return out.str();
  }
};
}
