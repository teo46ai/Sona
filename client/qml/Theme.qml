pragma Singleton
import QtQuick

QtObject {
    // ------------------------------------------------------------------ theme selection
    // Settings > General > Appearance: name (surfaces + text), accentName (accent color). Main.qml binds.
    property string name: "dark"
    property string accentName: "violet"
    property int density: 0                 // 0 comfortable, 1 compact (ui/density, bound by Main.qml)
    readonly property bool compact: density === 1
    property real uiScale: 1                // ui/fontScale (bound by Main.qml)
    property int chatSize: 14               // ui/chatFontSize
    property string chatFamily: Qt.application.font.family
    readonly property string monoFamily: "Consolas"   // code blocks in chat (Qt falls back to another monospace font)

    readonly property var themes: ({
        "dark": { title: qsTr("Gece"), light: false,
                  bg0: "#0b0d12", bg1: "#11141b", bg2: "#161921", bg3: "#1d212b", bg4: "#262b37",
                  border: "#262b36", borderStrong: "#343a48",
                  text: "#e9ebf1", textDim: "#a3a9b7", textMuted: "#6b7282" },
        "midnight": { title: qsTr("Lacivert"), light: false,
                  bg0: "#070b16", bg1: "#0c1222", bg2: "#10182b", bg3: "#172036", bg4: "#1f2a44",
                  border: "#1c2740", borderStrong: "#2a3756",
                  text: "#e6ecf7", textDim: "#a2b1cc", textMuted: "#6a7ca0" },
        "amoled": { title: qsTr("Siyah (OLED)"), light: false,
                  bg0: "#000000", bg1: "#050506", bg2: "#0a0a0c", bg3: "#141418", bg4: "#1f1f25",
                  border: "#1c1c22", borderStrong: "#2e2e36",
                  text: "#f0f0f3", textDim: "#a8a8b2", textMuted: "#72727e" },
        "graphite": { title: qsTr("Grafit"), light: false,
                  bg0: "#18191c", bg1: "#1e1f22", bg2: "#25262a", bg3: "#2e2f34", bg4: "#3a3b42",
                  border: "#33343a", borderStrong: "#46474f",
                  text: "#eeeef1", textDim: "#b3b4bb", textMuted: "#83848d" },
        "light": { title: qsTr("Açık"), light: true,
                  bg0: "#e3e5ea", bg1: "#eef0f3", bg2: "#ffffff", bg3: "#e9ebf0", bg4: "#dcdfe6",
                  border: "#dadde4", borderStrong: "#c3c8d1",
                  text: "#15171c", textDim: "#3d4351", textMuted: "#5f6676" }
    })
    readonly property var themeOrder: ["dark", "midnight", "amoled", "graphite", "light"]
    readonly property var accents: ({
        "violet": { title: qsTr("Mor"), c: "#7c5cff", h: "#9178ff", p: "#6a4af0" },
        "blue":   { title: qsTr("Mavi"), c: "#3b7cf6", h: "#5b94ff", p: "#2f68dc" },
        "teal":   { title: qsTr("Turkuaz"), c: "#0d9488", h: "#14ae9f", p: "#0b7c72" },
        "green":  { title: qsTr("Yeşil"), c: "#16a34a", h: "#22b85a", p: "#13883e" },
        "orange": { title: qsTr("Turuncu"), c: "#e8590c", h: "#f76d22", p: "#c94c0a" },
        "pink":   { title: qsTr("Pembe"), c: "#d6336c", h: "#e64b82", p: "#b8295a" },
        "red":    { title: qsTr("Kırmızı"), c: "#dc2f45", h: "#ee4a5e", p: "#bb2538" }
    })
    readonly property var accentOrder: ["violet", "blue", "teal", "green", "orange", "pink", "red"]

    readonly property var _p: themes[name] !== undefined ? themes[name] : themes["dark"]
    readonly property var _a: accents[accentName] !== undefined ? accents[accentName] : accents["violet"]
    readonly property bool isLight: _p.light === true

    // Surfaces (deep to high)
    readonly property color bg0: _p.bg0
    readonly property color bg1: _p.bg1
    readonly property color bg2: _p.bg2
    readonly property color bg3: _p.bg3
    readonly property color bg4: _p.bg4
    readonly property color border: _p.border
    readonly property color borderStrong: _p.borderStrong

    // Metin
    readonly property color text: _p.text
    readonly property color textDim: _p.textDim
    readonly property color textMuted: _p.textMuted

    // Accent (button text is white in every theme: accent colors chosen with enough contrast against white)
    readonly property color accent: _a.c
    readonly property color accentHover: _a.h
    readonly property color accentPressed: _a.p
    readonly property color accentSoft: Qt.rgba(accent.r, accent.g, accent.b, isLight ? 0.13 : 0.16)
    // text in accent color (link, mention): light tone on dark theme, dark tone on light
    readonly property color accentText: isLight ? Qt.darker(accent, 1.25) : Qt.tint(accent, Qt.rgba(1, 1, 1, 0.55))

    readonly property color success: isLight ? "#12924a" : "#2fd27a"
    readonly property color speaking: isLight ? "#1fb85f" : "#3ddc84"
    readonly property color danger: isLight ? "#d92845" : "#ff4d5e"
    readonly property color dangerSoft: Qt.rgba(danger.r, danger.g, danger.b, 0.14)
    readonly property color warning: isLight ? "#a86300" : "#ffb020"
    readonly property color live: "#ff3b4f"

    // Thin tints over surfaces (black instead of white in a light theme)
    readonly property color hoverTint: isLight ? Qt.rgba(0, 0, 0, 0.035) : Qt.rgba(1, 1, 1, 0.025)
    readonly property color cardHover: isLight ? Qt.rgba(0, 0, 0, 0.03) : Qt.rgba(1, 1, 1, 0.04)
    readonly property color cardBorder: isLight ? Qt.rgba(0, 0, 0, 0.09) : Qt.rgba(1, 1, 1, 0.07)
    readonly property color cardBorderHover: isLight ? Qt.rgba(0, 0, 0, 0.22) : Qt.rgba(1, 1, 1, 0.22)
    readonly property color scrollThumb: isLight ? Qt.rgba(0, 0, 0, 0.2) : Qt.rgba(1, 1, 1, 0.16)
    readonly property color scrollThumbHover: isLight ? Qt.rgba(0, 0, 0, 0.32) : Qt.rgba(1, 1, 1, 0.30)
    readonly property color scrollThumbPressed: isLight ? Qt.rgba(0, 0, 0, 0.45) : Qt.rgba(1, 1, 1, 0.42)
    readonly property color tooltipBg: isLight ? "#1d2027" : "#05060a"
    readonly property color tooltipText: "#f1f2f5"
    readonly property color switchOff: isLight ? "#b9bfca" : bg4    // background of an off switch (the white knob stays visible)
    readonly property color popupBg: isLight ? "#ffffff" : bg0      // menus, popups
    readonly property color modalDim: isLight ? Qt.rgba(0.06, 0.07, 0.1, 0.45) : Qt.rgba(0, 0, 0, 0.62)
    readonly property color mentionBg: Qt.rgba(1, 0.69, 0.13, isLight ? 0.14 : 0.08)

    // Room name colors (stored as #rrggbb on the server; made readable per theme when shown)
    readonly property var roomColors: ["#f87171", "#fb923c", "#fbbf24", "#a3e635", "#34d399", "#22d3ee",
                                       "#60a5fa", "#818cf8", "#a78bfa", "#f472b6", "#e879f9", "#94a3b8"]
    // Oda simgeleri (sunucuda "preset:<anahtar>")
    readonly property var roomIcons: ["hash", "message", "volume", "gamepad", "music", "headphones", "mic", "film",
                                      "camera", "image", "book", "code", "bot", "coffee", "megaphone", "bell",
                                      "star", "heart", "flame", "zap", "rocket", "trophy", "briefcase", "home",
                                      "globe", "palette", "shield", "lock", "calendar", "sparkle", "sun", "moon"]

    // ---- readability: bring the given color to at least ~3.6:1 contrast against the background
    function _lin(x) { return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4) }
    function luminance(c) { return 0.2126 * _lin(c.r) + 0.7152 * _lin(c.g) + 0.0722 * _lin(c.b) }
    function contrast(a, b) {
        const la = luminance(a), lb = luminance(b)
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
    }
    property var _readCache: ({})
    function readable(c, bg) {
        if (c === undefined || c === null || c === "") return text
        const back = bg === undefined ? bg2 : Qt.lighter(bg, 1.0)
        const key = String(c) + "|" + String(back)
        const hit = _readCache[key]
        if (hit !== undefined) return hit
        let col = Qt.lighter(c, 1.0)
        for (let i = 0; i < 10 && contrast(col, back) < 3.6; ++i)
            col = luminance(back) > 0.4 ? Qt.darker(col, 1.15) : Qt.lighter(col, 1.12)
        _readCache[key] = col
        return col
    }

    // Media surfaces (stream, viewer, over images): dark regardless of theme
    readonly property color textOnColor: "#ffffff"          // text and icon over accent/danger/media backgrounds
    readonly property color mediaBg: "#07080b"
    readonly property color mediaTileBorder: "#1a1d26"
    readonly property color mediaText: "#d6dae3"
    readonly property color mediaTextDim: "#b9bfcc"
    readonly property color scrimSoft: Qt.rgba(0, 0, 0, 0.45)   // semi transparent layers over media
    readonly property color scrim: Qt.rgba(0, 0, 0, 0.62)
    readonly property color scrimStrong: Qt.rgba(0, 0, 0, 0.8)
    readonly property color mediaLine: Qt.rgba(1, 1, 1, 0.12)    // thin line/edge over media
    readonly property color textOnWarning: "#1b1400"
    readonly property color titleClose: "#e81123"               // Windows close button
    readonly property color meterGood: isLight ? "#1a8a50" : "#1f9d5c"
    // Semantic semi transparent tones
    readonly property color warningSoft: Qt.rgba(warning.r, warning.g, warning.b, isLight ? 0.14 : 0.12)
    readonly property color liveSoft: Qt.rgba(live.r, live.g, live.b, 0.10)
    readonly property color dangerBorder: Qt.rgba(danger.r, danger.g, danger.b, 0.5)
    readonly property color dangerText: isLight ? Qt.darker(danger, 1.1) : Qt.tint(danger, Qt.rgba(1, 1, 1, 0.45))
    readonly property color focusRing: accent
    readonly property color unreadBadge: isLight ? "#5f6676" : "#c7ccd6"     // neutral unread pill
    readonly property color unreadBadgeText: isLight ? "#ffffff" : "#11141b"
    readonly property color mentionBadge: danger

    // Chat HTML is produced in C++ with the default (dark, purple accent) colors; ChatView converts to the theme
    readonly property color chatLink: accentText
    readonly property color chatMention: accentText
    readonly property color chatCodeBg: isLight ? "#e4e7ee" : "#2b2f3a"

    // Font scale (pixels). 17 different sizes were reduced to 9 steps.
    readonly property int fontBadge: Math.round(9 * uiScale)       // uppercase badges (LIVE)
    readonly property int fontTiny: Math.round(10 * uiScale)
    readonly property int fontSmall: Math.round(11 * uiScale)      // secondary information, time, status line
    readonly property int fontCaption: Math.round(12 * uiScale)    // description, list subline
    readonly property int fontBody: Math.round(13 * uiScale)       // list line, button
    readonly property int fontBodyLg: Math.round(14 * uiScale)     // message body, input
    readonly property int fontTitle: Math.round(15 * uiScale)      // name, panel title
    readonly property int fontHeading: Math.round(18 * uiScale)    // window/room title
    readonly property int fontDisplay: Math.round(26 * uiScale)    // welcome, profile name

    // Spacing scale
    readonly property int sp1: 4
    readonly property int sp2: 8
    readonly property int sp3: 12
    readonly property int sp4: 16
    readonly property int sp6: 24

    // Corner radii (no large rounding)
    readonly property int radiusSm: 4        // badge, small input
    readonly property int radius: 6          // button, menu item, card
    readonly property int radiusMd: 8        // menu, drop-down
    readonly property int radiusLg: 12       // dialog window
    readonly property int radiusSmall: 6     // old name (backward compatibility)

    readonly property int tooltipDelay: 500
    readonly property int animFast: 120
    readonly property int animNormal: 220

    readonly property var avatarPalette: ["#7c5cff", "#3b82f6", "#06b6d4", "#10b981", "#f59e0b",
                                          "#ef4444", "#ec4899", "#8b5cf6", "#14b8a6", "#f97316"]

    // Profile presets (stored on the server as "preset:N")
    readonly property var avatarEmojis: ["🦊", "🐼", "🐯", "🐸", "🐵", "🦁", "🐙", "🐧",
                                         "👾", "🤖", "🎧", "🎮", "🚀", "🌙", "🔥", "⚡"]
    readonly property var bannerPresets: [["#7c5cff", "#06b6d4"], ["#ff6b6b", "#feca57"], ["#1dd1a1", "#0b6e4f"],
                                          ["#5f27cd", "#1e1250"], ["#ff9ff3", "#8e44ad"], ["#48dbfb", "#1e3799"],
                                          ["#576574", "#1b1f26"], ["#ee5253", "#5f27cd"], ["#f8b500", "#ff6f61"],
                                          ["#00b894", "#0984e3"], ["#2d3436", "#000000"], ["#fd79a8", "#6c5ce7"]]
    readonly property string emojiFont: Qt.platform.os === "windows" ? "Segoe UI Emoji"
                                      : Qt.platform.os === "osx" ? "Apple Color Emoji" : "Noto Color Emoji"

    function presetIndex(desc) {
        return desc && desc.indexOf("preset:") === 0 ? parseInt(desc.substring(7)) : -1
    }

    function avatarColor(name) {
        let h = 0
        const s = name || ""
        for (let i = 0; i < s.length; ++i)
            h = (h * 31 + s.charCodeAt(i)) >>> 0
        return avatarPalette[h % avatarPalette.length]
    }

    function formatBitrate(kbps) {
        if (kbps >= 1000)
            return (kbps / 1000).toFixed(1) + " Mbps"
        return kbps + " kbps"
    }
}
