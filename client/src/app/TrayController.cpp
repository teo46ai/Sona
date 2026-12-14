#include "TrayController.h"
#include "Settings.h"
#include "platform/WindowFrame.h"

#include "AppController.h"

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QPainter>
#include <QSystemTrayIcon>
#include <QWindow>

namespace {
// Add a status dot to the application icon (red = muted, green = in voice)
QIcon statusIcon(const QIcon& base, const QColor& dot) {
    QPixmap pm = base.pixmap(64, 64);
    if (pm.isNull()) {
        pm = QPixmap(64, 64);
        pm.fill(QColor(124, 92, 255));
    }
    if (dot.isValid()) {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(11, 13, 18), 4));
        p.setBrush(dot);
        p.drawEllipse(QRectF(38, 38, 24, 24));
    }
    return QIcon(pm);
}
}

TrayController::TrayController(AppController* app, QObject* parent) : QObject(parent), app_(app) {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;

    tray_ = new QSystemTrayIcon(this);
    menu_ = new QMenu();
    menu_->setStyleSheet(
        "QMenu{background:#11141b;color:#e9ebf1;border:1px solid #343a48;border-radius:8px;padding:6px;}"
        "QMenu::item{padding:7px 26px 7px 14px;border-radius:5px;}"
        "QMenu::item:selected{background:#7c5cff;color:white;}"
        "QMenu::item:disabled{color:#6b7282;}"
        "QMenu::separator{height:1px;background:#262b36;margin:5px 8px;}"
        "QMenu::indicator{width:14px;height:14px;left:6px;}");

    statusAct_ = menu_->addAction(QString());
    statusAct_->setEnabled(false);
    menu_->addSeparator();
    showAct_ = menu_->addAction(QString());
    menu_->addSeparator();
    muteAct_ = menu_->addAction(QString());
    muteAct_->setCheckable(true);
    deafAct_ = menu_->addAction(QString());
    deafAct_->setCheckable(true);
    leaveAct_ = menu_->addAction(QString());
    menu_->addSeparator();
    dndAct_ = menu_->addAction(QString());
    dndAct_->setCheckable(true);
    menu_->addSeparator();
    disconnectAct_ = menu_->addAction(QString());
    quitAct_ = menu_->addAction(QString());

    connect(showAct_, &QAction::triggered, this, &TrayController::showWindow);
    connect(muteAct_, &QAction::triggered, app_, &AppController::toggleMute);
    connect(deafAct_, &QAction::triggered, app_, &AppController::toggleDeafen);
    connect(leaveAct_, &QAction::triggered, app_, &AppController::leaveVoice);
    connect(disconnectAct_, &QAction::triggered, app_, &AppController::disconnectFromServer);
    connect(quitAct_, &QAction::triggered, app_, &AppController::requestQuit);
    connect(dndAct_, &QAction::triggered, this, [this](bool on) { app_->settingsObject()->setValue("ui/dnd", on); });
    connect(app_->settingsObject(), &Settings::valueChanged, this, [this](const QString& key) {
        if (key == QLatin1String("ui/dnd")) refresh();
    });

    tray_->setContextMenu(menu_);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) showWindow();
    });
    connect(tray_, &QSystemTrayIcon::messageClicked, this, &TrayController::showWindow);

    connect(app_, &AppController::selfStateChanged, this, &TrayController::refresh);
    connect(app_, &AppController::connectionStateChanged, this, &TrayController::refresh);
    connect(app_, &AppController::voiceChannelChanged, this, &TrayController::refresh);
    retranslateUi();
    tray_->show();
}

TrayController::~TrayController() { delete menu_; }

bool TrayController::available() const { return tray_ != nullptr; }

void TrayController::retranslateUi() {
    if (!tray_) return;
    showAct_->setText(tr("Sona'yı göster"));
    muteAct_->setText(tr("Mikrofonu kapat"));
    deafAct_->setText(tr("Sağırlaştır (sesi kapat)"));
    leaveAct_->setText(tr("Ses odasından ayrıl"));
    dndAct_->setText(tr("Rahatsız etme"));
    disconnectAct_->setText(tr("Bağlantıyı kes"));
    quitAct_->setText(tr("Çıkış"));
    refresh();
}

void TrayController::refresh() {
    if (!tray_) return;
    const bool connected = app_->connectionState() == AppController::Connected;
    const bool inVoice = app_->voiceChannelId() != 0;
    muteAct_->setChecked(app_->muted() || app_->deafened());
    deafAct_->setChecked(app_->deafened());
    muteAct_->setEnabled(true);
    leaveAct_->setEnabled(inVoice);
    disconnectAct_->setEnabled(app_->connectionState() != AppController::Disconnected);
    const bool dnd = app_->settingsObject()->value("ui/dnd").toBool();
    dndAct_->setChecked(dnd);

    QString status;
    QColor dot;
    if (!connected) {
        status = app_->connectionState() == AppController::Reconnecting ? tr("Yeniden bağlanıyor...") : tr("Bağlı değil");
    } else if (inVoice) {
        status = tr("%1 · %2").arg(app_->serverName(), app_->voiceChannelName());
        dot = (app_->muted() || app_->deafened()) ? QColor(255, 77, 94) : QColor(47, 210, 122);
    } else {
        status = tr("%1 · çevrimiçi").arg(app_->serverName());
    }
    if (connected && (app_->muted() || app_->deafened())) {
        dot = QColor(255, 77, 94);
        status += app_->deafened() ? tr(" · sağır") : tr(" · mikrofon kapalı");
    }
    if (dnd) status += tr(" · rahatsız etme");
    statusAct_->setText(status);
    tray_->setToolTip("Sona — " + status);
    tray_->setIcon(statusIcon(QApplication::windowIcon(), dot));
}

void TrayController::showWindow() {
    if (!window_) return;
    // Reopen on the monitor and in the state (normal / maximized / full screen) it had before hiding
    if (!window_->isVisible()) {
        if (frame_) frame_->showRestored();
        else window_->show();
    } else if (window_->visibility() == QWindow::Minimized) {
        if (frame_) frame_->restoreFromMinimized();
        else window_->showNormal();
    }
    window_->raise();
    window_->requestActivate();
}

void TrayController::notify(const QString& title, const QString& message) {
    if (tray_ && tray_->supportsMessages()) tray_->showMessage(title, message, QApplication::windowIcon(), 4000);
}
