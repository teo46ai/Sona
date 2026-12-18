#include <QApplication>
#include <QFont>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QSettings>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QFileInfo>
#include <QUrl>
#include <QStandardPaths>

#include "SonaVersion.h"

#include "app/AppController.h"
#include "app/ActivityManager.h"
#include "app/ImageProviders.h"
#include "app/linkpreview/PreviewService.h"
#include "app/linkpreview/LinkImageProvider.h"
#include "app/AdminController.h"
#include "app/Fonts.h"
#include "app/LanguageManager.h"
#include "app/Settings.h"
#include "app/TrayController.h"
#include "app/SingleInstance.h"
#include "update/UpdateManager.h"
#include "update/UpdateStartup.h"
#include "app/UiMetrics.h"
#include "perf/PerfMonitor.h"
#include "audio/AudioEngine.h"
#include "app/CodeTools.h"
#include "platform/AppIdentity.h"
#include "platform/Platform.h"
#include "platform/WindowFrame.h"

extern "C" {
#include <libavutil/log.h>
}

int main(int argc, char* argv[]) {
    uimetrics::markProcessStart();   // does nothing unless TELSIZ_UI_METRICS is set
    platform::initialize();
    platform::setAppUserModelId();   // Windows: application id for taskbar/Start menu/notifications
    av_log_set_level(AV_LOG_ERROR);
#ifdef _WIN32
    // Use the Windows (WMF) backend, not Qt Multimedia's own FFmpeg backend:
    // only needed for showing video, and it does not clash with the application's FFmpeg DLLs.
    if (qEnvironmentVariableIsEmpty("QT_MEDIA_BACKEND")) qputenv("QT_MEDIA_BACKEND", "windows");
#endif

    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);         // for the system tray menu (QtWidgets)
    QApplication::setQuitOnLastWindowClosed(false); // keep living in the tray when the window closes
    QApplication::setOrganizationName("Telsiz");
    QApplication::setApplicationName("Telsiz");
    QApplication::setApplicationDisplayName("Sona");
    QApplication::setApplicationVersion(SONA_VERSION_STRING);
    QApplication::setWindowIcon(QIcon(":/qt/qml/Telsiz/assets/sona.png"));
    uimetrics::checkpoint("app");

    // Development/benchmark: TELSIZ_PROFILE_DIR=<folder> separates settings, cache and data folders from the user's real
    // profile (Start menu shortcut and autostart are skipped too; the single instance key differs as well).
    const QString profileDir = qEnvironmentVariable("TELSIZ_PROFILE_DIR");
    if (!profileDir.isEmpty()) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profileDir);
        QStandardPaths::setTestModeEnabled(true);
    }

    // Single copy (16.2): if Sona is already open the new copy does not close it; asks it to raise its window and exits.
    // Before heavy components (QML, audio, network). TELSIZ_MULTI skips the check for test/development.
    SingleInstance single;
    QString openPath;   // a connection file given on the command line (double click, "open with")
    for (const QString& a : app.arguments().mid(1))
        if (!a.startsWith(u'-') && a.endsWith(QLatin1String(".sona"), Qt::CaseInsensitive)) openPath = QFileInfo(a).absoluteFilePath();
    if (qEnvironmentVariableIsEmpty("TELSIZ_MULTI") && !single.claimOrActivate(openPath)) {
        uimetrics::checkpoint("single");
        return 0;
    }
    uimetrics::checkpoint("single");

    // If an update was left half done, the updater rolls back and reopens Sona (after the single instance lock)
    const updatestartup::Args updateArgs = updatestartup::parse(app.arguments());
    if (updatestartup::recoverIfNeeded(updateArgs)) return 0;

    QQuickStyle::setStyle("Basic");

    // The translator is installed before the first component that produces text (AppController)
    LanguageManager language;
    {
        QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        LanguageManager::migratePreference(st);
        fonts::initialize();   // script fallbacks (before the language is applied)
        language.apply(st.value("ui/language").toString());
    }

    platform::setShortcutDescription(
        QCoreApplication::translate("AppIdentity", "Sona — sesli sohbet ve ekran paylaşımı").toStdWString());
    if (profileDir.isEmpty()) {
        const QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        platform::syncStartMenuShortcut(st.value("ui/startMenuShortcut", true).toBool());
        if (st.value("ui/autostart", false).toBool()) platform::setAutostart(true);   // refresh the path if the exe was moved
        if (platform::fileAssociated()) platform::setFileAssociation(true);           // the program may have moved
    }

    // Graphics API (Settings > General; applied on restart). The QSG_RHI_BACKEND environment variable takes precedence.
    if (qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND")) {
        const QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        const QString api = st.value("ui/graphicsApi", "auto").toString();
#ifdef _WIN32
        if (api == "auto" || api.startsWith("d3d")) {
            // Multiple GPUs / different monitors: draw on the GPU driving the monitor the window opens on. Otherwise every frame
            // is copied between GPUs (very expensive at 4K) and window moving stutters.
            if (qEnvironmentVariableIsEmpty("QT_D3D_ADAPTER_INDEX")) {
                int cx = 140, cy = 140;
                if (!WindowFrame::savedCenter(cx, cy)) {
                    const QVariantMap g = st.value("ui/geometry").toMap();
                    cx = g.value("x", 100).toInt() + 40;
                    cy = g.value("y", 100).toInt() + 40;
                }
                const int adapter = platform::adapterIndexForPoint(cx, cy);
                if (adapter > 0) qputenv("QT_D3D_ADAPTER_INDEX", QByteArray::number(adapter));
            }
            // Automatic: classic (bitblt) presentation. The window content is composed from the DWM redirection surface
            // (like File Explorer). The "multiplane overlay" (MPO) promotion of the FLIP model makes window moving stutter
            // with some drivers, especially on 4K / high DPI screens; this model never uses that path.
            if (api == "auto" || api == "d3d11-blit") qputenv("QT_D3D_NO_FLIP", "1");
            QQuickWindow::setGraphicsApi(api == "d3d12" ? QSGRendererInterface::Direct3D12 : QSGRendererInterface::Direct3D11);
        }
#endif
        if (api == "opengl") QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
        else if (api == "vulkan") QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
        else if (api == "software") QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }
    QFont f = QApplication::font();
    {
        const QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        f.setFamily(fonts::resolveFamily(st.value("ui/fontFamily").toString()));
        f.setPixelSize(qRound(14 * qBound(90, st.value("ui/fontScale", 100).toInt(), 120) / 100.0));
    }
    f.setHintingPreference(QFont::PreferNoHinting);
    QApplication::setFont(f);

    // Development/benchmark: TELSIZ_NULL_AUDIO=1 opens no real audio devices (miniaudio null backend; the engine runs
    // the same pipeline, notification sounds are not heard)
    if (qEnvironmentVariableIntValue("TELSIZ_NULL_AUDIO") == 1) AudioEngine::useNullBackendForTesting(true);
    AppController controller;
    uimetrics::checkpoint("controller");
    TrayController tray(&controller);
    controller.setTray(&tray);
    QObject::connect(&single, &SingleInstance::quitRequested, &controller, &AppController::requestQuit);

    WindowFrame frame;
    QObject::connect(&frame, &WindowFrame::movingChanged, &controller, [&] { controller.setWindowMoving(frame.moving()); });

    // the link preview service must be destroyed AFTER the QML engine (bindings may still read while closing): declared before the engine
    linkpreview::PreviewService linkPreviews(controller.settingsObject());
    AdminController adminController(controller.controlClient());   // admin panel bridge (no work when idle)
    adminController.setFiles(controller.activityManager()->files());   // plugin package upload (owner only)
    uimetrics::checkpoint("services");

    // Update: network work minutes after start; if trust root/repository are not compiled in, no request is made
    UpdateManager updates(controller.settingsObject());
    updates.setBusyProvider([&controller, &adminController] {
        QStringList r = controller.updateBusyReasons();
        if (adminController.loggedIn()) r << QCoreApplication::translate("UpdateManager", "Yönetim oturumu");
        return r;
    });
    QObject::connect(&updates, &UpdateManager::quitRequested, &controller, &AppController::requestQuit);
    if (updateArgs.rolledBackSequence) updates.reportRolledBack(updateArgs.rolledBackSequence);

    Typography typography;   // BEFORE the engine: bindings may still read at shutdown
    QQmlApplicationEngine engine;
    language.setEngine(&engine);
    QObject::connect(controller.settingsObject(), &Settings::valueChanged, &language, [&](const QString& key) {
        // queued: let the choosing ComboBox finish its own event
        if (key == QLatin1String("ui/language"))
            QTimer::singleShot(0, &language, [&] { language.apply(controller.settingsObject()->value("ui/language").toString()); });
    });
    QObject::connect(&language, &LanguageManager::changed, &controller, &AppController::retranslate);
    QObject::connect(&language, &LanguageManager::changed, &tray, &TrayController::retranslateUi);
    engine.addImageProvider("icon", new IconProvider);
    engine.addImageProvider("fileicon", new FileIconProvider);
    engine.addImageProvider("capthumb", new CaptureThumbProvider);
    engine.addImageProvider("profile", new ProfileImageProvider(controller.imageStore()));
    engine.addImageProvider("glow", new GlowProvider);
    engine.addImageProvider("linkpreview", new LinkImageProvider);   // preview thumbnails (verified cache only)
    engine.rootContext()->setContextProperty("typography", &typography);
    engine.rootContext()->setContextProperty("language", &language);
    engine.rootContext()->setContextProperty("app", &controller);
    engine.rootContext()->setContextProperty("appSettings", controller.settingsObject());
    // link previews: no work when idle; requests are made when the chat view reports visible lines (settings: ui/linkPreviews, ui/linkPreviewsGeneric)
    engine.rootContext()->setContextProperty("linkPreviews", &linkPreviews);
    CodeTools codeTools;   // syntax colors of code blocks (read-only highlighting)
    engine.rootContext()->setContextProperty("codeTools", &codeTools);
    engine.rootContext()->setContextProperty("admin", &adminController);
    engine.rootContext()->setContextProperty("updates", &updates);
    engine.rootContext()->setContextProperty("tray", &tray);
    engine.rootContext()->setContextProperty("frame", &frame);
    UiMetrics* uiMetrics = UiMetrics::create(&engine, &controller, &app);   // nullptr without TELSIZ_UI_METRICS
    // the activity view must be deleted before the QML engine closes
    QObject::connect(&app, &QCoreApplication::aboutToQuit, controller.activityManager(), &ActivityManager::shutdown);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    // 15.2.2: the saved automatic sign-in starts BEFORE QML (asynchronous): the first frame builds no connect screen, the handshake
    // proceeds while the interface loads. Skipped when connecting through the development variable. The call in Main.qml is a fallback.
    if (!openPath.isEmpty()) controller.suppressAutoConnect();   // the user chose a server: do not connect to another one
    if (qEnvironmentVariableIsEmpty("TELSIZ_AUTOCONNECT")) controller.tryAutoConnect();
    QObject::connect(&single, &SingleInstance::openRequested, &controller, &AppController::openConnectionFile);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    engine.loadFromModule("Telsiz", "Main");
#else
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/Telsiz/Main.qml")));
#endif
    if (engine.rootObjects().isEmpty()) return -1;
    if (uiMetrics) uiMetrics->mark("engine");

    if (auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
        platform::applyDarkTitleBar(uintptr_t(win->winId()));
        if (uiMetrics) uiMetrics->attachWindow(win);
        if (auto* pm = controller.perfMonitor()) pm->attachWindow(win);   // frame/stall measurement (does not request rendering)
        frame.attach(win);          // native drag/resize (before becoming visible)
        {   // Resource management input: visible / unfocused / minimized / hidden (tray). No polling; events only.
            auto syncWin = [&controller, win] {
                int s = 0;
                if (win->visibility() == QWindow::Hidden) s = 3;
                else if (win->visibility() == QWindow::Minimized) s = 2;
                else if (!win->isActive()) s = 1;
                controller.setWindowState(s);
            };
            QObject::connect(win, &QWindow::visibilityChanged, &controller, syncWin);
            QObject::connect(win, &QWindow::activeChanged, &controller, syncWin);
            syncWin();
        }
        tray.setWindow(win);
        tray.setFrame(&frame);
        frame.restorePlacement();   // last used monitor, size and maximized state
        // If started automatically at Windows start (per setting) wait in the tray without opening the window
        const QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        const bool startHidden = platform::launchedByAutostart(argc, argv) && tray.available() &&
                                 st.value("ui/startHidden", true).toBool() && st.value("ui/closeToTray", true).toBool();
        if (!startHidden) frame.showRestored();
        QObject::connect(&app, &QCoreApplication::aboutToQuit, &frame, &WindowFrame::savePlacement);
        // Second start (16.2): show if hidden in the tray, restore if minimized, bring to front. Size/position/maximized
        // are kept (TrayController::showWindow). Requests are processed in the event loop: the window is ready here.
        QObject::connect(&single, &SingleInstance::activateRequested, &tray, [&tray, win, uiMetrics] {
            const int before = int(win->visibility());
            tray.showWindow();
            if (uiMetrics) uiMetrics->event(QStringLiteral("activate"), {{"before", before}, {"after", int(win->visibility())}});
        });
    }

    updates.start();
    if (!openPath.isEmpty()) QTimer::singleShot(0, &controller, [&controller, openPath] { controller.openConnectionFile(openPath); });
    // Health probe of the updater: if the interface was built and the event loop ran 5 s (or the user left the normal
    // way) the new version is healthy
    if (!updateArgs.healthToken.isEmpty()) {
        const QString token = updateArgs.healthToken;
#ifdef TELSIZ_UPDATE_TEST_KEYS
        if (!qEnvironmentVariableIntValue("SONA_UPDATE_TEST_NO_HEALTH"))
#endif
        {
            QTimer::singleShot(5000, &app, [token] { updatestartup::writeHealth(token); });
            QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [token] { updatestartup::writeHealth(token); });
        }
    }

#ifdef TELSIZ_FAULT_INJECTION
    // Test build only: TELSIZ_HIDE="hide_s[,show_s]" hides/shows the main window (like the tray).
    // For resource management measurement in offscreen runs; does not touch the real screen/input.
    {
        const QStringList hp = qEnvironmentVariable("TELSIZ_HIDE").split(',', Qt::SkipEmptyParts);
        if (!hp.isEmpty()) {
            if (auto* hw = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
                QTimer::singleShot(hp[0].toInt() * 1000, hw, [hw] { hw->hide(); });
                if (hp.size() > 1) QTimer::singleShot(hp[1].toInt() * 1000, hw, [hw] { hw->show(); });
            }
        }
    }
#endif

    // Development/CI: if TELSIZ_SCREENSHOT=file.png is set, save a window image after a few seconds and exit
    const QString shot = qEnvironmentVariable("TELSIZ_SCREENSHOT");
    if (!shot.isEmpty()) {
        const int delay = qEnvironmentVariableIntValue("TELSIZ_SCREENSHOT_DELAY");
        QTimer::singleShot(delay > 0 ? delay : 2500, &app, [&engine, &controller, shot] {
            if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) w->grabWindow().save(shot);
            // the activity is drawn in a separate window: saved additionally
            if (auto* aw = qobject_cast<QQuickWindow*>(controller.activityManager()->viewWindow()))
                aw->grabWindow().save(shot + ".act.png");
            QCoreApplication::quit();
        });
    }

    // Development: TELSIZ_UI=settings:<page> | stream  -> open the dialog (screenshot tests)
    const QString ui = qEnvironmentVariable("TELSIZ_UI");
    if (!ui.isEmpty()) {
        QTimer::singleShot(qEnvironmentVariableIntValue("TELSIZ_UI_DELAY"), &app, [&engine, &adminController, ui] {
            QObject* root = engine.rootObjects().first();
            if (ui.startsWith("settings"))
                QMetaObject::invokeMethod(root, "openSettings", Q_ARG(QVariant, QVariant(ui.section(':', 1).toInt())));
            else if (ui == "stream")
                QMetaObject::invokeMethod(root, "openStreamSetup");
            else if (ui.startsWith("roomedit:"))
                QMetaObject::invokeMethod(root, "editRoomAt", Q_ARG(QVariant, QVariant(ui.section(':', 1).toInt())));
            else if (ui.startsWith("sounds:"))
                QMetaObject::invokeMethod(root, "openSoundPicker", Q_ARG(QVariant, QVariant(ui.section(':', 1))));
            else if (ui == "activities")
                QMetaObject::invokeMethod(root, "openActivities");
            else if (ui.startsWith("admin:")) {   // admin:<page>; signs in with TELSIZ_ADMIN="name|password" (test server only)
                const QStringList cred = qEnvironmentVariable("TELSIZ_ADMIN").split('|');
                const int pg = ui.section(':', 1).toInt();
                if (cred.size() == 2) {
                    QObject::connect(&adminController, &AdminController::stateChanged, root, [root, &adminController, pg] {
                        if (adminController.loggedIn())
                            QMetaObject::invokeMethod(root, "openAdminPage", Q_ARG(QVariant, QVariant(pg)));
                    });
                    adminController.login(cred[0], cred[1]);
                }
            }
            else if (ui == "perf")
                QMetaObject::invokeMethod(root, "openPerformance");
            else if (ui == "switcher")
                QMetaObject::invokeMethod(root, "openSwitcher");
            else if (ui.startsWith("image:"))   // image:<file path>
                QMetaObject::invokeMethod(root, "openImage", Q_ARG(QVariant, QUrl::fromLocalFile(ui.mid(6)).toString()),
                                          Q_ARG(QVariant, 1), Q_ARG(QVariant, QFileInfo(ui.mid(6)).fileName()),
                                          Q_ARG(QVariant, double(QFileInfo(ui.mid(6)).size())), Q_ARG(QVariant, QStringLiteral("ayse")));
            else if (ui.startsWith("scroll:"))  // scroll the content while the settings page is open (fade test)
                QMetaObject::invokeMethod(root, "openSettings", Q_ARG(QVariant, QVariant(ui.section(':', 1).toInt())));
        });
    }

    // Development: TELSIZ_AUTOCONNECT="host:port|user|password", TELSIZ_AUTOWATCH=<userId>
    const QString ac = qEnvironmentVariable("TELSIZ_AUTOCONNECT");
    if (!ac.isEmpty()) {
        const QStringList p = ac.split('|');
        if (p.size() >= 2) {   // 4th field: "legacy" (old mode) or the server fingerprint (v5 self-signed test server)
            const QString f4 = p.value(3);
            controller.connectToServer(p[0], 0, p[1], p.value(2), false, false, f4 == "legacy" ? QString() : f4, f4 == "legacy");
        }
        const quint32 watch = qEnvironmentVariableIntValue("TELSIZ_AUTOWATCH");
        if (watch) {   // retries every 500 ms until the server state arrives (at most 20 s)
            auto* wt = new QTimer(&controller);
            auto* tries = new int(0);
            QObject::connect(wt, &QTimer::timeout, &controller, [&controller, watch, wt, tries] {
                if (controller.isWatching(watch) || ++*tries > 40) { wt->stop(); delete tries; wt->deleteLater(); return; }
                controller.watchStream(watch);
            });
            wt->start(500);
        }
        // TELSIZ_AUTOJOIN=<roomId>, TELSIZ_AUTODM=<user>
        if (const int join = qEnvironmentVariableIntValue("TELSIZ_AUTOJOIN"))
            QTimer::singleShot(1000, &controller, [&controller, join] { controller.joinVoice(quint32(join)); });
        if (const QString dm = qEnvironmentVariable("TELSIZ_AUTODM"); !dm.isEmpty())
            QTimer::singleShot(1500, &controller, [&controller, dm] { controller.openDm(dm); });
        // TELSIZ_AUTOUPLOAD=path1;path2  (test: send attachments)
        if (const QString up = qEnvironmentVariable("TELSIZ_AUTOUPLOAD"); !up.isEmpty())
            QTimer::singleShot(1800, &controller, [&controller, up] {
                controller.sendWithAttachments(QStringLiteral("test eki"), QVariant(up.split(';')));
            });
        // TELSIZ_AUTOACTIVITY=join | start:<id> | local:<folder>  (test: join / start / try an activity from a folder)
        if (const QString act = qEnvironmentVariable("TELSIZ_AUTOACTIVITY"); !act.isEmpty())
            QTimer::singleShot(1500, &controller, [&controller, act] {
                if (act == "join") controller.activityManager()->join();
                else if (act.startsWith("start:")) controller.activityManager()->start(act.mid(6));
                else if (act.startsWith("local:")) controller.activityManager()->startLocal(act.mid(6));
            });
#ifdef TELSIZ_FAULT_INJECTION
        // Test build only: TELSIZ_AUTOAPPROVE=1 approves running activities by itself
        if (qEnvironmentVariableIntValue("TELSIZ_AUTOAPPROVE")) {
            auto* am = controller.activityManager();
            QObject::connect(am, &ActivityManager::phaseChanged, am, [am] { am->approve(); }, Qt::QueuedConnection);
        }
        // Test build only: TELSIZ_LANG_SWITCH="ms:code" changes the language while running (takes .before.png first)
        if (const QStringList ls = qEnvironmentVariable("TELSIZ_LANG_SWITCH").split(':'); ls.size() == 2)
            QTimer::singleShot(ls[0].toInt(), &controller, [&engine, &controller, code = ls[1]] {
                const QString shot = qEnvironmentVariable("TELSIZ_SCREENSHOT");
                if (!shot.isEmpty())
                    if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) w->grabWindow().save(shot + ".before.png");
                controller.settingsObject()->setValue("ui/language", code);
            });
#endif
        // TELSIZ_AUTOSTREAM=1: join the first room and stream the first screen at 1080p60 (performance test)
        if (qEnvironmentVariableIntValue("TELSIZ_AUTOSTREAM")) {
            QTimer::singleShot(1000, &controller, [&controller] { controller.joinVoice(1); });
            QTimer::singleShot(2000, &controller, [&controller] {
                const auto src = controller.captureSources();
                if (!src.isEmpty())
                    controller.startStream(src.first().toMap().value("id").toString(), 1080, 60, 8000, false);
            });
            auto* statTimer = new QTimer(&controller);
            QObject::connect(statTimer, &QTimer::timeout, &controller, [&controller] {
                const auto s = controller.ownStreamStats();
                if (!s.isEmpty())
                    qInfo("yayin: %dx%d %d fps %d kbps kodlama %s ms [%s / %s]", s["width"].toInt(), s["height"].toInt(),
                          s["fps"].toInt(), s["kbps"].toInt(), qPrintable(s["encodeMs"].toString()),
                          qPrintable(s["encoder"].toString()), qPrintable(s["capture"].toString()));
            });
            statTimer->start(1000);
        }
    }

    const int rc = app.exec();
    platform::shutdown();
    return rc;
}
