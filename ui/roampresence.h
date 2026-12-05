// Tells Roam (ro.am) that a Zoom meeting is in progress.
//
// Roam's Linux meeting detector walks the X11 window tree and matches
// "<title> [class <WM_CLASS>]" against "^Meeting \[class zoom\]$", the window
// native Zoom creates under XWayland. It then sets automatic Do Not Disturb
// with Zoom as the reason. Omaroom is a Wayland window, so Roam cannot see it.
// While active we hold an unmapped (never shown) X11 window with that title and
// class. Verified 2026-09-28 against Roam's OtherApplicationMonitor: Roam adds
// auto DND within seconds and removes it once the window is destroyed.
//
// libX11 is loaded at runtime; without it or without an X display the marker
// is simply unavailable and set() is a no-op.
#pragma once
#include <QString>

namespace omaroom {

class RoamPresence {
 public:
  RoamPresence() = default;
  RoamPresence(const RoamPresence&) = delete;
  RoamPresence& operator=(const RoamPresence&) = delete;
  ~RoamPresence();
  // Returns true when the marker state changed. `error` explains unavailability.
  bool set(bool active, QString* error = nullptr);
  bool active() const { return window_ != 0; }

 private:
  void* lib_ = nullptr;      // dlopen handle for libX11.so.6
  void* display_ = nullptr;  // Display*
  unsigned long window_ = 0; // Window
};

}  // namespace omaroom
