#pragma once
#include <QObject>
#include <QSocketNotifier>
#include <QGuiApplication>
#include <wayland-client.h>
#include "idle-client-protocol.h"
#include <functional>
#include <cstring>

// A separate Wayland connection owns no surfaces and never reads Qt's event queue.
class VideoIdle final : public QObject {
 public:
  VideoIdle(QObject* parent, unsigned seconds, std::function<void(bool)> changed) : QObject(parent), changed_(std::move(changed)) {
    if (QGuiApplication::platformName()!=QStringLiteral("wayland")) return;
    timeout_=seconds*1000;
    if (!timeout_) return; // Explicit disable, useful during controlled measurements.
    display_=wl_display_connect(nullptr);
    if (!display_) return;
    registry_=wl_display_get_registry(display_);
    static const wl_registry_listener listener={global,removed};
    wl_registry_add_listener(registry_,&listener,this);
    notifier_=new QSocketNotifier(wl_display_get_fd(display_),QSocketNotifier::Read,this);
    connect(notifier_,&QSocketNotifier::activated,this,[this] {
      if (wl_display_dispatch(display_)<0) { notifier_->setEnabled(false); changed_(false); return; }
      wl_display_flush(display_);
    });
    wl_display_flush(display_);
  }
  ~VideoIdle() override {
    if (notifier_) notifier_->setEnabled(false);
    if (notification_) ext_idle_notification_v1_destroy(notification_);
    if (manager_) ext_idle_notifier_v1_destroy(manager_);
    if (seat_) wl_seat_destroy(seat_);
    if (registry_) wl_registry_destroy(registry_);
    if (display_) wl_display_disconnect(display_);
  }
 private:
  static void global(void* data,wl_registry* registry,uint32_t name,const char* interface,uint32_t version) {
    auto* self=static_cast<VideoIdle*>(data);
    if (!self->manager_ && std::strcmp(interface,"ext_idle_notifier_v1")==0)
      self->manager_=static_cast<ext_idle_notifier_v1*>(wl_registry_bind(registry,name,&ext_idle_notifier_v1_interface,std::min(version,2U)));
    if (!self->seat_ && std::strcmp(interface,"wl_seat")==0)
      self->seat_=static_cast<wl_seat*>(wl_registry_bind(registry,name,&wl_seat_interface,1));
    if (!self->notification_ && self->manager_ && self->seat_) {
      // v2 tracks input even if a video player holds a desktop idle inhibitor.
      self->notification_=ext_idle_notifier_v1_get_version(self->manager_)>=2?
          ext_idle_notifier_v1_get_input_idle_notification(self->manager_,self->timeout_,self->seat_):
          ext_idle_notifier_v1_get_idle_notification(self->manager_,self->timeout_,self->seat_);
      static const ext_idle_notification_v1_listener listener={idled,resumed};
      ext_idle_notification_v1_add_listener(self->notification_,&listener,self);
      qInfo("video-activity Wayland idle timeout=%u ms",self->timeout_);
    }
  }
  static void removed(void*,wl_registry*,uint32_t) {}
  static void idled(void* data,ext_idle_notification_v1*) { static_cast<VideoIdle*>(data)->changed_(true); }
  static void resumed(void* data,ext_idle_notification_v1*) { static_cast<VideoIdle*>(data)->changed_(false); }
  std::function<void(bool)> changed_;
  wl_display* display_=nullptr;
  wl_registry* registry_=nullptr;
  wl_seat* seat_=nullptr;
  ext_idle_notifier_v1* manager_=nullptr;
  ext_idle_notification_v1* notification_=nullptr;
  QSocketNotifier* notifier_=nullptr;
  unsigned timeout_=300000;
};
