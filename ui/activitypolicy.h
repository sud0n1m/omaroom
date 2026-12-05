#pragma once
#include <QString>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>

namespace omaroom {
// Empty reason means active. Only logind LockedHint is a confirmed lock.
inline QString idlePauseReason(bool inMeeting, bool idleEnabled, bool inputIdle,
                               bool sessionIdle, bool screenSaver, bool confirmedLock) {
  if (confirmedLock) return "locked";
  if (inMeeting || !idleEnabled) return {};
  if (screenSaver) return "session-idle";
  if (sessionIdle) return "session-idle";
  if (inputIdle) return "input-idle";
  return {};
}
}

namespace omaroom {
inline QRect clientBounds(const QJsonObject& client) {
  const auto at=client["at"].toArray(), size=client["size"].toArray();
  return {at.at(0).toInt(),at.at(1).toInt(),size.at(0).toInt(),size.at(1).toInt()};
}
struct VisibilityVerdict { QString reason; QJsonObject own, covering; };
inline bool portalPicker(const QJsonObject& client) {
  const auto name=client["class"].toString().toLower();
  const auto title=client["title"].toString().toLower();
  return name.contains("xdg-desktop-portal") || name.contains("screencast") ||
      name.contains("org.freedesktop.impl.portal") || name.contains("hyprland-share-picker") ||
      name.contains("screen-share") || name.contains("screensharing") ||
      title.contains("screen sharing picker") || title.contains("screenshare picker");
}
inline VisibilityVerdict visibilityVerdict(const QJsonArray& clients, const QJsonArray& monitors,
                                           const QJsonObject& active, qint64 pid) {
  VisibilityVerdict verdict;
  for (const auto& value:clients) {
    const auto own=value.toObject();
    if (own["pid"].toInteger()!=pid) continue;
    verdict.own=own;
    if (own["hidden"].toBool()) { verdict.reason="minimized"; return verdict; }
    // Workspaces belong to outputs, but clients/monitors are separate IPC
    // snapshots. During a drag/hotplug the client monitor can lag migration.
    // A workspace active on any powered output is sufficient to stay awake.
    const auto workspace=own["workspace"].toObject().value("id");
    bool found=false, visible=false;
    for (const auto& m:monitors) {
      const auto monitor=m.toObject();
      if (monitor["id"]==own["monitor"]) found=true;
      if (!monitor["dpmsStatus"].toBool(true)) continue;
      if (workspace==monitor["activeWorkspace"].toObject()["id"] ||
          workspace==monitor["specialWorkspace"].toObject()["id"] ||
          (own["pinned"].toBool() && monitor["id"]==own["monitor"])) visible=true;
    }
    if (!found || workspace.isUndefined() || workspace.isNull()) return verdict;
    if (!visible) { verdict.reason="workspace-hidden"; return verdict; }
    const auto ours=clientBounds(own);
    if (ours.isEmpty()) return verdict;
    for (const auto& otherValue:clients) {
      const auto other=otherValue.toObject();
      if (other["address"]==own["address"] || other["monitor"]!=own["monitor"] ||
          other["hidden"].toBool() || portalPicker(other) ||
          (!other["pinned"].toBool() && other["workspace"].toObject()["id"]!=own["workspace"].toObject()["id"])) continue;
      const auto cover=clientBounds(other), overlap=ours.intersected(cover);
      const double coverage=double(overlap.width())*overlap.height()/(double(ours.width())*ours.height());
      if (coverage<0.9) continue;
      const bool focused=other["address"]==active["address"];
      if (other["fullscreen"].toInt()!=0 && (focused ||
          (!own["floating"].toBool() && !own["pinned"].toBool() && own["fullscreen"].toInt()==0)))
        verdict.reason="occluded-fullscreen";
      else if (focused && other["floating"].toBool() && cover.contains(ours))
        verdict.reason="occluded-floating";
      if (!verdict.reason.isEmpty()) { verdict.covering=other; return verdict; }
    }
    break;
  }
  return verdict; // Missing/failed IPC is visible.
}
struct HiddenDebounce {
  QString candidate;
  qint64 since=0;
  bool update(const QString& reason, const QString& cover, qint64 now) {
    if (reason.isEmpty()) { candidate.clear(); return false; }
    const QString key=reason+":"+cover;
    if (candidate!=key) { candidate=key; since=now; }
    const int delay=(reason=="workspace-hidden" || reason=="minimized")?1000:3000;
    return now-since>=delay;
  }
};
}
