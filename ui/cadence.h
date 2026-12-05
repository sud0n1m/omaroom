#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
namespace omaroom {
// Fixed storage on the hot path. Counts/max cover the whole interval; quantiles
// cover the most recent 2048 observations (34 seconds even at 60 Hz).
struct Cadence {
  std::array<double,2048> values{};
  uint64_t count=0;
  double maximum=0;
  void add(double value) { values[count++%values.size()]=value; maximum=std::max(maximum,value); }
  double percentile(double p) const {
    auto sorted=values;
    const auto n=std::min<uint64_t>(count,values.size());
    if (!n) return 0;
    std::sort(sorted.begin(),sorted.begin()+n);
    return sorted[static_cast<size_t>(double(n-1)*p)];
  }
  void clear() { count=0; maximum=0; }
};
struct PatternCounters {
  int previous=-1;
  uint64_t decoded=0, invalid=0, dropped=0, duplicated=0, resets=0;
  Cadence gaps;
  void add(int counter) {
    if (counter<0) { ++invalid; return; }
    ++decoded;
    if (previous>=0) {
      const unsigned delta=(counter-previous)&65535;
      if (delta==0) ++duplicated;
      else if (delta<32768) { dropped+=delta-1; gaps.add(delta); }
      else ++resets; // restart/out-of-order; never invent 65k losses
    }
    previous=counter;
  }
  void clear() { const int p=previous; *this={}; previous=p; }
};
}
