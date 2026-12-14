#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QWindow>

// System native window behaviour for the frameless main window.
//
// On Windows the window border and title bar are presented to Windows as "present" (WS_CAPTION | WS_THICKFRAME),
// but WM_NCCALCSIZE makes the whole window client area and WM_NCHITTEST reports the caption/edge regions
// to the operating system. So dragging, resizing, Aero Snap, double click maximize,
// minimize animation and shadow are done entirely by Windows — as smooth as File Explorer.
// On other platforms QWindow::startSystemMove/startSystemResize is used.
class WindowFrame : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(bool native READ isNative CONSTANT)
    Q_PROPERTY(bool maximized READ maximized NOTIFY stateChanged)
    Q_PROPERTY(bool moving READ moving NOTIFY movingChanged)
    // From QML: title bar height and width of the window buttons on the right (logical pixels)
    Q_PROPERTY(int captionHeight READ captionHeight WRITE setCaptionHeight NOTIFY captionChanged)
    Q_PROPERTY(int buttonsWidth READ buttonsWidth WRITE setButtonsWidth NOTIFY captionChanged)
    Q_PROPERTY(bool resizable READ resizable WRITE setResizable NOTIFY captionChanged)
public:
    explicit WindowFrame(QObject* parent = nullptr);
    ~WindowFrame() override;

    void attach(QWindow* w);

    bool isNative() const;
    bool maximized() const;
    bool moving() const { return moving_; }
    int captionHeight() const { return captionHeight_; }
    int buttonsWidth() const { return buttonsWidth_; }
    bool resizable() const { return resizable_; }
    void setCaptionHeight(int h);
    void setButtonsWidth(int w);
    void setResizable(bool r);

    Q_INVOKABLE void minimize();
    Q_INVOKABLE void toggleMaximize();
    // On non-native platforms drag from the caption / resize from the edge
    Q_INVOKABLE void startMove();
    Q_INVOKABLE void startResize(int edges);
    // Windows 11: window edge/shadow follows the dark or light theme
    Q_INVOKABLE void setDarkFrame(bool dark);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

    // ---- Window placement (multi monitor): which monitor, which state (normal/maximized/full screen)
    // Before the first show: apply the saved placement. Then show with showRestored().
    void restorePlacement();
    // Show with the last saved (or just-before-hiding) state: restore from tray and first opening
    void showRestored();
    // If minimized, return to the previous state (may be maximized)
    void restoreFromMinimized();
    // Write the placement of the visible window to settings
    Q_INVOKABLE void savePlacement();
    // Remember the state, save and hide (minimize to system tray)
    Q_INVOKABLE void hideToTray();
    // Center point of the saved placement (Windows: physical pixels) — for GPU selection, before the window exists
    static bool savedCenter(int& x, int& y);

signals:
    void stateChanged();
    void movingChanged();
    void captionChanged();

private:
    enum class Mode { Normal, Maximized, FullScreen };
    Mode currentMode() const;
    QPointer<QWindow> window_;
    Mode restoreMode_ = Mode::Normal;
    QRect lastNormal_;        // Non-Windows: last non-maximized geometry
    void* hwnd_ = nullptr;
    int captionHeight_ = 36;
    int buttonsWidth_ = 138;
    bool resizable_ = true;
    bool moving_ = false;
    bool sizing_ = false;
};
