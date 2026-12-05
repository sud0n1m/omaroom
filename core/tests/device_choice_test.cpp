#include "zc/client.h"
#include "device_choice.h"
#include <cassert>
int main() {
  using zc::AudioDevice;
  auto selected=[](const auto& d) { return d.is_selected; };
  std::string preferred;
  std::vector<AudioDevice> list={{"laptop","Laptop",false},{"wave","Wave XLR",true}};
  assert(zc::detail::choose_device(list,preferred,selected)==1 && preferred=="wave");
  list={{"laptop","Laptop",true}};
  assert(zc::detail::choose_device(list,preferred,selected)==0 && preferred=="wave");
  list.push_back({"wave","Wave XLR",false});
  assert(zc::detail::choose_device(list,preferred,selected)==1);
  list.clear(); assert(zc::detail::choose_device(list,preferred,selected)==-1 && preferred=="wave");
  list={{"wave","Wave XLR",false}}; assert(zc::detail::choose_device(list,preferred,selected)==0);
  std::vector<zc::CameraDevice> cameras={{"obs","OBSBOT",true}}; preferred.clear();
  auto camera=[](const auto& d) { return d.is_selected; };
  assert(zc::detail::choose_device(cameras,preferred,camera)==0 && preferred=="obs");
  cameras={{"isp","ISP",true}}; assert(zc::detail::choose_device(cameras,preferred,camera)==0 && preferred=="obs");
  cameras.push_back({"obs","OBSBOT",false}); assert(zc::detail::choose_device(cameras,preferred,camera)==1);
}
