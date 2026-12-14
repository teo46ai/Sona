import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Item {
    id: root
    readonly property bool connecting: app.connectionState === 1
    readonly property var servers: appSettings.savedServers
    property bool advanced: false     // Advanced section: user name, fingerprint, old server
    property bool nameAsked: false    // the name window was opened during this connection attempt

    function applyConnectionFile() {
        const d = window.pendingFill
        if (!d) return
        window.pendingFill = null
        hostField.text = d.address
        const known = servers.find(s => root.hostText(s) === d.address)
        userField.text = known ? known.username : ""   // unknown server: it asks for a name after the password
        pinField.text = d.fingerprint
        legacyBox.checked = false
        passField.text = ""
        rememberBox.checked = false
        autoBox.checked = false
        root.advanced = d.fingerprint !== ""
        passField.field.forceActiveFocus()
    }
    Connections { target: window; function onPendingFillChanged() { root.applyConnectionFile() } }
    FileDialog {
        id: connectionDialog
        objectName: "connectionDialog"
        title: qsTr("Bağlantı dosyası aç")
        nameFilters: ["Sona (*.sona)"]
        onAccepted: app.openConnectionFile(selectedFile)
    }
    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: (drop) => {
            if (drop.urls.length === 1 && drop.urls[0].toString().toLowerCase().endsWith(".sona")) {
                app.openConnectionFile(drop.urls[0])
                drop.accept()
            }
        }
    }

    function fillFrom(index) {
        const s = servers[index]
        if (!s) return
        hostField.text = root.hostText(s)
        userField.text = s.username
        passField.text = ""
        rememberBox.checked = s.hasPassword
        autoBox.checked = s.autoConnect
        pinField.text = s.pin || ""
        legacyBox.checked = !!s.legacyInsecure
        root.advanced = !!s.pin || !!s.legacyInsecure
        passField.field.forceActiveFocus()
    }

    // The port is fixed (7777). For another port the address can be written "ip:port" (parsed by C++).
    function hostText(s) { return s.port && s.port !== 7777 ? s.host + ":" + s.port : s.host }
    function startConnect() {
        root.nameAsked = false
        app.connectToServer(hostField.text, 7777, userField.text, passField.text, rememberBox.checked, autoBox.checked,
                            pinField.text, legacyBox.checked)
    }
    function doConnect() {
        if (!legacyBox.checked) { startConnect(); return }
        window.confirm({ title: qsTr("Şifresiz bağlantı"), confirmText: qsTr("Şifresiz bağlan"),
                         text: qsTr("Bu bağlantı şifrelenmez ve sunucunun kimliği doğrulanmaz. Aynı ağdaki ya da yoldaki biri şifreyi, mesajları, sesi ve görüntüyü okuyabilir veya değiştirebilir. Yalnızca eski bir sunucuya güvendiğiniz bir ağda bağlanın.") },
                       () => root.startConnect())
    }

    Component.onCompleted: {
        if (servers.length > 0) {
            hostField.text = root.hostText(servers[0])
            userField.text = servers[0].username
            rememberBox.checked = servers[0].hasPassword
            autoBox.checked = servers[0].autoConnect
            pinField.text = servers[0].pin || ""
            legacyBox.checked = !!servers[0].legacyInsecure
            root.advanced = !!servers[0].pin || !!servers[0].legacyInsecure
        }
        // 15.2.2: the connect screen is now created when needed; if the name request (first sign-in) came without the screen, ask now
        if (app.nameRequired) Qt.callLater(nameDlg.ask)
        applyConnectionFile()
    }

    NameDialog {
        id: nameDlg
        onSubmitted: (name) => { root.nameAsked = true; app.submitUsername(name) }
        onCancelled: app.cancelNameRequest()
    }
    Connections {
        target: app
        function onNameRequiredChanged() { if (app.nameRequired) nameDlg.ask() }
        // server identity could not be verified / saved fingerprint stale: the relevant field opens in Advanced
        function onTrustProblemChanged() { if (app.trustProblem !== "") root.advanced = true }
        // if the name is rejected by the server (in use, bound to another computer...) the window reopens with the error text
        function onConnectionStateChanged() {
            if (app.connectionState === 0 && root.nameAsked && app.lastError !== "" && !app.nameRequired) nameDlg.ask()
        }
    }

    // ------------------------------------------- moving background (cheap: prerendered glow textures)
    // 16.1: motion is under 1 pixel per frame, so instead of redrawing the whole window every vsync (60 Hz) it is stepped
    // at ~15 Hz; position computed from real elapsed time (same orbit and speed). Stops 20 s after no input
    // (still scene: no redraw), resumes where it left off on mouse move / focus change / window activation.
    HoverHandler { onPointChanged: bg.wake() }
    Connections {
        target: root.Window.window
        function onActiveFocusItemChanged() { bg.wake() }
        function onActiveChanged() { bg.wake() }
    }
    Rectangle { anchors.fill: parent; color: Theme.bg0 }
    Item {
        id: bg
        anchors.fill: parent
        clip: true
        property real t: 0
        property bool resting: false
        property real elapsed: 0      // total time the animation has processed (ms)
        property double lastStep: 0
        function wake() {
            if (resting) resting = false
            if (root.visible) restTimer.restart()
        }
        // runs only while the connect screen is visible: an animation running while hidden causes a redraw every frame
        Timer {
            interval: 66
            repeat: true
            running: root.visible && !bg.resting && !frame.moving && Qt.application.state === Qt.ApplicationActive
            onRunningChanged: if (running) bg.lastStep = Date.now()
            onTriggered: {
                const now = Date.now()
                bg.elapsed = (bg.elapsed + Math.min(now - bg.lastStep, 250)) % 26000
                bg.lastStep = now
                bg.t = bg.elapsed / 26000 * Math.PI * 2
            }
        }
        Timer {
            id: restTimer
            interval: 20000
            running: root.visible
            onTriggered: bg.resting = true
        }
        Image {
            source: "image://glow/" + String(Theme.accent).substring(1, 7)
            sourceSize.width: 512
            width: Math.max(bg.width, bg.height) * 1.1
            height: width
            opacity: Theme.isLight ? 0.22 : 0.32
            x: bg.width * (0.25 + 0.08 * Math.sin(bg.t)) - width / 2
            y: bg.height * (0.30 + 0.08 * Math.cos(bg.t)) - height / 2
        }
        Image {
            source: "image://glow/06b6d4"
            sourceSize.width: 512
            width: Math.max(bg.width, bg.height)
            height: width
            opacity: 0.18
            x: bg.width * (0.80 + 0.07 * Math.cos(bg.t * 1.3)) - width / 2
            y: bg.height * (0.75 + 0.06 * Math.sin(bg.t * 1.3)) - height / 2
        }
    }

    // ---------------------------------------------------------- ana kart
    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, root.servers.length > 0 ? 900 : 480)
        height: Math.min(parent.height - 48, 700)
        radius: 16
        color: Qt.rgba(Theme.bg2.r, Theme.bg2.g, Theme.bg2.b, 0.92)
        border.width: 1
        border.color: Theme.border

        Behavior on width { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // ------------------------------------------------ saved servers
            Rectangle {
                visible: root.servers.length > 0
                Layout.fillHeight: true
                Layout.preferredWidth: 380
                color: Theme.isLight ? Qt.rgba(0, 0, 0, 0.035) : Qt.rgba(0, 0, 0, 0.18)
                radius: 16

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 28
                    spacing: 16

                    Text {
                        text: qsTr("Kayıtlı Sunucular")
                        color: Theme.text
                        font.pixelSize: Theme.fontHeading
                        font.weight: Font.Bold
                    }
                    Text {
                        text: qsTr("Tek tıkla bağlan. Şifresi kayıtlı olmayanlar forma doldurulur.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    ListView {
                        id: serverList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 8
                        model: root.servers
                        ScrollBar.vertical: ThinScrollBar {}

                        delegate: Rectangle {
                            id: srv
                            width: serverList.width
                            height: 64
                            radius: 10
                            color: srvMa.containsMouse ? Theme.bg4 : Theme.bg3
                            border.width: 1
                            border.color: srvMa.containsMouse ? Theme.borderStrong : "transparent"
                            Behavior on color { ColorAnimation { duration: Theme.animFast } }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 8
                                spacing: 12

                                Item {
                                    Layout.preferredWidth: 40
                                    Layout.preferredHeight: 40
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: !modelData.icon
                                        radius: 12
                                        color: Theme.avatarColor(modelData.name)
                                        Text {
                                            anchors.centerIn: parent
                                            text: typography.initial(modelData.name || "?")
                                            color: Theme.textOnColor
                                            font.pixelSize: Theme.fontHeading
                                            font.weight: Font.Bold
                                        }
                                    }
                                    Avatar {
                                        anchors.fill: parent
                                        visible: !!modelData.icon
                                        name: modelData.name || ""
                                        imageKey: "#sunucu"
                                        desc: modelData.icon || ""
                                        size: 40
                                        square: true
                                        showRing: false
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    RowLayout {
                                        spacing: 6
                                        Text {
                                            text: modelData.name
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBodyLg
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                            Layout.maximumWidth: 170
                                        }
                                        Icon { visible: modelData.hasPassword; name: "lock"; size: 13; color: Theme.textMuted }
                                        Rectangle {
                                            visible: modelData.autoConnect
                                            radius: 4
                                            color: Theme.accentSoft
                                            implicitWidth: autoLbl.implicitWidth + 10
                                            implicitHeight: 18
                                            Text {
                                                id: autoLbl
                                                anchors.centerIn: parent
                                                text: qsTr("OTO")
                                                color: Theme.accentText
                                                font.pixelSize: Theme.fontTiny
                                                font.weight: Font.Bold
                                            }
                                        }
                                    }
                                    Text {
                                        text: qsTr("%1 olarak").arg(modelData.username)
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }
                                IconButton {
                                    visible: srvMa.containsMouse || hovered
                                    icon: "edit"
                                    iconSize: 16
                                    tooltip: qsTr("Forma doldur")
                                    onClicked: root.fillFrom(index)
                                }
                                IconButton {
                                    visible: srvMa.containsMouse || hovered
                                    icon: "trash"
                                    iconSize: 16
                                    iconColor: hovered ? Theme.danger : Theme.textDim
                                    tooltip: qsTr("Kaldır (Shift: onaysız)")
                                    onClicked: {
                                        const i = index
                                        // with Shift held no confirmation (same pattern as deleting messages)
                                        if (app.keyboardModifiers() & Qt.ShiftModifier) { appSettings.removeServer(i); return }
                                        window.confirm({ title: qsTr("Kayıtlı sunucuyu kaldır"), confirmText: qsTr("Kaldır"),
                                                         text: qsTr("Bu sunucu kayıtlı listeden kaldırılacak; kayıtlı şifresi de silinir.") },
                                                       () => appSettings.removeServer(i))
                                    }
                                }
                            }
                            MouseArea {
                                id: srvMa
                                anchors.fill: parent
                                hoverEnabled: true
                                z: -1
                                cursorShape: Qt.PointingHandCursor
                                enabled: !root.connecting
                                onClicked: modelData.hasPassword ? app.connectSaved(index) : root.fillFrom(index)
                            }
                        }
                    }
                }
            }

            // ------------------------------------------------------- form
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 64, 400)
                    spacing: 16

                    RowLayout {
                        spacing: 14
                        Rectangle {
                            Layout.preferredWidth: 52
                            Layout.preferredHeight: 52
                            color: "transparent"
                            Image {
                                anchors.fill: parent
                                source: "qrc:/qt/qml/Telsiz/assets/sona.png"
                                sourceSize.width: 104
                                sourceSize.height: 104
                                smooth: true; mipmap: true
                            }
                        }
                        ColumnLayout {
                            spacing: 0
                            Text { text: "Sona"; color: Theme.text; font.pixelSize: Theme.fontDisplay; font.weight: Font.Bold }
                            Text { text: qsTr("Sunucuna bağlan"); color: Theme.textDim; font.pixelSize: Theme.fontBody }
                        }
                    }

                    Item { Layout.preferredHeight: 4 }

                    TextInputField {
                        id: hostField
                        ltr: true
                        Layout.fillWidth: true
                        label: qsTr("Sunucu adresi")
                        placeholder: qsTr("örn. 192.168.1.20 veya alan.adi.com")
                        icon: "server"
                        onAccepted: passField.field.forceActiveFocus()
                    }
                    TextInputField {
                        id: passField
                        ltr: true
                        Layout.fillWidth: true
                        label: qsTr("Sunucu şifresi")
                        placeholder: qsTr("Şifre yoksa boş bırak")
                        icon: "lock"
                        password: true
                        onAccepted: root.doConnect()
                    }
                    // Advanced: not needed for a normal connection
                    Item {
                        Layout.fillWidth: true
                        implicitHeight: 24
                        Row {
                            spacing: 6
                            anchors.verticalCenter: parent.verticalCenter
                            Icon { name: "chevronRight"; size: 14; color: Theme.textMuted; rotation: root.advanced ? 90 : 0 }
                            Text { text: qsTr("Gelişmiş"); color: Theme.textDim; font.pixelSize: Theme.fontSmall }
                        }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.advanced = !root.advanced }
                        Text {
                            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Bağlantı dosyası aç")
                            color: Theme.textDim; font.pixelSize: Theme.fontSmall; font.underline: openFileMouse.containsMouse
                            MouseArea { id: openFileMouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: connectionDialog.open() }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: root.advanced
                        spacing: 16
                        TextInputField {
                            id: userField
                            Layout.fillWidth: true
                            label: qsTr("Kullanıcı adı (isteğe bağlı)")
                            placeholder: qsTr("Boş bırakırsan sunucu ilk girişte sorar")
                            icon: "user"
                            field.maximumLength: 32
                            onAccepted: root.doConnect()
                        }
                        TextInputField {
                            id: pinField
                            ltr: true
                            Layout.fillWidth: true
                            visible: !legacyBox.checked
                            label: qsTr("Parmak izi (kendinden imzalı sunucu)")
                            placeholder: qsTr("Yalnızca alan adı sertifikası olmayan sunucuda gerekir")
                            icon: "lock"
                            onAccepted: root.doConnect()
                        }
                        CheckRow {
                            id: legacyBox
                            text: qsTr("Eski sunucu (şifresiz)")
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 18
                        CheckRow {
                            id: rememberBox
                            text: qsTr("Şifreyi hatırla")
                            onCheckedChanged: if (!checked) autoBox.checked = false
                        }
                        CheckRow {
                            id: autoBox
                            text: qsTr("Açılışta otomatik bağlan")
                            onCheckedChanged: if (checked) rememberBox.checked = true
                        }
                    }
                    // AUD-AUTH-001: outside Windows the saved password is not ENCRYPTED with the OS keychain, only obfuscated
                    Text {
                        Layout.fillWidth: true
                        visible: rememberBox.checked && Qt.platform.os !== "windows"
                        text: qsTr("Bu bilgisayarda yalnızca gizlenerek saklanır (şifrelenmez): bilgisayarına erişen biri çözebilir. Paylaşılan bir bilgisayarda kullanma.")
                        color: Theme.textDim
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.WordWrap
                    }

                    // hata kutusu
                    Rectangle {
                        Layout.fillWidth: true
                        visible: app.lastError !== "" && !root.connecting
                        implicitHeight: errText.implicitHeight + 20
                        radius: 8
                        color: Theme.dangerSoft
                        border.width: 1
                        border.color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.35)
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 8
                            Icon { name: "alert"; size: 16; color: Theme.danger }
                            Text {
                                id: errText
                                text: app.lastError
                                color: Theme.isLight ? Theme.danger : Theme.dangerText
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }
                    }

                    // the server is now verified by a CA certificate but the saved fingerprint does not match: the user's explicit decision
                    PrimaryButton {
                        Layout.fillWidth: true
                        visible: app.trustProblem === "pin-stale" && !root.connecting
                        variant: "ghost"
                        text: qsTr("Kayıtlı parmak izini sil ve yeniden bağlan")
                        onClicked: window.confirm({ title: qsTr("Kayıtlı parmak izini sil?"), confirmText: qsTr("Sil ve bağlan"),
                                         text: qsTr("Yönetici sunucuya alan adı sertifikası kurduysa bu güvenlidir. Böyle bir değişiklik beklemiyorsanız bağlanmayın: araya giren biri olabilir.") },
                                       () => { pinField.text = ""; app.clearSavedPinAndReconnect() })
                    }

                    PrimaryButton {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 46
                        text: root.connecting ? (app.statusText || qsTr("Bağlanılıyor...")) : qsTr("Bağlan")
                        icon: "chevronRight"
                        busy: root.connecting
                        enabled: hostField.text.trim() !== ""
                        onClicked: root.doConnect()
                    }
                    PrimaryButton {
                        Layout.fillWidth: true
                        visible: root.connecting
                        variant: "ghost"
                        text: qsTr("Vazgeç")
                        onClicked: app.disconnectFromServer()
                    }

                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: app.noiseSuppressionAvailable
                              ? qsTr("TLS 1.3 ile sunucuya bağlanır · Ses: Opus + RNNoise · Görüntü: H.264 donanım hızlandırmalı")
                              : qsTr("TLS 1.3 ile sunucuya bağlanır · Ses: Opus · Görüntü: H.264 donanım hızlandırmalı")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    IconButton {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 16
        icon: "settings"
        tooltip: qsTr("Ses ve yayın ayarları")
        onClicked: window.openSettings(1)
    }

    component CheckRow: Item {
        id: cr
        property string text
        property bool checked: false
        implicitWidth: crRow.implicitWidth
        implicitHeight: 24
        Row {
            id: crRow
            spacing: 8
            anchors.verticalCenter: parent.verticalCenter
            Rectangle {
                width: 18
                height: 18
                radius: 5
                color: cr.checked ? Theme.accent : "transparent"
                border.width: cr.checked ? 0 : 1.5
                border.color: crMa.containsMouse ? Theme.textDim : Theme.textMuted
                Behavior on color { ColorAnimation { duration: Theme.animFast } }
                Icon { anchors.centerIn: parent; visible: cr.checked; name: "check"; size: 13; strokeWidth: 3; color: Theme.textOnColor }
            }
            Text { text: cr.text; color: Theme.textDim; font.pixelSize: Theme.fontBody; anchors.verticalCenter: parent.verticalCenter }
        }
        MouseArea {
            id: crMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: cr.checked = !cr.checked
        }
    }
}
