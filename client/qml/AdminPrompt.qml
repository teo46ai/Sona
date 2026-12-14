import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Small input window of the admin panel: ask({title, text, okText, danger, fields:[{key,label,value,options}]}, function(values){})
// with options a drop-down (text/value), else a text field.
Popup {
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 420
    modal: true
    focus: true
    padding: 22
    closePolicy: Popup.CloseOnEscape
    property string title
    property string text
    property string okText: qsTr("Tamam")
    property bool danger: false
    property var fields: []
    property var acceptFn: null
    property var fieldItems: ({})

    function ask(opts, fn) {
        title = opts.title || ""; text = opts.text || ""; okText = opts.okText || qsTr("Tamam")
        danger = opts.danger === true; fields = opts.fields || []; acceptFn = fn
        open()
    }
    function accept() {
        const v = {}
        for (let i = 0; i < fields.length; ++i) {
            const it = rep.itemAt(i)
            v[fields[i].key] = it.val()
        }
        const f = acceptFn
        close()
        if (f) f(v)
    }
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 12
        Text { text: dlg.title; color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        Text { visible: dlg.text !== ""; text: dlg.text; color: Theme.textDim; font.pixelSize: Theme.fontBody; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        Repeater {
            id: rep
            model: dlg.fields
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 4
                function val() { return modelData.options ? combo.model[combo.currentIndex].value : tf.text }
                Text { text: modelData.label; color: Theme.textDim; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold }
                TextField {
                    id: tf
                    visible: !modelData.options
                    Layout.fillWidth: true
                    text: modelData.value !== undefined ? String(modelData.value) : ""
                    color: Theme.text
                    selectByMouse: true
                    onAccepted: dlg.accept()
                    background: Rectangle { radius: 8; color: Theme.bg1; border.width: 1; border.color: tf.activeFocus ? Theme.accent : Theme.border }
                }
                ComboBox {
                    id: combo
                    visible: !!modelData.options
                    Layout.fillWidth: true
                    model: modelData.options || []
                    textRole: "text"
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: dlg.close() }
            PrimaryButton { variant: dlg.danger ? "danger" : "primary"; text: dlg.okText; onClicked: dlg.accept() }
        }
    }
}
