import QtQuick
import QtQuick.Controls

// Code block of a chat message (it. 24.9): monospace, exact text, copy, collapsed preview with expand, optional wrapping.
// The text is inert: plain text only (never HTML, never executed). Line numbers are not drawn, so a selection or "Copy code"
// is exactly the source. Colors come from the C++ highlighter (codeTools) and are lazy: only this block's document.
Rectangle {
    id: blk
    property string code: ""          // exact source (no fences)
    property string preview: ""       // first lines, shown while collapsed
    property string lang: ""          // label as typed ("" = none)
    property string hl: ""            // canonical language for coloring ("" = plain)
    property int lines: 0
    property bool plain: false        // big ordinary text shown as a block
    property bool expanded: false
    property bool wrap: false
    property bool copied: false
    readonly property int previewLines: 20
    readonly property bool collapsible: lines > previewLines
    readonly property int pad: 8
    readonly property int maxExpandedHeight: 480

    implicitHeight: header.height + view.height + (collapsible ? foot.height : 0)
    radius: 8
    color: Theme.bg1
    border.width: 1
    border.color: Theme.border
    clip: true

    // code stays left-to-right, also in right-to-left interface languages
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    FontMetrics { id: fm; font.family: Theme.monoFamily; font.pixelSize: Theme.chatSize - 1 }

    Timer { id: copiedTimer; interval: 1500; onTriggered: blk.copied = false }

    Item {
        id: header
        width: parent.width
        height: 26
        Text {
            anchors.left: parent.left
            anchors.leftMargin: blk.pad + 2
            anchors.verticalCenter: parent.verticalCenter
            text: (blk.lang !== "" ? blk.lang + "  ·  " : "") + qsTr("%1 satır").arg(blk.lines)
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
        }
        Row {
            anchors.right: parent.right
            anchors.rightMargin: blk.pad
            anchors.verticalCenter: parent.verticalCenter
            spacing: 14
            Text {
                text: qsTr("Satırları kaydır")
                color: blk.wrap ? Theme.accentText : (wrapMa.containsMouse ? Theme.text : Theme.textMuted)
                font.pixelSize: Theme.fontSmall
                MouseArea { id: wrapMa; anchors.fill: parent; anchors.margins: -4; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: blk.wrap = !blk.wrap }
            }
            Text {
                text: blk.copied ? qsTr("Kopyalandı") : qsTr("Kodu kopyala")
                color: blk.copied ? Theme.success : (copyMa.containsMouse ? Theme.text : Theme.accentText)
                font.pixelSize: Theme.fontSmall
                font.weight: Font.DemiBold
                MouseArea {
                    id: copyMa
                    anchors.fill: parent
                    anchors.margins: -4
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    // the complete exact source, also while only the preview is shown; no fences, no line numbers
                    onClicked: { app.copyText(blk.code); blk.copied = true; copiedTimer.restart() }
                }
            }
        }
    }

    Rectangle { y: header.height - 1; width: parent.width; height: 1; color: Theme.border; opacity: 0.6 }

    Flickable {
        id: view
        y: header.height
        width: parent.width
        // collapsed: at most previewLines lines; expanded: at most maxExpandedHeight, then it scrolls inside the block
        height: Math.min(edit.contentHeight + 2 * blk.pad, blk.expanded ? blk.maxExpandedHeight : blk.previewLines * fm.lineSpacing + 2 * blk.pad)
        contentWidth: blk.wrap ? width : Math.max(width, edit.contentWidth + 2 * blk.pad)
        contentHeight: edit.contentHeight + 2 * blk.pad
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentWidth > width + 1 || contentHeight > height + 1
        ScrollBar.horizontal: ThinScrollBar { policy: blk.wrap ? ScrollBar.AlwaysOff : ScrollBar.AsNeeded }
        ScrollBar.vertical: ThinScrollBar { policy: blk.expanded && view.contentHeight > view.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }

        TextEdit {
            id: edit
            x: blk.pad
            y: blk.pad
            width: blk.wrap ? view.width - 2 * blk.pad : Math.max(view.width - 2 * blk.pad, implicitWidth)
            text: blk.expanded ? blk.code : blk.preview
            textFormat: TextEdit.PlainText
            wrapMode: blk.wrap ? TextEdit.Wrap : TextEdit.NoWrap
            readOnly: true
            selectByMouse: true
            persistentSelection: true
            color: Theme.text
            selectionColor: Theme.accent
            font.family: Theme.monoFamily
            font.pixelSize: Theme.chatSize - 1
            tabStopDistance: fm.averageCharacterWidth * 4
            horizontalAlignment: TextEdit.AlignLeft
            Component.onCompleted: blk.recolor()
        }
    }

    // "Expand code" / "Collapse code": only for blocks taller than the preview
    Item {
        id: foot
        visible: blk.collapsible
        y: header.height + view.height
        width: parent.width
        height: visible ? 28 : 0
        Rectangle { width: parent.width; height: 1; color: Theme.border; opacity: 0.6 }
        Text {
            anchors.centerIn: parent
            text: blk.expanded ? qsTr("Kodu daralt") : qsTr("Kodu genişlet")
            color: expMa.containsMouse ? Theme.text : Theme.accentText
            font.pixelSize: Theme.fontSmall
            font.weight: Font.DemiBold
        }
        MouseArea { id: expMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: blk.expanded = !blk.expanded }
    }

    function recolor() {
        // plain (big ordinary text) and unknown languages stay uncolored; colors never touch the text itself
        codeTools.attach(edit.textDocument, blk.plain ? "" : blk.hl, Theme.accentText, Theme.success, Theme.textMuted, Theme.warning)
    }
}
