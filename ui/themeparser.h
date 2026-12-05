#pragma once

#include <QColor>
#include <QHash>
#include <QString>
#include <QStringView>
#include <QVariant>

#include <functional>

namespace omaroom {

// Flat view of a TOML document restricted to the subset Omarchy renders:
// comments, [section] headers, and key = "string" | number. Keys are stored
// as "section.key" ("key" before the first header). Strings are QString and
// numbers are double; any other value is ignored.
using TomlTable = QHash<QString, QVariant>;

TomlTable parseToml(QStringView text);

// Parses a single color literal: #RGB, #RRGGBB, #RRGGBBAA, 0xAARRGGBB,
// rgb(RRGGBB), rgba(RRGGBBAA), rgb(r, g, b) or rgba(r, g, b, a). A Hyprland
// gradient ("rgba(..) rgba(..) 45deg") yields its first stop. Returns an
// invalid QColor for anything else.
QColor parseColorLiteral(QStringView value);

// Every role in the docs/THEMING.md mapping table, already resolved.
struct ThemePalette {
  bool dark = true;
  QColor background;
  QColor stage;              // dark_background
  QColor tile;               // darker_background
  QColor card;               // lighter_background
  QColor cardBorder;         // controls.normal-border at normal-border-alpha
  QColor controlFill;        // controls.normal-color at normal-fill-alpha
  QColor hoverFill;          // controls.hover-cursor-color at fill-alpha
  QColor hoverBorder;        // controls.hover-cursor-border at border-alpha
  QColor pressedFill;        // controls.hover-cursor-color at pressed-fill-alpha
  QColor popupBackground;    // popups.background at background-alpha
  QColor foreground;
  QColor lightForeground;
  QColor brightForeground;
  QColor darkForeground;
  QColor muted;
  QColor selection;
  QColor accent;
  QColor red;
  QColor green;
  QColor yellow;
  QColor blue;
  QColor cyan;
  QColor magenta;
  QColor focusEdge;          // first stop of hyprland_active_border
  QString fontFamily;
  double baseSize = 12.0;

  bool operator==(const ThemePalette&) const = default;
};

// Built-in dark palette used for any role the theme files do not provide.
ThemePalette fallbackPalette();

// Resolves a shell.toml style value: a color literal or gradient, a role
// name (foreground, accent, urgent, muted, background, or any colors.toml
// key), or a "section.key" reference into shell.toml. Invalid if unresolved.
QColor resolveColorValue(const QString& value, const TomlTable& colors,
                         const TomlTable& shell);

// Builds the palette from parsed colors.toml and shell.toml. Missing or
// unparsable entries keep the fallback value. fontFallback supplies the
// family when shell.toml has no [font] family (e.g. `omarchy font current`).
ThemePalette resolvePalette(const TomlTable& colors, const TomlTable& shell,
                            const std::function<QString()>& fontFallback);

}  // namespace omaroom
