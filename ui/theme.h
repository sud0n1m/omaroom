#pragma once

#include "themeparser.h"

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

// Live Omarchy theme exposed to QML as the `Theme` singleton. Reads
// <stateDir>/theme/colors.toml and shell.toml, and re-reads them (debounced)
// whenever the theme directory or <stateDir>/theme.name changes.
class Theme : public QObject {
  Q_OBJECT
  Q_PROPERTY(int radius READ radius CONSTANT)
  Q_PROPERTY(bool dark READ dark NOTIFY changed)
  Q_PROPERTY(QString themeName READ themeName NOTIFY changed)
  Q_PROPERTY(QColor background READ background NOTIFY changed)
  Q_PROPERTY(QColor stage READ stage NOTIFY changed)
  Q_PROPERTY(QColor tile READ tile NOTIFY changed)
  Q_PROPERTY(QColor card READ card NOTIFY changed)
  Q_PROPERTY(QColor cardBorder READ cardBorder NOTIFY changed)
  Q_PROPERTY(QColor controlFill READ controlFill NOTIFY changed)
  Q_PROPERTY(QColor hoverFill READ hoverFill NOTIFY changed)
  Q_PROPERTY(QColor hoverBorder READ hoverBorder NOTIFY changed)
  Q_PROPERTY(QColor pressedFill READ pressedFill NOTIFY changed)
  Q_PROPERTY(QColor popupBackground READ popupBackground NOTIFY changed)
  Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
  Q_PROPERTY(QColor lightForeground READ lightForeground NOTIFY changed)
  Q_PROPERTY(QColor brightForeground READ brightForeground NOTIFY changed)
  Q_PROPERTY(QColor darkForeground READ darkForeground NOTIFY changed)
  Q_PROPERTY(QColor muted READ muted NOTIFY changed)
  Q_PROPERTY(QColor selection READ selection NOTIFY changed)
  Q_PROPERTY(QColor accent READ accent NOTIFY changed)
  Q_PROPERTY(QColor red READ red NOTIFY changed)
  Q_PROPERTY(QColor error READ red NOTIFY changed)
  Q_PROPERTY(QColor green READ green NOTIFY changed)
  Q_PROPERTY(QColor yellow READ yellow NOTIFY changed)
  Q_PROPERTY(QColor blue READ blue NOTIFY changed)
  Q_PROPERTY(QColor cyan READ cyan NOTIFY changed)
  Q_PROPERTY(QColor magenta READ magenta NOTIFY changed)
  Q_PROPERTY(QColor focusEdge READ focusEdge NOTIFY changed)
  Q_PROPERTY(QColor transparent READ transparent CONSTANT)
  Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY changed)
  Q_PROPERTY(qreal baseSize READ baseSize NOTIFY changed)
  // Omarchy's shell type scale, derived from [font] base-size.
  Q_PROPERTY(int caption READ caption NOTIFY changed)
  Q_PROPERTY(int bodySmall READ bodySmall NOTIFY changed)
  Q_PROPERTY(int body READ body NOTIFY changed)
  Q_PROPERTY(int subtitle READ subtitle NOTIFY changed)
  Q_PROPERTY(int title READ title NOTIFY changed)
  Q_PROPERTY(int heading READ heading NOTIFY changed)
  Q_PROPERTY(int display READ display NOTIFY changed)

 public:
  using FontProvider = std::function<QString()>;

  explicit Theme(QString stateDir = defaultStateDir(),
                 FontProvider fontProvider = omarchyFontCurrent,
                 QObject* parent = nullptr, bool asyncLoad = false);

  // $XDG_STATE_HOME/omarchy/current, defaulting to ~/.local/state.
  static QString defaultStateDir();
  // Output of `omarchy font current`, or empty when unavailable.
  static QString omarchyFontCurrent();

  const omaroom::ThemePalette& palette() const { return palette_; }
  QStringList watchedPaths() const;

  int radius() const { return 0; }
  bool dark() const { return palette_.dark; }
  QString themeName() const { return themeName_; }
  QColor background() const { return palette_.background; }
  QColor stage() const { return palette_.stage; }
  QColor tile() const { return palette_.tile; }
  QColor card() const { return palette_.card; }
  QColor cardBorder() const { return palette_.cardBorder; }
  QColor controlFill() const { return palette_.controlFill; }
  QColor hoverFill() const { return palette_.hoverFill; }
  QColor hoverBorder() const { return palette_.hoverBorder; }
  QColor pressedFill() const { return palette_.pressedFill; }
  QColor popupBackground() const { return palette_.popupBackground; }
  QColor foreground() const { return palette_.foreground; }
  QColor lightForeground() const { return palette_.lightForeground; }
  QColor brightForeground() const { return palette_.brightForeground; }
  QColor darkForeground() const { return palette_.darkForeground; }
  QColor muted() const { return palette_.muted; }
  QColor selection() const { return palette_.selection; }
  QColor accent() const { return palette_.accent; }
  QColor red() const { return palette_.red; }
  QColor green() const { return palette_.green; }
  QColor yellow() const { return palette_.yellow; }
  QColor blue() const { return palette_.blue; }
  QColor cyan() const { return palette_.cyan; }
  QColor magenta() const { return palette_.magenta; }
  QColor focusEdge() const { return palette_.focusEdge; }
  QColor transparent() const { return QColor(Qt::transparent); }
  QString fontFamily() const { return palette_.fontFamily; }
  qreal baseSize() const { return palette_.baseSize; }
  int caption() const { return scaled(10.0); }
  int bodySmall() const { return scaled(11.0); }
  int body() const { return scaled(12.0); }
  int subtitle() const { return scaled(13.0); }
  int title() const { return scaled(14.0); }
  int heading() const { return scaled(16.0); }
  int display() const { return scaled(24.0); }

  // Returns color with its alpha multiplied by alpha (0..1).
  Q_INVOKABLE QColor alpha(const QColor& color, qreal alpha) const;

 public slots:
  void reload();

 signals:
  void changed();

 private:
  int scaled(double sizeAtBase12) const;
  void rewatch();

  QString stateDir_;
  FontProvider fontProvider_;
  bool asyncLoad_ = false;
  unsigned loadGeneration_ = 0;
  QFileSystemWatcher watcher_;
  QTimer debounce_;
  omaroom::ThemePalette palette_;
  QString themeName_;
};
