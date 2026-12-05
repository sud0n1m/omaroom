#pragma once
// Presentation and change detection for SDK audio device lists. Pure (Qt Core
// only) so the rules are unit tested without QML.
#include "zc/client.h"
#include <QString>
#include <vector>

namespace omaroom {
struct AudioDeviceLabel {
  QString displayName;  // "Elgato Wave XLR MK.2", "Laptop microphones"
  QString detail;       // raw tail and transport: "Analog Stereo · USB"
  bool hidden = false;  // null/monitor sinks, "do not use", SDK pseudo-entries
  QString group;        // "hdmi" for HDMI/DisplayPort outputs (collapsed)
};
AudioDeviceLabel describeAudioDevice(const QString& id, const QString& name, bool input);

// What changed between two refreshes of one list, for the S1/S2 toasts.
// Fallback: the device in use (or the preference) disappeared.
// Returned: the missing preference is back (core reselects it on its own).
// Arrived: a new visible, non-HDMI device appeared; never switched to.
struct AudioDeviceChange {
  enum Kind { None, Fallback, Returned, Arrived } kind = None;
  QString id, name;          // the device that left, returned or arrived
  QString otherId, otherName; // Fallback: now in use. Returned: in use before (Undo).
};
AudioDeviceChange audioDeviceChange(const std::vector<zc::AudioDevice>& before,
                                    const std::vector<zc::AudioDevice>& after,
                                    const QString& preferredId, bool input);
}
