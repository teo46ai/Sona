import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Administrator sign-in: an administrator account INDEPENDENT of the shared server password. The password is held only in this field, cleared on close.
Popup {
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 400
    modal: true
    focus: true
    padding: 24
    closePolicy: Popup.CloseOnEscape
    signal success()
    property string note: ""

    function begin() { note = ""; nameField.text = ""; pwField.text = ""; open(); nameField.field.forceActiveFocus() }
    function submit() {
        if (admin.busy) return
        note = ""
        admin.login(nameField.text, pwField.text)
    }
    onClosed: { pwField.text = ""; nameField.text = "" }
    Connections {
        target: admin
        function onLoginFailed(n) { dlg.note = n; pwField.text = "" }
        function onStateChanged() { if (admin.loggedIn && dlg.visible) { dlg.close(); dlg.success() } }
    }
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 14
        RowLayout {
            spacing: 10
            Icon { name: "shield"; size: 22; color: Theme.accent }
            Text { text: qsTr("Yönetici girişi"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("Bu sunucunun yönetici hesabıyla giriş yap. Sunucu şifresi değil, yöneticiye özel kullanıcı adı ve parola gerekir.")
            color: Theme.textDim; font.pixelSize: Theme.fontBody; wrapMode: Text.WordWrap
        }
        TextInputField { id: nameField; Layout.fillWidth: true; label: qsTr("Yönetici adı"); icon: "user"; onAccepted: pwField.field.forceActiveFocus() }
        TextInputField { id: pwField; Layout.fillWidth: true; label: qsTr("Parola"); icon: "lock"; password: true; onAccepted: dlg.submit() }
        Text { visible: dlg.note !== ""; text: dlg.note; color: Theme.danger; font.pixelSize: Theme.fontBody; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: dlg.close() }
            PrimaryButton { text: qsTr("Giriş yap"); busy: admin.busy; enabled: nameField.text.trim() !== "" && pwField.text !== ""; onClicked: dlg.submit() }
        }
    }
}
