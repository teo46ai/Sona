import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Bottom left: own user card + microphone/headset/settings
Rectangle {
    id: root
    implicitHeight: 58
    color: Theme.bg0

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 8
        spacing: 8

        Item {
            Layout.preferredWidth: 34
            Layout.preferredHeight: 34
            Avatar {
                anchors.fill: parent
                name: app.myName
                desc: app.myAvatar
                size: 34
                speaking: app.selfSpeaking
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: window.openSettings(0)
            }
            // status dot
            Rectangle {
                width: 13; height: 13; radius: 7
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: -2
                color: Theme.bg0
                Rectangle {
                    anchors.centerIn: parent
                    width: 9; height: 9; radius: 5
                    color: app.connectionState === 2 ? Theme.success : Theme.warning
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 0
            Text {
                text: app.myName
                color: Theme.text
                font.pixelSize: Theme.fontTitle
                font.weight: Font.Bold
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                // the "do not disturb" suffix shows in every state (H5: earlier it was added only in the last branch)
                text: (app.deafened ? qsTr("Sağırlaştırıldı")
                     : app.muted ? qsTr("Mikrofon kapalı")
                     : app.pttActive ? qsTr("Bas-konuş: konuşuyor")
                     : app.selfSpeaking ? qsTr("Konuşuyor")
                     : app.voiceChannelId ? qsTr("Seste") : qsTr("Çevrimiçi"))
                      + (appSettings.get(appSettings.revision, "ui/dnd") ? qsTr(" · rahatsız etme") : "")
                color: app.deafened || app.muted ? Theme.danger : app.selfSpeaking ? Theme.speaking : Theme.textMuted
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        IconButton {
            id: micBtn
            icon: app.muted || app.deafened ? "micOff" : "mic"
            active: app.muted || app.deafened
            tooltip: (app.muted ? qsTr("Mikrofonu aç (Ctrl+Shift+M)") : qsTr("Mikrofonu kapat (Ctrl+Shift+M)"))
                     + "
" + qsTr("Sağ tık: mikrofon seçimi")
            onClicked: app.toggleMute()
            onRightClicked: devPop.openFor(0, micBtn)
        }
        IconButton {
            id: spkBtn
            icon: app.deafened ? "headphonesOff" : "headphones"
            active: app.deafened
            tooltip: (app.deafened ? qsTr("Sağırlaştırmayı kaldır (Ctrl+Shift+D)") : qsTr("Sağırlaştır (Ctrl+Shift+D)"))
                     + "
" + qsTr("Sağ tık: hoparlör seçimi")
            onClicked: app.toggleDeafen()
            onRightClicked: devPop.openFor(1, spkBtn)
        }
        // quick device selection: created only when opened, released on close
        Loader {
            id: devPop
            active: false
            visible: false   // takes no room in the layout; the popup is drawn in the Overlay
            property int kind: 0
            property Item anchorItem: null
            function openFor(k, src) {
                kind = k; anchorItem = src
                active = true
                const p = src.mapToItem(Overlay.overlay, 0, 0)
                item.parent = Overlay.overlay
                item.kind = k
                item.x = Math.max(8, p.x - 120)
                item.y = p.y - item.implicitHeight - 8
                item.open()
            }
            sourceComponent: DevicePopover {
                onClosed: Qt.callLater(() => { if (!visible) devPop.active = false })
            }
        }
        IconButton {
            icon: "settings"
            tooltip: qsTr("Ayarlar (Ctrl+,)")
            onClicked: window.openSettings(1)
        }
    }
}
