import QtQuick

// Root of the separate activity window: the tile background of the main window and the Controls palette.
// (The activity is not a child of the main ApplicationWindow, so the palette is not inherited.)
Rectangle {
    color: Theme.bg1

    palette.window: Theme.bg2
    palette.windowText: Theme.text
    palette.base: Theme.bg0
    palette.text: Theme.text
    palette.button: Theme.bg3
    palette.buttonText: Theme.text
    palette.toolTipBase: Theme.tooltipBg
    palette.toolTipText: Theme.tooltipText
    palette.highlight: Theme.accent
    palette.highlightedText: Theme.textOnColor
    palette.light: Theme.bg4
    palette.mid: Theme.borderStrong
    palette.dark: Theme.bg0
    palette.placeholderText: Theme.textMuted
    palette.alternateBase: Theme.bg3
}
