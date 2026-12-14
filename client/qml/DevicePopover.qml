import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Quick audio device selection (B3): right click on the microphone/headset button. Created only when opened with a Loader
// in UserPanel; the device list is read once on opening. kind: 0 input (microphone), 1 output (speaker).
Popup {
    id: pop
    property int kind: 0
    property var devices: []
    readonly property string key: kind === 0 ? "audio/inputDevice" : "audio/outputDevice"
    readonly property string gainKey: kind === 0 ? "audio/inputGain" : "audio/outputVolume"

    function load() {
        devices = [qsTr("Sistem varsayılanı")].concat(kind === 0 ? app.inputDevices() : app.outputDevices())
    }
    onAboutToShow: load()

    width: 300
    padding: Theme.sp3
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { radius: Theme.radiusMd; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }

    contentItem: ColumnLayout {
        spacing: Theme.sp3
        ComboRow {
            Layout.fillWidth: true
            title: pop.kind === 0 ? qsTr("Giriş cihazı (mikrofon)") : qsTr("Çıkış cihazı (hoparlör)")
            model: pop.devices
            currentIndex: {
                const cur = appSettings.get(appSettings.revision, pop.key)
                const i = pop.devices.indexOf(cur)
                return i > 0 ? i : 0
            }
            onActivated: (i) => appSettings.setValue(pop.key, i === 0 ? "" : pop.devices[i])
        }
        SliderRow {
            Layout.fillWidth: true
            title: pop.kind === 0 ? qsTr("Giriş seviyesi") : qsTr("Çıkış seviyesi")
            suffix: "%"
            from: 0; to: 200; stepSize: 5
            value: appSettings.get(appSettings.revision, pop.gainKey)
            onMoved: (v) => appSettings.setValue(pop.gainKey, Math.round(v))
        }
        RowLayout {
            Layout.fillWidth: true
            PrimaryButton {
                variant: "ghost"
                implicitHeight: 32
                icon: "refresh"
                text: qsTr("Yenile")
                onClicked: pop.load()
            }
            Item { Layout.fillWidth: true }
            PrimaryButton {
                variant: "ghost"
                implicitHeight: 32
                text: qsTr("Ses ayarları")
                onClicked: { pop.close(); window.openSettings(1) }
            }
        }
    }
}
