#pragma once
// System tray icon: closing the window keeps the application living here.
// Right click menu: show, microphone, deafen, disconnect, quit.

#include <QObject>
#include <QPointer>
#include <QWindow>

class QAction;
class QMenu;
class QSystemTrayIcon;
class AppController;
class WindowFrame;

class TrayController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
public:
    TrayController(AppController* app, QObject* parent = nullptr);
    ~TrayController() override;

    void setWindow(QWindow* w) { window_ = w; }
    void setFrame(WindowFrame* f) { frame_ = f; }
    bool available() const;

    void retranslateUi();   // language changed: menu and tooltip texts

    Q_INVOKABLE void showWindow();
    Q_INVOKABLE void notify(const QString& title, const QString& message);

private:
    void refresh();

    AppController* app_;
    QPointer<QWindow> window_;
    WindowFrame* frame_ = nullptr;
    QSystemTrayIcon* tray_ = nullptr;
    QMenu* menu_ = nullptr;
    QAction* showAct_ = nullptr;
    QAction* statusAct_ = nullptr;
    QAction* muteAct_ = nullptr;
    QAction* deafAct_ = nullptr;
    QAction* leaveAct_ = nullptr;
    QAction* dndAct_ = nullptr;
    QAction* disconnectAct_ = nullptr;
    QAction* quitAct_ = nullptr;
};
