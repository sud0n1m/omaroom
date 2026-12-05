#pragma once
#include <QString>
namespace omaroom {
// Prefer the API/invitation pwd token. Never carry host-only query credentials.
QString meetingLink(const QString& meetingId, const QString& passcode, const QString& joinUrl = {});
// Zoom web client, for meetings the SDK refuses (another account's, code 63).
// Not /j/: that redirects to zoommtg://, which Omaroom itself handles.
QString browserJoinLink(const QString& meetingId, const QString& passcode);
}
