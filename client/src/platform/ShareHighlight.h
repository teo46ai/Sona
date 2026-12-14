#pragma once
// A short red frame around the monitor or window that has just started being shared. Purely local feedback:
// the frame is made of four thin click-through windows and is never drawn into captured or encoded frames.
// Windows only; on other platforms nothing is shown (X11 capture cannot exclude a window).
#include <QObject>
#include <QRect>
#include <QTimer>

#include <array>
#include <memory>
#include <string>

class ShareHighlight : public QObject {
    Q_OBJECT
public:
    static constexpr int kHoldMs = 1900, kFadeMs = 900, kStepMs = 40;

    struct Target {
        QRect bounds;                     // physical desktop pixels; may have negative coordinates
        bool capturedByDesktop = true;    // monitor capture would include the frame unless it is excluded
    };
    class Surface {
    public:
        virtual ~Surface() = default;
        virtual int dpi(const QRect& bounds) = 0;
        virtual bool create(const std::array<QRect, 4>& strips) = 0;
        virtual bool excludeFromCapture() = 0;   // true only when the exclusion is verified
        virtual void show(double opacity) = 0;
        virtual void destroy() = 0;
    };

    explicit ShareHighlight(QObject* parent = nullptr, std::unique_ptr<Surface> surface = nullptr);
    ~ShareHighlight() override;

    bool start(const Target& target);   // false: nothing is shown
    void cancel();
    bool active() const { return active_; }
    void step(int elapsedMs);           // timer body; public for tests

    static int thickness(int dpi);
    static std::array<QRect, 4> strips(const QRect& bounds, int thickness);
    static double opacityAt(int elapsedMs);
    // Target of a capture source ("win:0x…" reads the visible window frame). false: nothing to highlight.
    static bool targetFor(const std::string& sourceId, const QRect& monitorBounds, Target& out);

private:
    std::unique_ptr<Surface> surface_;
    QTimer timer_;
    bool active_ = false;
    int elapsed_ = 0;
};
