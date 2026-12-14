import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Small window shown when a new version is found. Details in UpdatePanel.
Popup {
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 60 : 520, 520)
    modal: true
    focus: true
    padding: 22
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: Theme.sp3
        Text {
            text: qsTr("Güncelleme")
            color: Theme.text
            font.pixelSize: Theme.fontHeading
            font.weight: Font.Bold
        }
        UpdatePanel { Layout.fillWidth: true; onLater: dlg.close() }
    }
}
