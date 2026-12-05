#include "themeparser.h"

#include <QStringList>

#include <algorithm>
#include <cctype>

#include <cmath>

namespace omaroom {
namespace {

bool isBareKeyChar(QChar c) {
  return c.isLetterOrNumber() || c == u'_' || c == u'-';
}

// Parses a quoted key or string starting at text[pos] (the opening quote).
// Advances pos past the closing quote. Returns false when unterminated.
bool parseQuoted(QStringView text, qsizetype& pos, QString& out) {
  const QChar quote = text[pos++];
  const bool basic = quote == u'"';
  out.clear();
  while (pos < text.size()) {
    const QChar c = text[pos++];
    if (c == quote) {
      return true;
    }
    if (basic && c == u'\\' && pos < text.size()) {
      const QChar escaped = text[pos++];
      switch (escaped.unicode()) {
        case 'n': out += u'\n'; break;
        case 't': out += u'\t'; break;
        case 'r': out += u'\r'; break;
        default: out += escaped; break;
      }
      continue;
    }
    out += c;
  }
  return false;
}

void skipSpace(QStringView text, qsizetype& pos) {
  while (pos < text.size() && (text[pos] == u' ' || text[pos] == u'\t')) {
    ++pos;
  }
}

bool atLineEnd(QStringView text, qsizetype pos) {
  skipSpace(text, pos);
  return pos >= text.size() || text[pos] == u'#';
}

bool parseKey(QStringView text, qsizetype& pos, QString& key) {
  skipSpace(text, pos);
  if (pos >= text.size()) {
    return false;
  }
  if (text[pos] == u'"' || text[pos] == u'\'') {
    return parseQuoted(text, pos, key);
  }
  const qsizetype start = pos;
  while (pos < text.size() && isBareKeyChar(text[pos])) {
    ++pos;
  }
  key = text.sliced(start, pos - start).toString();
  return !key.isEmpty();
}

int hexByte(QStringView hex, qsizetype offset) {
  bool ok = false;
  const int value = hex.sliced(offset, 2).toInt(&ok, 16);
  return ok ? value : -1;
}

bool isHex(QStringView text) {
  for (const QChar c : text) {
    if (!std::isxdigit(static_cast<unsigned char>(c.toLatin1()))) {
      return false;
    }
  }
  return !text.isEmpty();
}

QColor fromHexRgba(QStringView hex) {
  if (!isHex(hex)) {
    return {};
  }
  if (hex.size() == 3) {
    const QString expanded = QString(hex[0]) + hex[0] + hex[1] + hex[1] +
                             hex[2] + hex[2];
    return fromHexRgba(expanded);
  }
  if (hex.size() != 6 && hex.size() != 8) {
    return {};
  }
  const int alpha = hex.size() == 8 ? hexByte(hex, 6) : 255;
  return QColor(hexByte(hex, 0), hexByte(hex, 2), hexByte(hex, 4), alpha);
}

QColor fromDecimalRgba(QStringView body) {
  const QStringList parts = body.toString().split(u',');
  if (parts.size() != 3 && parts.size() != 4) {
    return {};
  }
  int channels[3] = {};
  for (int index = 0; index < 3; ++index) {
    bool ok = false;
    channels[index] = parts[index].trimmed().toInt(&ok);
    if (!ok || channels[index] < 0 || channels[index] > 255) {
      return {};
    }
  }
  double alpha = 1.0;
  if (parts.size() == 4) {
    bool ok = false;
    alpha = parts[3].trimmed().toDouble(&ok);
    if (!ok || alpha < 0.0) {
      return {};
    }
    alpha = alpha > 1.0 ? alpha / 255.0 : alpha;
  }
  QColor color(channels[0], channels[1], channels[2]);
  color.setAlphaF(static_cast<float>(std::min(alpha, 1.0)));
  return color;
}

QString stringValue(const TomlTable& table, const QString& key) {
  const auto it = table.constFind(key);
  return it != table.cend() && it->typeId() == QMetaType::QString
             ? it->toString()
             : QString();
}

double numberValue(const TomlTable& table, const QString& key,
                   double fallback) {
  const auto it = table.constFind(key);
  return it != table.cend() && it->typeId() == QMetaType::Double
             ? it->toDouble()
             : fallback;
}

QColor resolveColorValue(const QString& value, const TomlTable& colors,
                         const TomlTable& shell, int depth) {
  const QString trimmed = value.trimmed();
  if (trimmed.isEmpty() || depth > 4) {
    return {};
  }
  if (const QColor literal = parseColorLiteral(trimmed); literal.isValid()) {
    return literal;
  }
  const QString role = trimmed.toLower();
  const QString colorKey = role == u"urgent" ? QStringLiteral("red") : role;
  if (const QString named = stringValue(colors, colorKey); !named.isEmpty()) {
    return parseColorLiteral(named);
  }
  if (role.contains(u'.')) {
    if (const QString referenced = stringValue(shell, role);
        !referenced.isEmpty()) {
      return resolveColorValue(referenced, colors, shell, depth + 1);
    }
  }
  return {};
}

QColor withAlpha(QColor color, double alpha) {
  color.setAlphaF(static_cast<float>(
      std::clamp(static_cast<double>(color.alphaF()) * alpha, 0.0, 1.0)));
  return color;
}

}  // namespace

TomlTable parseToml(QStringView text) {
  TomlTable table;
  QString section;
  for (QStringView line : text.tokenize(u'\n')) {
    if (line.endsWith(u'\r')) {
      line.chop(1);
    }
    qsizetype pos = 0;
    skipSpace(line, pos);
    if (pos >= line.size() || line[pos] == u'#') {
      continue;
    }
    if (line[pos] == u'[') {
      ++pos;
      QString name;
      if (parseKey(line, pos, name)) {
        skipSpace(line, pos);
        if (pos < line.size() && line[pos] == u']' &&
            atLineEnd(line, pos + 1)) {
          section = name;
        }
      }
      continue;
    }
    QString key;
    if (!parseKey(line, pos, key)) {
      continue;
    }
    skipSpace(line, pos);
    if (pos >= line.size() || line[pos] != u'=') {
      continue;
    }
    ++pos;
    skipSpace(line, pos);
    if (pos >= line.size()) {
      continue;
    }
    const QString fullKey = section.isEmpty() ? key : section + u'.' + key;
    if (line[pos] == u'"' || line[pos] == u'\'') {
      QString value;
      if (parseQuoted(line, pos, value) && atLineEnd(line, pos)) {
        table.insert(fullKey, value);
      }
      continue;
    }
    const qsizetype start = pos;
    while (pos < line.size() && line[pos] != u'#' && line[pos] != u' ' &&
           line[pos] != u'\t') {
      ++pos;
    }
    QString number = line.sliced(start, pos - start).toString();
    number.remove(u'_');
    bool ok = false;
    const double value = number.toDouble(&ok);
    if (ok && std::isfinite(value) && atLineEnd(line, pos)) {
      table.insert(fullKey, value);
    }
  }
  return table;
}

QColor parseColorLiteral(QStringView value) {
  value = value.trimmed();
  QStringView token;
  const QString lower = value.toString().toLower();
  if (lower.startsWith(u"rgb")) {
    const qsizetype close = value.indexOf(u')');
    if (close < 0) {
      return {};
    }
    token = value.first(close + 1);
  } else {
    qsizetype end = 0;
    while (end < value.size() && !value[end].isSpace()) {
      ++end;
    }
    token = value.first(end);
  }
  if (token.startsWith(u'#')) {
    return fromHexRgba(token.sliced(1));
  }
  if (token.startsWith(u"0x", Qt::CaseInsensitive) && token.size() == 10) {
    // Hyprland legacy notation: 0xAARRGGBB.
    const QStringView hex = token.sliced(2);
    const QColor rgb = fromHexRgba(hex.sliced(2));
    const int alpha = isHex(hex) ? hexByte(hex, 0) : -1;
    if (!rgb.isValid() || alpha < 0) {
      return {};
    }
    QColor color = rgb;
    color.setAlpha(alpha);
    return color;
  }
  const qsizetype open = token.indexOf(u'(');
  if (open < 0 || !token.endsWith(u')')) {
    return {};
  }
  const QString function = token.first(open).toString().toLower();
  const QStringView body = token.sliced(open + 1, token.size() - open - 2).trimmed();
  if (function != u"rgb" && function != u"rgba") {
    return {};
  }
  if (body.contains(u',')) {
    return fromDecimalRgba(body);
  }
  if ((function == u"rgb" && body.size() == 6) ||
      (function == u"rgba" && body.size() == 8)) {
    return fromHexRgba(body);
  }
  return {};
}

QColor resolveColorValue(const QString& value, const TomlTable& colors,
                         const TomlTable& shell) {
  return resolveColorValue(value, colors, shell, 0);
}

ThemePalette fallbackPalette() {
  ThemePalette palette;
  palette.dark = true;
  palette.background = QColor(0x0a, 0x0d, 0x12);
  palette.stage = QColor(0x0a, 0x0d, 0x12);
  palette.tile = QColor(0x15, 0x1a, 0x23);
  palette.card = QColor(0x11, 0x17, 0x22);
  palette.cardBorder = QColor(0x2b, 0x36, 0x47);
  palette.controlFill = QColor(0x0b, 0x10, 0x18);
  palette.hoverFill = QColor(0x25, 0x2d, 0x3a);
  palette.hoverBorder = QColor(0x8f, 0xae, 0xff);
  palette.pressedFill = QColor(0x32, 0x3a, 0x49);
  palette.popupBackground = QColor(0x15, 0x1b, 0x25);
  palette.foreground = QColor(0xee, 0xf2, 0xf8);
  palette.lightForeground = QColor(0xc8, 0xcf, 0xdb);
  palette.brightForeground = QColor(0xf4, 0xf7, 0xfb);
  palette.darkForeground = QColor(0x69, 0x74, 0x86);
  palette.muted = QColor(0x69, 0x74, 0x86);
  palette.selection = QColor(0x25, 0x32, 0x4a);
  palette.accent = QColor(0x78, 0x9c, 0xff);
  palette.red = QColor(0xff, 0x7b, 0x87);
  palette.green = QColor(0x66, 0xdc, 0x98);
  palette.yellow = QColor(0xf0, 0xc4, 0x6b);
  palette.blue = QColor(0xae, 0xc2, 0xff);
  palette.cyan = QColor(0x8f, 0xae, 0xff);
  palette.magenta = QColor(0xd7, 0xa6, 0xff);
  palette.focusEdge = QColor(0x78, 0x9c, 0xff);
  palette.fontFamily = QStringLiteral("JetBrainsMono Nerd Font");
  palette.baseSize = 12.0;
  return palette;
}

ThemePalette resolvePalette(const TomlTable& colors, const TomlTable& shell,
                            const std::function<QString()>& fontFallback) {
  ThemePalette palette = fallbackPalette();
  const auto apply = [&](QColor& target, const QString& value) {
    if (const QColor color = resolveColorValue(value, colors, shell);
        color.isValid()) {
      target = color;
    }
  };
  // Shell surface tokens default to the values Omarchy generates when a
  // theme ships no shell.toml of its own.
  const auto applyShell = [&](QColor& target, const QString& colorKey,
                              const QString& defaultValue,
                              const QString& alphaKey, double defaultAlpha) {
    QString value = stringValue(shell, colorKey);
    if (value.isEmpty()) {
      value = defaultValue;
    }
    if (const QColor color = resolveColorValue(value, colors, shell);
        color.isValid()) {
      target = withAlpha(color, numberValue(shell, alphaKey, defaultAlpha));
    }
  };

  palette.dark = stringValue(colors, QStringLiteral("mode")).toLower() !=
                 u"light";
  apply(palette.background, QStringLiteral("background"));
  apply(palette.stage, QStringLiteral("dark_background"));
  apply(palette.tile, QStringLiteral("darker_background"));
  apply(palette.card, QStringLiteral("lighter_background"));
  apply(palette.foreground, QStringLiteral("foreground"));
  apply(palette.lightForeground, QStringLiteral("light_foreground"));
  apply(palette.brightForeground, QStringLiteral("bright_foreground"));
  apply(palette.darkForeground, QStringLiteral("dark_foreground"));
  apply(palette.muted, QStringLiteral("muted"));
  apply(palette.selection, QStringLiteral("selection"));
  apply(palette.accent, QStringLiteral("accent"));
  apply(palette.red, QStringLiteral("red"));
  apply(palette.green, QStringLiteral("green"));
  apply(palette.yellow, QStringLiteral("yellow"));
  apply(palette.blue, QStringLiteral("blue"));
  apply(palette.cyan, QStringLiteral("cyan"));
  apply(palette.magenta, QStringLiteral("magenta"));
  apply(palette.focusEdge, QStringLiteral("hyprland_active_border"));

  applyShell(palette.cardBorder, QStringLiteral("controls.normal-border"),
             QStringLiteral("foreground"),
             QStringLiteral("controls.normal-border-alpha"), 0.4);
  applyShell(palette.controlFill, QStringLiteral("controls.normal-color"),
             QStringLiteral("foreground"),
             QStringLiteral("controls.normal-fill-alpha"), 0.04);
  applyShell(palette.hoverFill, QStringLiteral("controls.hover-cursor-color"),
             QStringLiteral("foreground"),
             QStringLiteral("controls.hover-cursor-fill-alpha"), 0.08);
  applyShell(palette.hoverBorder,
             QStringLiteral("controls.hover-cursor-border"),
             QStringLiteral("foreground"),
             QStringLiteral("controls.hover-cursor-border-alpha"), 0.25);
  applyShell(palette.pressedFill, QStringLiteral("controls.normal-color"),
             QStringLiteral("foreground"),
             QStringLiteral("controls.pressed-fill-alpha"), 0.22);
  applyShell(palette.popupBackground, QStringLiteral("popups.background"),
             QStringLiteral("background"),
             QStringLiteral("popups.background-alpha"), 1.0);

  QString family = stringValue(shell, QStringLiteral("font.family")).trimmed();
  if (family.isEmpty() && fontFallback) {
    family = fontFallback().trimmed();
  }
  if (!family.isEmpty()) {
    palette.fontFamily = family;
  }
  const double baseSize =
      numberValue(shell, QStringLiteral("font.base-size"), palette.baseSize);
  if (baseSize >= 1.0) {
    palette.baseSize = baseSize;
  }
  return palette;
}

}  // namespace omaroom
