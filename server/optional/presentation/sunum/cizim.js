.pragma library
// Presentation Review — drawing helpers (geometry + Canvas drawing)
//
// Item format (stored in the shared state):
//   { i: id, t: tool, c: "#rrggbb", w: width, p: [x, y, ...], s: text }
//   - Coordinates 0..10000 relative to the slide (x to width, y to height)
//   - w: width / font size, in thousandths of the slide width
//   - t: "kalem" | "fosfor" | "cizgi" | "ok" | "dikdortgen" | "elips" | "metin"

var PALET = ["#ff4d4f", "#ff9f1a", "#f7d038", "#2ecc71", "#1abc9c", "#3d8bfd", "#8e6cf1", "#ff5fa2", "#ffffff", "#1d1f24"]

function kisiRengi(ad) {
    var s = String(ad || "").toLowerCase(), h = 7
    for (var i = 0; i < s.length; ++i) h = (h * 31 + s.charCodeAt(i)) % 100003
    return PALET[h % 8]
}

function yeniKimlik() {
    return Date.now().toString(36) + Math.floor(Math.random() * 1679616).toString(36)
}

// ------------------------------------------------------------------ drawing
function px(v, W) { return v / 10000 * W }

function ciz(ctx, it, W, H) {
    if (!it || !it.p || it.p.length < 2) return
    var p = it.p
    var k = W / 1000
    ctx.save()
    ctx.strokeStyle = it.c
    ctx.fillStyle = it.c
    ctx.lineCap = "round"
    ctx.lineJoin = "round"
    ctx.globalAlpha = 1
    ctx.lineWidth = Math.max(1, it.w * k)
    var t = it.t
    if (t === "kalem" || t === "fosfor") {
        if (t === "fosfor") {
            ctx.globalAlpha = 0.35
            ctx.lineCap = "butt"
            ctx.lineWidth = Math.max(4, it.w * k * 3)
        }
        if (p.length === 2) {
            ctx.beginPath()
            ctx.arc(px(p[0], W), px(p[1], H), ctx.lineWidth / 2, 0, Math.PI * 2)
            ctx.fill()
        } else {
            ctx.beginPath()
            ctx.moveTo(px(p[0], W), px(p[1], H))
            for (var i = 2; i + 1 < p.length; i += 2) ctx.lineTo(px(p[i], W), px(p[i + 1], H))
            ctx.stroke()
        }
    } else if (t === "cizgi" || t === "ok") {
        if (p.length < 4) { ctx.restore(); return }
        var x1 = px(p[0], W), y1 = px(p[1], H), x2 = px(p[2], W), y2 = px(p[3], H)
        ctx.beginPath()
        ctx.moveTo(x1, y1)
        ctx.lineTo(x2, y2)
        ctx.stroke()
        if (t === "ok") {
            var a = Math.atan2(y2 - y1, x2 - x1)
            var L = Math.max(10, ctx.lineWidth * 4)
            ctx.beginPath()
            ctx.moveTo(x2, y2)
            ctx.lineTo(x2 - L * Math.cos(a - 0.45), y2 - L * Math.sin(a - 0.45))
            ctx.lineTo(x2 - L * Math.cos(a + 0.45), y2 - L * Math.sin(a + 0.45))
            ctx.closePath()
            ctx.fill()
        }
    } else if (t === "dikdortgen" || t === "elips") {
        if (p.length < 4) { ctx.restore(); return }
        var rx = Math.min(px(p[0], W), px(p[2], W)), ry = Math.min(px(p[1], H), px(p[3], H))
        var rw = Math.abs(px(p[2], W) - px(p[0], W)), rh = Math.abs(px(p[3], H) - px(p[1], H))
        ctx.beginPath()
        if (t === "dikdortgen") ctx.rect(rx, ry, rw, rh)
        else ctx.ellipse(rx, ry, rw, rh)
        ctx.stroke()
    } else if (t === "metin") {
        var boy = Math.max(8, it.w * k)
        ctx.font = "600 " + Math.round(boy) + "px sans-serif"
        ctx.textBaseline = "top"
        var satirlar = String(it.s || "").split("\n")
        for (var j = 0; j < satirlar.length; ++j)
            ctx.fillText(satirlar[j], px(p[0], W), px(p[1], H) + j * boy * 1.25)
    }
    ctx.restore()
}

function cizHepsi(ctx, ogeler, W, H, gizli) {
    for (var i = 0; i < ogeler.length; ++i) {
        var it = ogeler[i]
        if (gizli && gizli[it.i]) continue
        ciz(ctx, it, W, H)
    }
}

// ------------------------------------------------------------------ geometry (a = height/width ratio)
// Distances are measured in x units: y values are multiplied by a.
function kutu(it, a) {
    var p = it.p
    if (it.t === "metin") {
        var satirlar = String(it.s || "").split("\n"), uzun = 0
        for (var j = 0; j < satirlar.length; ++j) uzun = Math.max(uzun, satirlar[j].length)
        var boy = it.w * 10   // binde -> on binde
        return { x1: p[0], y1: p[1], x2: p[0] + uzun * boy * 0.58, y2: p[1] + satirlar.length * boy * 1.25 / a }
    }
    var x1 = 1e9, y1 = 1e9, x2 = -1e9, y2 = -1e9
    for (var i = 0; i + 1 < p.length; i += 2) {
        x1 = Math.min(x1, p[i]); x2 = Math.max(x2, p[i])
        y1 = Math.min(y1, p[i + 1]); y2 = Math.max(y2, p[i + 1])
    }
    return { x1: x1, y1: y1, x2: x2, y2: y2 }
}

function noktaDogru(x, y, ax, ay, bx, by) {
    var dx = bx - ax, dy = by - ay
    var L = dx * dx + dy * dy
    var t = L > 0 ? Math.max(0, Math.min(1, ((x - ax) * dx + (y - ay) * dy) / L)) : 0
    var qx = ax + t * dx - x, qy = ay + t * dy - y
    return Math.sqrt(qx * qx + qy * qy)
}

// is the point (x, y) within tol of the item?
function vurus(it, x, y, tol, a) {
    var p = it.p
    var tolW = tol + it.w * 5 * (it.t === "fosfor" ? 3 : 1)
    if (it.t === "metin" || it.t === "dikdortgen" || it.t === "elips") {
        var b = kutu(it, a)
        if (it.t === "metin")
            return x >= b.x1 - tol && x <= b.x2 + tol && y * a >= b.y1 * a - tol && y * a <= b.y2 * a + tol
        // shapes: near the edge or inside (so small shapes are easy to select)
        var icinde = x >= b.x1 && x <= b.x2 && y >= b.y1 && y <= b.y2
        if (icinde && (b.x2 - b.x1 < 1500 || (b.y2 - b.y1) * a < 1500)) return true
        if (it.t === "elips") {
            var cx = (b.x1 + b.x2) / 2, cy = (b.y1 + b.y2) / 2 * a
            var rx = Math.max(1, (b.x2 - b.x1) / 2), ry = Math.max(1, (b.y2 - b.y1) / 2 * a)
            var d = Math.sqrt(Math.pow((x - cx) / rx, 2) + Math.pow((y * a - cy) / ry, 2))
            return Math.abs(d - 1) * Math.min(rx, ry) <= tolW
        }
        var kenarlar = [[b.x1, b.y1, b.x2, b.y1], [b.x2, b.y1, b.x2, b.y2], [b.x2, b.y2, b.x1, b.y2], [b.x1, b.y2, b.x1, b.y1]]
        for (var k = 0; k < 4; ++k) {
            var e = kenarlar[k]
            if (noktaDogru(x, y * a, e[0], e[1] * a, e[2], e[3] * a) <= tolW) return true
        }
        return false
    }
    if (p.length === 2) return noktaDogru(x, y * a, p[0], p[1] * a, p[0], p[1] * a) <= tolW
    for (var i = 0; i + 3 < p.length; i += 2)
        if (noktaDogru(x, y * a, p[i], p[i + 1] * a, p[i + 2], p[i + 3] * a) <= tolW) return true
    return false
}

// The topmost (last drawn) matching item
function bul(ogeler, x, y, tol, a) {
    for (var i = ogeler.length - 1; i >= 0; --i)
        if (vurus(ogeler[i], x, y, tol, a)) return ogeler[i]
    return null
}

function tasi(it, dx, dy) {
    var n = JSON.parse(JSON.stringify(it))
    for (var i = 0; i + 1 < n.p.length; i += 2) {
        n.p[i] = Math.round(Math.max(0, Math.min(10000, n.p[i] + dx)))
        n.p[i + 1] = Math.round(Math.max(0, Math.min(10000, n.p[i + 1] + dy)))
    }
    return n
}

// Simplify a pen trace: drop points too close to each other (keeps the state small)
function sadelestir(p, enAz) {
    if (p.length <= 4) return p
    var out = [p[0], p[1]]
    for (var i = 2; i + 1 < p.length; i += 2) {
        var lx = out[out.length - 2], ly = out[out.length - 1]
        if (Math.abs(p[i] - lx) + Math.abs(p[i + 1] - ly) >= enAz || i + 2 >= p.length) out.push(p[i], p[i + 1])
    }
    return out
}
