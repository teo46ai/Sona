import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// First sign-in: asks for the user name after the server verified the password (used by ConnectView).
// The error text comes from app.lastError (invalid name, name in use, bound to another computer...).
Popup {
    id: dlg
    property bool done: false
    signal submitted(string name)
    signal cancelled()

    function ask() {
        done = false
        open()
        nameField.field.forceActiveFocus()
    }
    function submit() {
        if (nameField.text.trim() === "") return
        done = true
        close()
        dlg.submitted(nameField.text.trim())
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 420
    modal: true
    focus: true
    padding: 22
    closePolicy: Popup.CloseOnEscape
    onClosed: if (!done) dlg.cancelled()
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.animFast } }
    contentItem: ColumnLayout {
        spacing: Theme.sp3
        Text {
            text: qsTr("Kullanıcı adın ne olsun?")
            color: Theme.text
            font.pixelSize: Theme.fontHeading
            font.weight: Font.Bold
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("Diğerleri seni bu adla görür. Ad bu bilgisayara bağlanır; bir sonraki girişte sorulmaz.")
            color: Theme.textDim
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
        TextInputField {
            id: nameField
            Layout.fillWidth: true
            placeholder: qsTr("Kullanıcı adı")
            icon: "user"
            field.maximumLength: 32
            error: app.lastError !== ""
            onAccepted: dlg.submit()
        }
        Text {
            visible: app.lastError !== ""
            Layout.fillWidth: true
            text: app.lastError
            color: Theme.isLight ? Theme.danger : Theme.dangerText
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
                text: qsTr("Devam")
                enabled: nameField.text.trim() !== ""
                onClicked: dlg.submit()
            }
        }
    }
}
