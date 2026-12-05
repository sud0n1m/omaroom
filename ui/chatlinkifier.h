#pragma once

#include <QRegularExpression>
#include <QString>
#include <QUrl>

// Escape the entire message before inserting our own, allowlisted markup.
inline QString linkifyChat(const QString& message) {
  QString html = message.toHtmlEscaped();
  static const QRegularExpression urls(
      QStringLiteral("(?<![\\w:/@.\\-])(?:https?://|www\\.)[^\\s<>\"']+"),
      QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
  auto matches = urls.globalMatch(message);
  qsizetype rawOffset = 0;
  qsizetype htmlOffset = 0;
  while (matches.hasNext()) {
    const auto match = matches.next();
    QString label = match.captured();
    while (!label.isEmpty() && QStringLiteral(").,!?]}:;").contains(label.back()))
      label.chop(1);
    const QString target = label.startsWith(QStringLiteral("www."), Qt::CaseInsensitive)
        ? QStringLiteral("https://") + label : label;
    const QUrl url(target, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() ||
        (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https")))
      continue;
    htmlOffset += message.mid(rawOffset, match.capturedStart() - rawOffset).toHtmlEscaped().size();
    const QString escaped = label.toHtmlEscaped();
    const QString anchor = QStringLiteral("<a href=\"%1\">%2</a>")
        .arg(target.toHtmlEscaped(), escaped);
    html.replace(htmlOffset, escaped.size(), anchor);
    htmlOffset += anchor.size();
    rawOffset = match.capturedStart() + label.size();
  }
  html.replace(QStringLiteral("\n"), QStringLiteral("<br>"));
  return html;
}
