import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Local chat search (B4): only in the loaded messages of this conversation. Opened with a Loader in ChatView by Ctrl+F.
// The search waits 250 ms and runs once (not on every key); a clicked result scrolls to the line.
Popup {
    id: pop
    property var results: []
    signal jump(int row)

    width: 380
    height: Math.min(440, col.implicitHeight + 2 * padding)
    padding: Theme.sp3
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { radius: Theme.radiusMd; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }
    onOpened: { field.text = ""; results = []; field.forceActiveFocus() }

    Timer {
        id: debounce
        interval: 250
        onTriggered: pop.results = app.searchLoaded(field.text)
    }

    contentItem: ColumnLayout {
        id: col
        spacing: Theme.sp2
        TextField {
            id: field
            Layout.fillWidth: true
            placeholderText: qsTr("Bu sohbette ara (yalnızca yüklenmiş mesajlar)")
            placeholderTextColor: Theme.textMuted
            color: Theme.text
            font.pixelSize: Theme.fontBody
            selectByMouse: true
            background: Rectangle { radius: Theme.radius; color: Theme.bg0; border.width: 1; border.color: field.activeFocus ? Theme.focusRing : Theme.border }
            onTextChanged: debounce.restart()
            Keys.onDownPressed: if (pop.results.length) { list.currentIndex = 0; list.forceActiveFocus() }
            onAccepted: if (pop.results.length) pop.jump(pop.results[0].row)
        }
        Text {
            visible: field.text.trim().length >= 2 && pop.results.length === 0 && !debounce.running
            text: qsTr("Sonuç yok. Daha eski mesajlar için sohbette yukarı kaydırıp tekrar ara.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 340)
            clip: true
            model: pop.results
            keyNavigationWraps: true
            highlightMoveDuration: 0
            ScrollBar.vertical: ThinScrollBar {}
            Keys.onReturnPressed: if (currentIndex >= 0) pop.jump(pop.results[currentIndex].row)
            Keys.onEnterPressed: if (currentIndex >= 0) pop.jump(pop.results[currentIndex].row)
            delegate: Rectangle {
                required property var modelData
                required property int index
                width: ListView.view.width
                height: resCol.implicitHeight + 12
                radius: Theme.radius
                color: ListView.isCurrentItem && list.activeFocus ? Theme.accentSoft : resMa.containsMouse ? Theme.hoverTint : "transparent"
                Column {
                    id: resCol
                    x: Theme.sp2
                    y: 6
                    width: parent.width - 2 * Theme.sp2
                    spacing: 2
                    Text {
                        text: modelData.userName + "  ·  " + modelData.time
                        color: Theme.textDim
                        font.pixelSize: Theme.fontSmall
                        font.weight: Font.DemiBold
                    }
                    Text {
                        width: parent.width
                        text: modelData.snippet
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }
                }
                MouseArea {
                    id: resMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: pop.jump(modelData.row)
                }
            }
        }
    }
}
