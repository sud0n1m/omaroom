#include "meetinglink.h"
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
namespace omaroom {
QString meetingLink(const QString& meetingId, const QString& passcode, const QString& joinUrl) {
  if (!QRegularExpression(QStringLiteral("^[0-9]{9,13}$")).match(meetingId).hasMatch()) return {};
  const QUrl source(joinUrl);
  const QString host = source.host().toLower();
  QString token = passcode;
  QString base = QStringLiteral("https://zoom.us/j/") + meetingId;
  if (source.scheme() == QStringLiteral("https") && source.userInfo().isEmpty() &&
      (host == QStringLiteral("zoom.us") || host.endsWith(QStringLiteral(".zoom.us"))) &&
      source.path() == QStringLiteral("/j/") + meetingId) {
    base = QStringLiteral("https://") + host + source.path();
    const QUrlQuery query(source);
    if (query.hasQueryItem(QStringLiteral("pwd"))) token = query.queryItemValue(QStringLiteral("pwd"), QUrl::FullyDecoded);
  }
  if (!token.isEmpty()) base += QStringLiteral("?pwd=") + QString::fromLatin1(QUrl::toPercentEncoding(token));
  return base;
}
QString browserJoinLink(const QString& meetingId, const QString& passcode) {
  if (!QRegularExpression(QStringLiteral("^[0-9]{9,13}$")).match(meetingId).hasMatch()) return {};
  QString link = QStringLiteral("https://app.zoom.us/wc/join/") + meetingId;
  if (!passcode.isEmpty()) link += QStringLiteral("?pwd=") + QString::fromLatin1(QUrl::toPercentEncoding(passcode));
  return link;
}
}
