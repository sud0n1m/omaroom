#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace zc {
struct VideoBudgetTile {
  uint32_t id, requested;
  uint64_t pixels;
  bool speaking;
};
// Units are 90p equivalents (360p costs 16). The default is the conservative
// incident-derived budget of five 360p streams; VideoCapacity lowers it when
// the SDK refuses subscriptions. Reserve 90p for everyone, then share 180p
// before prioritising upgrades. This is an application policy, not a
// documented Zoom capacity guarantee.
constexpr int kVideoBudgetUnits=80;
inline std::vector<VideoBudgetTile> allocate_video_budget(std::vector<VideoBudgetTile> tiles,
                                                          int units=kVideoBudgetUnits) {
  std::sort(tiles.begin(), tiles.end(), [](const auto& a, const auto& b) {
    if (a.speaking != b.speaking) return a.speaking;
    if (a.pixels != b.pixels) return a.pixels > b.pixels;
    return a.id < b.id;
  });
  auto cost=[](uint32_t height) { return height * height / (90U * 90U); };
  int remaining=std::max(0,units-static_cast<int>(tiles.size()));
  std::vector<uint32_t> requested;
  for (auto& tile:tiles) { requested.push_back(tile.requested); tile.requested=90; }
  bool high=false;
  for (uint32_t level:{180U,360U,720U,1080U})
    for (size_t i=0;i<tiles.size();++i) {
      auto& tile=tiles[i];
      const int extra=static_cast<int>(cost(level)-cost(tile.requested));
      if (requested[i]>=level && extra<=remaining && (level<=360 || !high)) {
        remaining-=extra; tile.requested=level;
        if (level>360) high=true;
      }
    }
  return tiles;
}

// Learned remote video budget. On 2026-12-04 the SDK refused a 90p
// subscription with four remote 360p and two 180p streams admitted (72
// units) and admitted it once one 360p stream fell to 180p (62 units), so 80
// units can be too many. A refusal costs one 360p->180p step (12 units), at
// most once per kShrinkMs so the downgrade and the next retry land first.
// The budget grows back a step every kGrowMs without refusals. The floor
// (two 360p streams) bounds the damage if a refusal is not really capacity.
struct VideoCapacity {
  static constexpr int kStep=12, kFloor=32;
  static constexpr int64_t kShrinkMs=5000, kGrowMs=60000;
  int units=kVideoBudgetUnits;
  int64_t changed_ms=0;
  bool shrink(int64_t now_ms) {
    if (units<=kFloor || (units<kVideoBudgetUnits && now_ms-changed_ms<kShrinkMs)) return false;
    units=std::max(kFloor,units-kStep); changed_ms=now_ms; return true;
  }
  bool grow(int64_t now_ms) {
    if (units>=kVideoBudgetUnits || now_ms-changed_ms<kGrowMs) return false;
    units=std::min(kVideoBudgetUnits,units+kStep); changed_ms=now_ms; return true;
  }
  void reset() { units=kVideoBudgetUnits; changed_ms=0; }
};
} // namespace zc
