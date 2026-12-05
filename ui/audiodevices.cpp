#include "audiodevices.h"
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>

namespace omaroom {
namespace {
QString text(const std::string& s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }
QString transport(const QString& id) {
  if (id.startsWith(QLatin1String("bluez_"))) return QStringLiteral("Bluetooth");
  if (id.contains(QLatin1String(".usb-"))) return QStringLiteral("USB");
  if (id.startsWith(QLatin1String("alsa_"))) return {};
  return QStringLiteral("virtual");
}
}

AudioDeviceLabel describeAudioDevice(const QString& id, const QString& name, bool input) {
  AudioDeviceLabel label;
  const QString lower = name.toLower();
  label.hidden = lower.contains(QLatin1String("do not use")) || name.startsWith(QLatin1String("Monitor of ")) ||
                 id.endsWith(QLatin1String(".monitor")) || id.startsWith(QLatin1String("null-sink")) ||
                 id.startsWith(QLatin1String("null_sink")) || lower.startsWith(QLatin1String("null sink")) ||
                 lower.startsWith(QLatin1String("null output")) || name.startsWith(QLatin1String("Same as System ("));
  QStringList detail;
  QString display = name.trimmed();
  // PipeWire profile tails ("Analog Stereo", "Mono", "Digital Stereo (IEC958)").
  static const QRegularExpression tail(QStringLiteral(
      "\\s+((?:Analog|Digital|Pro)(?:\\s+(?:Stereo|Mono|Surround\\s+[0-9.]+|Input|Output))?(?:\\s+\\([^)]*\\))?|Mono|Stereo)$"));
  // Internal PCI codecs: "<vendor> HD Audio <port>".
  static const QRegularExpression hda(QStringLiteral("^(.*?)\\s*HD Audio\\s+(.+)$"));
  const auto pci = id.contains(QLatin1String(".pci-")) ? hda.match(display) : QRegularExpressionMatch();
  if (pci.hasMatch()) {
    QString vendor = pci.captured(1);
    vendor.remove(QRegularExpression(QStringLiteral("\\s*\\([^)]*\\)"))).remove(QStringLiteral(" Processors"));
    const QString port = pci.captured(2);
    const QString codec = (vendor.trimmed() + QStringLiteral(" HD Audio")).trimmed();
    if (port.contains(QLatin1String("HDMI")) || port.contains(QLatin1String("DisplayPort"))) {
      display = port; label.group = QStringLiteral("hdmi");
      detail << codec;
    } else {
      QString kind = port.toLower();
      if (kind == QLatin1String("mic") || kind == QLatin1String("microphone")) kind = QStringLiteral("microphones");
      if (kind == QLatin1String("speaker")) kind = QStringLiteral("speakers");
      display = QStringLiteral("Laptop ") + kind;
      detail << codec;
      if (kind.contains(QLatin1String("headphone")) || kind.contains(QLatin1String("headset"))) detail << QStringLiteral("jack");
    }
  } else {
    const auto match = tail.match(display);
    if (match.hasMatch() && match.capturedStart() > 0) {
      detail << match.captured(1);
      display = display.left(match.capturedStart()).trimmed();
    }
    if (display.startsWith(QLatin1String("Laptop "))) display = QStringLiteral("Laptop ") + display.mid(7).toLower();
    if (id == QLatin1String("omarchy_speaker_tuning")) detail << QStringLiteral("Omarchy speaker tuning");
    else if (const auto via = transport(id); !via.isEmpty()) detail << via;
  }
  if (display.isEmpty()) display = name.isEmpty() ? (input ? QStringLiteral("Microphone") : QStringLiteral("Speaker")) : name;
  label.displayName = display;
  label.detail = detail.join(QStringLiteral(" · "));
  return label;
}

AudioDeviceChange audioDeviceChange(const std::vector<zc::AudioDevice>& before,
                                    const std::vector<zc::AudioDevice>& after,
                                    const QString& preferredId, bool input) {
  AudioDeviceChange change;
  if (before.empty() || after.empty()) return change;  // First list, or SDK lists not ready.
  auto find = [](const std::vector<zc::AudioDevice>& list, const QString& id) {
    return std::find_if(list.begin(), list.end(), [&](const auto& d) { return text(d.id) == id; });
  };
  auto selected = [](const std::vector<zc::AudioDevice>& list) {
    return std::find_if(list.begin(), list.end(), [](const auto& d) { return d.is_selected; });
  };
  const auto nowUsing = selected(after);
  const auto wasUsing = selected(before);
  // S1: the device in use left. Prefer naming the preference if that is what left.
  if (wasUsing != before.end() && find(after, text(wasUsing->id)) == after.end()) {
    change.kind = AudioDeviceChange::Fallback;
    change.id = text(wasUsing->id); change.name = text(wasUsing->name);
    if (nowUsing != after.end()) { change.otherId = text(nowUsing->id); change.otherName = text(nowUsing->name); }
    return change;
  }
  // S2b: the remembered device came back (core switches back without asking).
  if (!preferredId.isEmpty() && find(before, preferredId) == before.end()) {
    if (const auto back = find(after, preferredId); back != after.end()) {
      change.kind = AudioDeviceChange::Returned;
      change.id = preferredId; change.name = text(back->name);
      if (wasUsing != before.end()) { change.otherId = text(wasUsing->id); change.otherName = text(wasUsing->name); }
      return change;
    }
  }
  // Core reselected a returning device it remembered (no saved preference).
  if (nowUsing != after.end() && find(before, text(nowUsing->id)) == before.end()) {
    change.kind = AudioDeviceChange::Returned;
    change.id = text(nowUsing->id); change.name = text(nowUsing->name);
    if (wasUsing != before.end()) { change.otherId = text(wasUsing->id); change.otherName = text(wasUsing->name); }
    return change;
  }
  // S2a: a new device to offer. Docking adds HDMI outputs and virtual sinks; skip them.
  for (const auto& d : after) {
    const QString id = text(d.id);
    if (find(before, id) != before.end() || d.is_selected) continue;
    const auto label = describeAudioDevice(id, text(d.name), input);
    if (label.hidden || label.group == QLatin1String("hdmi")) continue;
    change.kind = AudioDeviceChange::Arrived; change.id = id; change.name = text(d.name);
    return change;
  }
  return change;
}
}
