import QtQuick

// Light line graph: fixed size history list (null/NaN = not measured → the line breaks, not counted as 0).
// Canvas.Image + Cooperative: no separate render thread/FBO; drawn once only when values change (≈1/s).
Canvas {
    id: root
    property var values: []
    property color lineColor: Theme.accent
    property real maxHint: 100        // the axis ceiling is at least this (e.g. CPU 100%)
    property real minHint: 0
    renderTarget: Canvas.Image
    renderStrategy: Canvas.Cooperative
    antialiasing: false

    onValuesChanged: if (visible) requestPaint()
    onLineColorChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        ctx.clearRect(0, 0, width, height)
        const v = values
        const n = v ? v.length : 0
        // baseline
        ctx.strokeStyle = Qt.rgba(Theme.border.r, Theme.border.g, Theme.border.b, 1)
        ctx.lineWidth = 1
        ctx.beginPath()
        ctx.moveTo(0, height - 0.5)
        ctx.lineTo(width, height - 0.5)
        ctx.stroke()
        if (n < 2) return
        let hi = maxHint
        for (let i = 0; i < n; ++i) if (v[i] !== null && v[i] === v[i] && v[i] > hi) hi = v[i]
        const lo = minHint
        const span = Math.max(1e-9, hi - lo)
        const dx = width / Math.max(1, n - 1)
        ctx.strokeStyle = lineColor
        ctx.lineWidth = 1.5
        ctx.beginPath()
        let pen = false
        for (let i = 0; i < n; ++i) {
            const y = v[i]
            if (y === null || y !== y) { pen = false; continue }     // not measured: break the line
            const px = i * dx
            const py = height - 1 - (y - lo) / span * (height - 3)
            if (!pen) { ctx.moveTo(px, py); pen = true } else ctx.lineTo(px, py)
        }
        ctx.stroke()
    }
}
