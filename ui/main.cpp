#include "appcontroller.h"
#include "graphicsbackend.h"
#include <rhi/qrhi.h>
#include <unistd.h>
#include "theme.h"
#include "yuvvideoitem.h"

#include <QCommandLineParser>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QQuickWindow>
#include <private/qvulkandefaultinstance_p.h>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QTimer>

#include <string_view>
#include "perf.h"
#include "smoothness.h"
#include "windowactivity.h"

namespace {

// Keeps the application font (used by anything outside the QML window's
// font inheritance) in step with the live Omarchy theme.
void applyThemeFont(const Theme& theme) {
  QFont font(theme.fontFamily());
  font.setPixelSize(theme.body());
  QGuiApplication::setFont(font);
}

}  // namespace

int runApplication(int argc, char* argv[]) {
  omaroom::PhaseClock::instance();
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    bool commandLineOnly = false;
    for (int index = 1; index < argc; ++index) {
      const std::string_view argument(argv[index]);
      commandLineOnly = commandLineOnly || argument == "--help" ||
                        argument == "-h" || argument == "--help-all" ||
                        argument == "--version" || argument == "-v";
    }
    qputenv("QT_QPA_PLATFORM",
            commandLineOnly && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
                ? "offscreen"
                : "wayland");
  }
  // The Zoom SDK delivers callbacks on the default GLib main context, pumped by
  // ZoomClient's worker thread. Qt's GLib dispatcher would own that context on
  // this thread and starve the SDK (docs/DECISIONS.md), so use Qt's
  // own dispatcher.
  qputenv("QT_NO_GLIB", "1");
  // Keep the measured basic loop. Renderer preference is read before Qt exists;
  // an explicit RHI environment override remains authoritative.
  qputenv("QSG_RENDER_LOOP", "basic");
  auto graphics = omaroom::selectGraphicsBackend();
  const bool retried = qEnvironmentVariableIsSet("OMAROOM_GRAPHICS_RETRY_SOURCE");
  if (retried) graphics.source = qEnvironmentVariable("OMAROOM_GRAPHICS_RETRY_SOURCE");
  qputenv("QSG_RHI_BACKEND", graphics.backend.toUtf8());
  bool earlyFake = false, commandOnly = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    earlyFake |= arg == "--fake";
    commandOnly |= arg == "--help" || arg == "-h" || arg == "--help-all" || arg == "--version";
    if (arg == "--fake-scenario" && i + 1 < argc) qputenv("OMAROOM_FAKE_SCENARIO", argv[i + 1]);
    if (arg.starts_with("--fake-scenario=")) qputenv("OMAROOM_FAKE_SCENARIO", argv[i] + 16);
  }
  auto startup = commandOnly ? std::shared_ptr<AppStartup>{} : std::make_shared<AppStartup>(earlyFake);
  QGuiApplication application(argc, argv);
  const auto qtCreated = omaroom::PhaseClock::instance().now();
  QGuiApplication::setApplicationName(QStringLiteral("Omaroom"));
  QGuiApplication::setOrganizationName(QStringLiteral("Omaroom"));
  QGuiApplication::setDesktopFileName(QStringLiteral("omaroom"));
  QGuiApplication::setWindowIcon(
      QIcon(QStringLiteral(":/icons/omaroom.svg")));

  QCommandLineParser parser;
  parser.setApplicationDescription(
      QStringLiteral("Single-window native Wayland Zoom Meeting SDK client"));
  parser.addHelpOption();
  const QCommandLineOption fakeOption(
      QStringLiteral("fake"), QStringLiteral("Use the synthetic meeting backend"));
  const QCommandLineOption autoJoinOption(
      QStringLiteral("auto-join"),
      QStringLiteral("Join the synthetic meeting after the window opens"));
  const QCommandLineOption scenarioOption(QStringLiteral("fake-scenario"),
      QStringLiteral("Synthetic recovery: reconnect, reconnect-fail, waiting, locked, devices, nonhost, share-audio-failure"), QStringLiteral("scenario"));
  parser.addOption(scenarioOption);
  parser.addOption(fakeOption);
  parser.addOption(autoJoinOption);
  parser.addPositionalArgument(
      QStringLiteral("meeting-url"),
      QStringLiteral("Zoom meeting URL used to prefill the join form"),
      QStringLiteral("[meeting-url]"));
  parser.process(application);

  if (parser.isSet(scenarioOption)) {
    const auto scenario = parser.value(scenarioOption);
    if (!parser.isSet(fakeOption) || !QStringList{"reconnect", "reconnect-fail", "waiting", "locked", "devices", "nonhost", "share-audio-failure"}.contains(scenario)) parser.showHelp(2);
  }
  AppController controller(parser.isSet(fakeOption), nullptr, {}, true, startup);
  controller.qtAppCreated(qtCreated);
  if (!parser.positionalArguments().isEmpty()) controller.launchLink(parser.positionalArguments().constFirst());
  Theme theme(Theme::defaultStateDir(), Theme::omarchyFontCurrent, nullptr, true);
  applyThemeFont(theme);
  QObject::connect(&theme, &Theme::changed, &application,
                   [&theme] { applyThemeFont(theme); });

  qmlRegisterType<I420VideoItem>("Omaroom", 1, 0, "I420Video");
  qmlRegisterSingletonInstance("Omaroom", 1, 0, "Theme", &theme);

  // Qt 6.11 can dereference a null default Vulkan instance before emitting
  // sceneGraphError. Validate Qt's own instance before any window exists.
  // Like QRhi, this private API requires matching Qt headers/libraries.
  if (graphics.backend == "vulkan" && qEnvironmentVariable("QT_QUICK_BACKEND") != "software" &&
      !QVulkanDefaultInstance::instance()) {
    const auto fallback = omaroom::fallbackGraphicsBackend(graphics.backend, false, retried);
    controller.logTelemetry("render-error", QString("backend=vulkan fallback=%1 stage=instance")
        .arg(fallback.isEmpty() ? "none" : fallback));
    if (fallback.isEmpty()) return 1;
    qputenv("QSG_RHI_BACKEND", fallback.toUtf8());
    qputenv("OMAROOM_GRAPHICS_RETRY_SOURCE", graphics.source.toUtf8());
    return 78;
  }
  QQmlApplicationEngine engine;
  engine.rootContext()->setContextProperty(QStringLiteral("meetingController"),
                                           &controller);
  const QStringList positionalArguments = parser.positionalArguments();
  engine.rootContext()->setContextProperty(QStringLiteral("autoJoinDemo"),
      parser.isSet(fakeOption) && parser.isSet(autoJoinOption) && positionalArguments.isEmpty());
  engine.rootContext()->setContextProperty(
      QStringLiteral("initialMeetingInput"),
      positionalArguments.isEmpty() ? QString() : positionalArguments.constFirst());
  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreationFailed, &application,
      [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
  QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &controller,
      [&](QObject* object, const QUrl&) {
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) return;
    auto initialized = std::make_shared<bool>(false);
    QObject::connect(window, &QQuickWindow::sceneGraphInitialized, &controller,
        [&, window, initialized] {
      *initialized = true;
      const auto api = window->rendererInterface()->graphicsApi();
      const QString backend = api == QSGRendererInterface::Vulkan ? "vulkan" :
          api == QSGRendererInterface::OpenGL ? "opengl" : "software";
      const QString gpu = window->rhi() ? QString::fromUtf8(window->rhi()->driverInfo().deviceName) : "none";
      controller.logTelemetry("render", omaroom::renderLogLine(backend, graphics.source, gpu));
    }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::sceneGraphError, &controller,
        [&, initialized](QQuickWindow::SceneGraphError, const QString&) {
      const auto fallback = omaroom::fallbackGraphicsBackend(graphics.backend, *initialized, retried);
      controller.logTelemetry("render-error", QString("backend=%1 fallback=%2").arg(graphics.backend, fallback.isEmpty() ? "none" : fallback));
      if (!fallback.isEmpty()) {
        qputenv("QSG_RHI_BACKEND", fallback.toUtf8());
        qputenv("OMAROOM_GRAPHICS_RETRY_SOURCE", graphics.source.toUtf8());
      }
      QCoreApplication::exit(fallback.isEmpty() ? 1 : 78);
    }, Qt::DirectConnection);
  });
  engine.loadFromModule(QStringLiteral("Omaroom"), QStringLiteral("Main"));
  if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)))
    QObject::connect(window, &QQuickWindow::frameSwapped, &controller,
                     &AppController::startBackgroundServices,
                     Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
  if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)))
    QObject::connect(window, &QQuickWindow::frameSwapped, &controller,
                     &AppController::windowFirstFrame,
                     Qt::ConnectionType(Qt::DirectConnection | Qt::SingleShotConnection));
  if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)))
    { new WindowActivity(window, &controller); new Smoothness(*window, controller); }
  if (parser.isSet(fakeOption)) configurePerfDemo(controller, engine);
  return application.exec();
}

int main(int argc, char* argv[]) {
  const int result = runApplication(argc, argv);
  if (result == 78) {
    // Qt's graphics API is process-global. Tear down and flush logs before one
    // restart; never retry after initialization or change a running meeting.
    execv("/proc/self/exe", argv);
    return 1;
  }
  return result;
}
