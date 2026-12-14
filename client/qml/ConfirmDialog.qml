import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Common confirm window (destructive actions). Single instance in Main.qml, created only when opened with LazyPopup:
//   window.confirm({ title, text, confirmText, danger }, function () { ... })
Popup {
    id: dlg
    property string title
    property string text
    property string confirmText: qsTr("Onayla")
    property bool danger: true
    property bool enterAccepts: true    // false: with an interruption risk Enter does not confirm
    property var acceptFn: null

    function ask(opts, accept) {
        title = opts.title || ""
        text = opts.text || ""
        confirmText = opts.confirmText || qsTr("Onayla")
        danger = opts.danger !== false
        enterAccepts = opts.enterAccepts !== false
        acceptFn = accept
        open()
    }
    function accept() {
        const f = acceptFn
        acceptFn = null
        close()
        if (f) f()
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 420
    modal: true
    focus: true
    padding: 22
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onClosed: acceptFn = null
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.animFast } }
    contentItem: ColumnLayout {
        spacing: Theme.sp3
        Text {
            textFormat: Text.PlainText
            text: dlg.title
            color: Theme.text
            font.pixelSize: Theme.fontHeading
            font.weight: Font.Bold
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
        Text {
            visible: dlg.text !== ""
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: dlg.text
            color: Theme.textDim
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.sp1
            spacing: Theme.sp2
            Item { Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("Vazgeç"); onClicked: dlg.close() }
            PrimaryButton {
                id: okBtn
                text: dlg.confirmText
                variant: dlg.danger ? "danger" : "primary"
                onClicked: dlg.accept()
            }
        }
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: dlg.visible && dlg.enterAccepts
        onActivated: dlg.accept()
    }
}
