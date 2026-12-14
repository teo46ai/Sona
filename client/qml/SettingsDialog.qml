import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Popup {
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 60 : 960, 960)
    height: Math.min(parent ? parent.height - 60 : 680, 680)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property int page: 0
    property bool capturingKey: false
    property var inputNames: []
    property var outputNames: []
    readonly property var inputs: [qsTr("Sistem varsayılanı")].concat(inputNames)
    readonly property var outputs: [qsTr("Sistem varsayılanı")].concat(outputNames)
    property var encoders: []

    readonly property var pages: [{ t: qsTr("Profil"), i: "user", d: qsTr("Diğer kullanıcıların seni nasıl gördüğü") },
                                  { t: qsTr("Ses"), i: "mic", d: qsTr("Mikrofon, hoparlör ve ses işleme") },
                                  { t: qsTr("Bildirimler"), i: "bell", d: qsTr("Bildirim sesleri ve masaüstü bildirimleri") },
                                  { t: qsTr("Yayın"), i: "screenShare", d: qsTr("Ekran paylaşımı varsayılanları") },
                                  { t: qsTr("Genel"), i: "settings", d: qsTr("Tema, pencere, bildirimler ve dosyalar") },
                                  { t: qsTr("Sunucular"), i: "server", d: qsTr("Bağlı sunucunun adı ve simgesi, kayıtlı bağlantılar") },
                                  { t: qsTr("Güncellemeler"), i: "refresh", d: qsTr("Sürüm denetimi ve güvenli güncelleme") },
                                  { t: qsTr("Hakkında"), i: "info", d: "" }]

    // Reset scope per page (device selection and push-to-talk key kept); empty: no reset
    readonly property var resetScopes: [null,
        { p: ["audio/"], x: ["audio/inputDevice", "audio/outputDevice", "audio/pttKey", "audio/pttKeyName"] },
        { p: ["sound/", "ui/notifications", "ui/dnd"], x: [] },
        { p: ["stream/"], x: [] },
        null, null, { p: ["update/"], x: [] }, null]
    // Settings search (A10): keywords per page; non-matching pages are dimmed in the menu
    readonly property var keywords: [
        qsTr("profil avatar afiş resim ad banner"),
        qsTr("ses mikrofon hoparlör kulaklık cihaz giriş çıkış seviye gürültü rnnoise eko yankı bas-konuş ptt tuş eşik bit hızı fec müzik test"),
        qsTr("bildirim ses mesaj etiket bahsetme masaüstü rahatsız etme dnd katılma yayın sesi"),
        qsTr("yayın ekran paylaşım çözünürlük fps kare bit hızı kodlayıcı nvenc amf imleç sistem sesi"),
        qsTr("genel dil language tema renk vurgu karanlık açık tepsi başlangıç otomatik kısayol grafik klasör dosya indirme"),
        qsTr("sunucu ad simge kayıtlı bağlantı şifre"),
        qsTr("güncelleme update sürüm denetle indir beta kararlı kanal"),
        qsTr("hakkında sürüm lisans")]
    property string filter: ""
    function matches(i) {
        const q = typography.fold(filter.trim())
        return q === "" || typography.fold(pages[i].t + " " + keywords[i]).indexOf(q) >= 0
    }

    function openPage(p) {
        page = p
        open()
    }

    // The audio device list is read on opening and with "Refresh devices" (so a later plugged device appears)
    function refreshDevices() {
        inputNames = app.inputDevices()
        outputNames = app.outputDevices()
    }
    onOpened: {
        app.setLevelMeterActive(true)   // level meter: process the microphone outside a channel too
        refreshDevices()
        encoders = app.availableEncoders()
    }
    onClosed: {
        app.setLevelMeterActive(false)
        app.micTest = false
        capturingKey = false
    }

    // the saved name is in the language of the time it was assigned: language dependent ones are rewritten by code
    function pttKeyLabel(code, stored) {
        if (code === Qt.Key_Space) return qsTr("Boşluk")
        if (code === -3) return qsTr("Fare orta tuş")
        if (code === -4) return qsTr("Fare geri tuşu")
        if (code === -5) return qsTr("Fare ileri tuşu")
        return stored
    }

    function encoderLabel(k) {
        const names = { "auto": qsTr("Otomatik (önerilen)"), "nvenc": "NVIDIA NVENC", "amf": "AMD AMF",
                        "qsv": "Intel Quick Sync", "mf": "Windows Media Foundation", "videotoolbox": "Apple VideoToolbox",
                        "x264": qsTr("x264 (işlemci)"), "openh264": qsTr("OpenH264 (işlemci)") }
        return names[k] || k
    }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: 16; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 160 }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 200; easing.type: Easing.OutCubic }
        }
    }

    contentItem: RowLayout {
        spacing: 0

        // ------------------------------------------------- left menu
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 220
            color: Theme.bg1
            radius: 16
            Rectangle { anchors.right: parent.right; width: 16; height: parent.height; color: Theme.bg1 }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 14
                anchors.topMargin: 22
                spacing: 3
                Text {
                    text: qsTr("AYARLAR")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.Bold
                    font.letterSpacing: 0.8
                    Layout.leftMargin: 10
                    Layout.bottomMargin: 8
                }
                TextField {
                    id: setSearch
                    Layout.fillWidth: true
                    Layout.bottomMargin: 6
                    placeholderText: qsTr("Ayarlarda ara")
                    placeholderTextColor: Theme.textMuted
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    selectByMouse: true
                    background: Rectangle { radius: Theme.radius; color: Theme.bg0; border.width: 1; border.color: setSearch.activeFocus ? Theme.focusRing : Theme.border }
                    onTextChanged: {
                        dlg.filter = text
                        if (!dlg.matches(dlg.page))
                            for (let i = 0; i < dlg.pages.length; ++i) if (dlg.matches(i)) { dlg.page = i; break }
                    }
                }
                Repeater {
                    model: dlg.pages
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        opacity: dlg.matches(index) ? 1 : 0.35
                        implicitHeight: 38
                        radius: 8
                        color: dlg.page === index ? Theme.bg4 : navMa.containsMouse ? Theme.bg3 : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            spacing: 10
                            Icon { name: modelData.i; size: 17; color: dlg.page === index ? Theme.text : Theme.textDim }
                            Text {
                                text: modelData.t
                                color: dlg.page === index ? Theme.text : Theme.textDim
                                font.pixelSize: Theme.fontBodyLg
                                font.weight: Font.Medium
                                Layout.fillWidth: true
                            }
                        }
                        MouseArea { id: navMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: dlg.page = index }
                    }
                }
                Item { Layout.fillHeight: true }
                Text {
                    text: "Sona " + app.appVersion
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    Layout.leftMargin: 10
                }
            }
        }

        // ---------------------------------------------------- content
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // fixed header: page name + close (content scrolls under it)
            Item {
                id: pageHeader
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 78
                z: 10
                ColumnLayout {
                    anchors.left: parent.left
                    anchors.leftMargin: 32
                    anchors.right: resetBtn.visible ? resetBtn.left : closeBtn.left
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: 4
                    spacing: 3
                    Text {
                        text: dlg.pages[dlg.page].t
                        color: Theme.text
                        font.pixelSize: Theme.fontHeading
                        font.weight: Font.Bold
                    }
                    Text {
                        visible: text !== ""
                        text: dlg.pages[dlg.page].d
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                }
                PrimaryButton {
                    id: resetBtn
                    visible: dlg.resetScopes[dlg.page] !== null
                    anchors.right: closeBtn.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: closeBtn.verticalCenter
                    implicitHeight: 32
                    variant: "ghost"
                    text: qsTr("Varsayılana döndür")
                    onClicked: {
                        const sc = dlg.resetScopes[dlg.page]
                        const title = dlg.pages[dlg.page].t
                        window.confirm({ title: qsTr("%1 ayarlarını sıfırla").arg(title), confirmText: qsTr("Sıfırla"),
                                         text: qsTr("Bu sayfadaki ayarlar varsayılan değerlerine döner.") },
                                       () => appSettings.resetToDefaults(sc.p, sc.x))
                    }
                }
                IconButton {
                    id: closeBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 18
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: 2
                    icon: "x"
                    tooltip: qsTr("Kapat (Esc)")
                    onClicked: dlg.close()
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 32
                    anchors.rightMargin: 32
                    height: 1
                    color: Theme.border
                }
            }

            StackLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: pageHeader.bottom
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 8
                currentIndex: dlg.page

                // ===================================================== PROFILE
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 18

                        // preview card
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 190
                            Banner {
                                anchors.fill: parent
                                name: app.myName
                                desc: app.myBanner
                                radius: 14
                            }
                            Avatar {
                                id: prevAvatar
                                anchors.left: parent.left
                                anchors.leftMargin: 24
                                anchors.verticalCenter: parent.verticalCenter
                                name: app.myName
                                desc: app.myAvatar
                                size: 96
                            }
                            ColumnLayout {
                                anchors.left: prevAvatar.right
                                anchors.leftMargin: 18
                                anchors.right: parent.right
                                anchors.rightMargin: 18
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2
                                Text { text: app.myName; color: Theme.textOnColor; font.pixelSize: Theme.fontDisplay; font.weight: Font.Bold; elide: Text.ElideRight; Layout.fillWidth: true }
                                Text { text: app.connectionState === 2 ? app.serverName : qsTr("Bağlı değil"); color: Qt.rgba(1, 1, 1, 0.75); font.pixelSize: Theme.fontBody }
                            }
                        }
                        Text {
                            visible: app.connectionState !== 2
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.warning
                            font.pixelSize: Theme.fontCaption
                            text: qsTr("Profil sunucuda saklanır; değiştirmek için önce bir sunucuya bağlan.")
                        }

                        Header { text: qsTr("Avatar"); small: true }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 10
                            // last 5 pictures used (next to the defaults)
                            Repeater {
                                id: recentAvatars
                                model: (app.recentImagesRevision, app.myAvatar, app.recentProfileImages(0))
                                delegate: RecentTile {
                                    required property var modelData
                                    width: 52; height: 52
                                    round: true
                                    url: modelData.url
                                    selected: modelData.current
                                    onPicked: app.useRecentProfileImage(0, modelData.rev)
                                    onForget: app.forgetRecentProfileImage(0, modelData.rev)
                                }
                            }
                            Rectangle {
                                visible: recentAvatars.count > 0
                                width: 1; height: 40; y: 6
                                color: Theme.border
                            }
                            Repeater {
                                model: Theme.avatarEmojis.length
                                delegate: Rectangle {
                                    readonly property bool sel: app.myAvatar === "preset:" + index
                                    width: 52; height: 52; radius: 26
                                    color: "transparent"
                                    border.width: sel ? 3 : 0
                                    border.color: Theme.accent
                                    opacity: app.connectionState === 2 ? 1 : 0.5
                                    Avatar {
                                        anchors.centerIn: parent
                                        name: app.myName
                                        desc: "preset:" + index
                                        size: 44
                                        showRing: false
                                    }
                                    MouseArea { anchors.fill: parent; enabled: app.connectionState === 2; cursorShape: Qt.PointingHandCursor; onClicked: app.setProfilePreset(0, index) }
                                }
                            }
                        }
                        RowLayout {
                            spacing: 10
                            PrimaryButton { text: qsTr("Resim yükle"); icon: "image"; enabled: app.connectionState === 2; onClicked: { imgDialog.kind = 0; imgDialog.open() } }
                            PrimaryButton { variant: "ghost"; text: qsTr("Varsayılana dön"); enabled: app.connectionState === 2 && app.myAvatar !== ""; onClicked: app.clearProfile(0) }
                            Text { text: qsTr("PNG/JPG — kare olarak kırpılır. Son 5 resmin solda saklanır."); color: Theme.textMuted; font.pixelSize: Theme.fontCaption }
                        }

                        Divider {}
                        Header { text: qsTr("Arka plan"); small: true }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 10
                            Repeater {
                                id: recentBanners
                                model: (app.recentImagesRevision, app.myBanner, app.recentProfileImages(1))
                                delegate: RecentTile {
                                    required property var modelData
                                    width: 118; height: 58
                                    round: false
                                    url: modelData.url
                                    selected: modelData.current
                                    onPicked: app.useRecentProfileImage(1, modelData.rev)
                                    onForget: app.forgetRecentProfileImage(1, modelData.rev)
                                }
                            }
                            Rectangle {
                                visible: recentBanners.count > 0
                                width: 1; height: 50; y: 4
                                color: Theme.border
                            }
                            Repeater {
                                model: Theme.bannerPresets.length
                                delegate: Rectangle {
                                    readonly property bool sel: app.myBanner === "preset:" + index
                                    width: 118; height: 58; radius: 12
                                    color: "transparent"
                                    border.width: sel ? 3 : 1
                                    border.color: sel ? Theme.accent : Theme.border
                                    opacity: app.connectionState === 2 ? 1 : 0.5
                                    Banner {
                                        anchors.fill: parent
                                        anchors.margins: 3
                                        name: app.myName
                                        desc: "preset:" + index
                                        radius: 9
                                        dim: false
                                    }
                                    MouseArea { anchors.fill: parent; enabled: app.connectionState === 2; cursorShape: Qt.PointingHandCursor; onClicked: app.setProfilePreset(1, index) }
                                }
                            }
                        }
                        RowLayout {
                            spacing: 10
                            PrimaryButton { text: qsTr("Resim yükle"); icon: "image"; enabled: app.connectionState === 2; onClicked: { imgDialog.kind = 1; imgDialog.open() } }
                            PrimaryButton { variant: "ghost"; text: qsTr("Varsayılana dön"); enabled: app.connectionState === 2 && app.myBanner !== ""; onClicked: app.clearProfile(1) }
                            Text { text: qsTr("Geniş resimler en iyi sonucu verir (ör. 1200×400). Son 5 resmin solda saklanır."); color: Theme.textMuted; font.pixelSize: Theme.fontCaption }
                        }
                        Item { height: 10 }
                    }
                }

                // ======================================================= SES
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 18


                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            ComboRow {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                title: qsTr("Giriş cihazı (mikrofon)")
                                model: dlg.inputs
                                currentIndex: {
                                    const cur = appSettings.get(appSettings.revision, "audio/inputDevice")
                                    const i = dlg.inputs.indexOf(cur)
                                    return i > 0 ? i : 0
                                }
                                onActivated: (i) => appSettings.setValue("audio/inputDevice", i === 0 ? "" : dlg.inputs[i])
                            }
                            ComboRow {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                title: qsTr("Çıkış cihazı (hoparlör)")
                                model: dlg.outputs
                                currentIndex: {
                                    const cur = appSettings.get(appSettings.revision, "audio/outputDevice")
                                    const i = dlg.outputs.indexOf(cur)
                                    return i > 0 ? i : 0
                                }
                                onActivated: (i) => appSettings.setValue("audio/outputDevice", i === 0 ? "" : dlg.outputs[i])
                            }
                            IconButton {
                                Layout.alignment: Qt.AlignBottom
                                icon: "refresh"
                                iconSize: 18
                                tooltip: qsTr("Cihazları yenile")
                                onClicked: dlg.refreshDevices()
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 24
                            SliderRow {
                                Layout.fillWidth: true
                                title: qsTr("Giriş seviyesi")
                                suffix: "%"
                                from: 0; to: 200; stepSize: 5
                                value: appSettings.get(appSettings.revision, "audio/inputGain")
                                onMoved: (v) => appSettings.setValue("audio/inputGain", Math.round(v))
                            }
                            SliderRow {
                                Layout.fillWidth: true
                                title: qsTr("Çıkış seviyesi")
                                suffix: "%"
                                from: 0; to: 200; stepSize: 5
                                value: appSettings.get(appSettings.revision, "audio/outputVolume")
                                onMoved: (v) => appSettings.setValue("audio/outputVolume", Math.round(v))
                            }
                        }

                        // microphone test + level meter
                        Card {
                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 16
                                spacing: 12
                                RowLayout {
                                    Layout.fillWidth: true
                                    ColumnLayout {
                                        spacing: 2
                                        Layout.fillWidth: true
                                        Text { text: qsTr("Mikrofon testi"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                        Text {
                                            text: app.noiseSuppressionAvailable
                                                  ? qsTr("Kendi sesini işlenmiş (gürültüsü temizlenmiş) haliyle duy. Turuncu bölge konuşma eşiğinin altını gösterir.")
                                                  : qsTr("Kendi sesini işlenmiş haliyle duy. Turuncu bölge konuşma eşiğinin altını gösterir.")
                                            color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap; Layout.fillWidth: true
                                        }
                                    }
                                    PrimaryButton {
                                        text: app.micTest ? qsTr("Testi durdur") : qsTr("Test et")
                                        variant: app.micTest ? "danger" : "primary"
                                        icon: "mic"
                                        onClicked: app.micTest = !app.micTest
                                    }
                                }
                                LevelMeter {
                                    Layout.fillWidth: true
                                    level: app.inputLevel
                                    thresholdDb: voiceMode.value === 0 ? appSettings.get(appSettings.revision, "audio/vadThreshold") : -100
                                    onThresholdDragged: (db) => appSettings.setValue("audio/vadThreshold", Math.round(db))
                                }
                            }
                        }

                        // input mode
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text { text: qsTr("GİRİŞ MODU"); color: Theme.textDim; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 }
                            Segmented {
                                id: voiceMode
                                options: [{ t: qsTr("Ses etkinliği"), v: 0 }, { t: qsTr("Bas-konuş"), v: 1 }, { t: qsTr("Sürekli açık"), v: 2 }]
                                value: appSettings.get(appSettings.revision, "audio/voiceMode")
                                onPicked: (v) => { value = v; appSettings.setValue("audio/voiceMode", v) }
                            }
                        }

                        SliderRow {
                            visible: voiceMode.value === 0
                            Layout.fillWidth: true
                            title: qsTr("Ses etkinliği eşiği")
                            suffix: " dB"
                            from: -80; to: -10; stepSize: 1
                            value: appSettings.get(appSettings.revision, "audio/vadThreshold")
                            onMoved: (v) => appSettings.setValue("audio/vadThreshold", Math.round(v))
                        }

                        Card {
                            visible: voiceMode.value === 1
                            implicitHeight: pttCol.implicitHeight + 32
                            ColumnLayout {
                                id: pttCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 16
                                spacing: 12
                                RowLayout {
                                    Layout.fillWidth: true
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2
                                        Text { text: qsTr("Bas-konuş tuşu"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                        Text {
                                            text: app.globalPttSupported ? qsTr("Uygulama arka plandayken (oyunda) de çalışır.")
                                                                         : qsTr("Bu platformda yalnızca Sona penceresi odaktayken çalışır.")
                                            color: Theme.textMuted; font.pixelSize: Theme.fontCaption
                                        }
                                    }
                                    Rectangle {
                                        id: keyBox
                                        implicitWidth: Math.max(160, keyTxt.implicitWidth + 30)
                                        implicitHeight: 40
                                        radius: 8
                                        color: dlg.capturingKey ? Theme.accentSoft : Theme.bg0
                                        border.width: 1
                                        border.color: dlg.capturingKey ? Theme.accent : Theme.border
                                        focus: dlg.capturingKey
                                        Text {
                                            id: keyTxt
                                            anchors.centerIn: parent
                                            text: dlg.capturingKey ? qsTr("Bir tuşa bas...")
                                                 : (dlg.pttKeyLabel(Number(appSettings.get(appSettings.revision, "audio/pttKey")),
                                                                   appSettings.get(appSettings.revision, "audio/pttKeyName")) || qsTr("Tuş atanmadı"))
                                            color: dlg.capturingKey ? Theme.accentText : Theme.text
                                            font.pixelSize: Theme.fontBody
                                            font.weight: Font.DemiBold
                                        }
                                        Keys.onPressed: (e) => {
                                            if (!dlg.capturingKey) return
                                            if (e.key === Qt.Key_Escape) { dlg.capturingKey = false; e.accepted = true; return }
                                            let name = e.text && e.text.trim() !== "" ? e.text.toUpperCase() : ""
                                            const special = {}
                                            special[Qt.Key_Space] = qsTr("Boşluk"); special[Qt.Key_Shift] = "Shift"
                                            special[Qt.Key_Control] = "Ctrl"; special[Qt.Key_Alt] = "Alt"
                                            special[Qt.Key_CapsLock] = "Caps Lock"; special[Qt.Key_Tab] = "Tab"
                                            special[Qt.Key_QuoteLeft] = "`"
                                            if (special[e.key]) name = special[e.key]
                                            if (e.key >= Qt.Key_F1 && e.key <= Qt.Key_F24) name = "F" + (e.key - Qt.Key_F1 + 1)
                                            if (name === "") name = app.keyName(e.key) || (qsTr("Tuş ") + e.key)
                                            app.setPttKey(e.key, name)
                                            dlg.capturingKey = false
                                            e.accepted = true
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.BackButton | Qt.ForwardButton
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: (m) => {
                                                if (dlg.capturingKey && m.button !== Qt.LeftButton) {
                                                    const map = {}
                                                    map[Qt.MiddleButton] = [-3, qsTr("Fare orta tuş")]
                                                    map[Qt.BackButton] = [-4, qsTr("Fare geri tuşu")]
                                                    map[Qt.ForwardButton] = [-5, qsTr("Fare ileri tuşu")]
                                                    app.setPttKey(map[m.button][0], map[m.button][1])
                                                    dlg.capturingKey = false
                                                    return
                                                }
                                                dlg.capturingKey = true
                                                keyBox.forceActiveFocus()
                                            }
                                        }
                                    }
                                    IconButton {
                                        visible: !dlg.capturingKey && Number(appSettings.get(appSettings.revision, "audio/pttKey")) !== 0
                                        icon: "x"
                                        iconSize: 16
                                        tooltip: qsTr("Tuşu kaldır")
                                        onClicked: app.setPttKey(0, "")
                                    }
                                }
                                SliderRow {
                                    Layout.fillWidth: true
                                    title: qsTr("Bırakma gecikmesi")
                                    suffix: " ms"
                                    from: 0; to: 1000; stepSize: 20
                                    value: appSettings.get(appSettings.revision, "audio/pttReleaseMs")
                                    onMoved: (v) => appSettings.setValue("audio/pttReleaseMs", Math.round(v))
                                }
                            }
                        }

                        Divider {}
                        Header { text: qsTr("Ses işleme"); small: true }

                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: app.noiseSuppressionAvailable
                            visible: app.noiseSuppressionAvailable   // RNNoise'suz derlemede sunulmaz
                            title: qsTr("Gürültü engelleme (RNNoise yapay zeka)")
                            description: qsTr("Klavye, fan, köpek havlaması gibi arka plan seslerini gerçek zamanlı bastırır.")
                            checked: appSettings.get(appSettings.revision, "audio/noiseSuppression")
                            onToggled: (v) => appSettings.setValue("audio/noiseSuppression", v)
                        }
                        SliderRow {
                            Layout.fillWidth: true
                            visible: app.noiseSuppressionAvailable && appSettings.get(appSettings.revision, "audio/noiseSuppression") === true
                            title: qsTr("Bastırma gücü")
                            suffix: "%"
                            from: 30; to: 100; stepSize: 5
                            value: appSettings.get(appSettings.revision, "audio/noiseStrength")
                            onMoved: (v) => appSettings.setValue("audio/noiseStrength", Math.round(v))
                        }

                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: app.echoCancelAvailable
                            title: qsTr("Yankı engelleme")
                            description: app.echoCancelAvailable
                                         ? qsTr("Hoparlörden çıkan diğer kullanıcıların sesini mikrofondan temizler. Kulaklık kullanıyorsan kapatabilirsin.")
                                         : qsTr("Bu derlemede SpeexDSP yok")
                            checked: appSettings.get(appSettings.revision, "audio/echoCancel")
                            onToggled: (v) => appSettings.setValue("audio/echoCancel", v)
                        }

                        Divider {}
                        Header { text: qsTr("Gelişmiş filtreler"); small: true }
                        Text {
                            visible: app.noiseSuppressionAvailable
                            Layout.fillWidth: true
                            text: qsTr("RNNoise sürekli gürültüleri temizler; bu filtreler konuşurken araya giren ani ve uzak sesler içindir. "
                                       + "Etkisini Mikrofon testi ile hemen duyabilirsin.")
                            color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap
                        }

                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Masa titreşimi ve uğultu filtresi")
                            description: qsTr("80 Hz altını keser: masaya vurma, mikrofon standı titreşimi, klima/fan uğultusu, nefes gümbürtüsü. Sesinin kendisine dokunmaz.")
                            checked: appSettings.get(appSettings.revision, "audio/highPass")
                            onToggled: (v) => appSettings.setValue("audio/highPass", v)
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 16
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text { text: qsTr("Klavye ve tık sesi bastırma"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                    Text {
                                        Layout.fillWidth: true
                                        text: qsTr("Konuşurken bile tuş vuruşlarını, fare tıklarını ve masaya çarpma seslerini algılayıp yalnızca o anı bastırır; sesinin frekansları korunur.")
                                        color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap
                                    }
                                }
                                Segmented {
                                    options: [{ t: qsTr("Kapalı"), v: 0 }, { t: qsTr("Orta"), v: 1 }, { t: qsTr("Güçlü"), v: 2 }]
                                    value: appSettings.get(appSettings.revision, "audio/transientSuppression")
                                    onPicked: (v) => appSettings.setValue("audio/transientSuppression", v)
                                }
                            }
                        }

                        ToggleSwitch {
                            id: gateToggle
                            Layout.fillWidth: true
                            title: qsTr("Uzak ses filtresi")
                            description: qsTr("Belirlediğin şiddetin altındaki sesleri kısar: odadaki uzak konuşmalar, televizyon, dışarıdan gelen sesler. Mikrofona yakın konuşan sen geçersin.")
                            checked: appSettings.get(appSettings.revision, "audio/distanceGate")
                            onToggled: (v) => appSettings.setValue("audio/distanceGate", v)
                        }
                        Card {
                            visible: gateToggle.checked
                            implicitHeight: gateCol.implicitHeight + 32
                            ColumnLayout {
                                id: gateCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 16
                                spacing: 10
                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("Normal sesle konuşurken çubuğun beyaz çizginin sağına geçtiğinden, uzaktaki seslerin ise solunda kaldığından emin ol.")
                                    color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap
                                }
                                LevelMeter {
                                    Layout.fillWidth: true
                                    level: app.inputLevel
                                    thresholdDb: appSettings.get(appSettings.revision, "audio/distanceGateDb")
                                    onThresholdDragged: (db) => appSettings.setValue("audio/distanceGateDb", Math.round(db))
                                }
                                SliderRow {
                                    Layout.fillWidth: true
                                    title: qsTr("Filtre eşiği")
                                    suffix: " dB"
                                    from: -75; to: -15; stepSize: 1
                                    value: appSettings.get(appSettings.revision, "audio/distanceGateDb")
                                    onMoved: (v) => appSettings.setValue("audio/distanceGateDb", Math.round(v))
                                }
                            }
                        }
                        Divider {}
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Düşük gecikme modu")
                            description: qsTr("10 ms ses paketleri ve daha küçük tampon kullanır (≈15-20 ms daha az gecikme, biraz daha fazla bant genişliği).")
                            checked: appSettings.get(appSettings.revision, "audio/lowLatency")
                            onToggled: (v) => appSettings.setValue("audio/lowLatency", v)
                        }

                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Ses aktarım kalitesi (Opus)")
                            readonly property var rates: [24, 32, 48, 64, 96, 128]
                            model: [qsTr("24 kbps — Çok düşük bant"), qsTr("32 kbps — Düşük"), qsTr("48 kbps — Standart"),
                                    qsTr("64 kbps — Yüksek (önerilen)"), qsTr("96 kbps — Çok yüksek"), qsTr("128 kbps — Stüdyo")]
                            currentIndex: Math.max(0, rates.indexOf(appSettings.get(appSettings.revision, "audio/bitrate")))
                            onActivated: (i) => appSettings.setValue("audio/bitrate", rates[i])
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Paket kaybı koruması (Opus FEC)")
                            description: qsTr("Zayıf ağlarda kopan ses parçalarını bir sonraki paketten geri kurar.")
                            checked: appSettings.get(appSettings.revision, "audio/fec")
                            onToggled: (v) => appSettings.setValue("audio/fec", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Müzik modu")
                            description: qsTr("Konuşma yerine müzik/enstrüman için ayarlanmış kodlama (gürültü engellemeyi kapatman önerilir).")
                            checked: appSettings.get(appSettings.revision, "audio/musicMode")
                            onToggled: (v) => appSettings.setValue("audio/musicMode", v)
                        }
                        Item { height: 10 }
                    }
                }

                // ================================================== NOTIFICATIONS
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 18

                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Rahatsız etme")
                            description: qsTr("Masaüstü bildirimlerini ve mesaj/bahsedilme seslerini susturur. Ses odasındaki katılma, ayrılma gibi sesler ve konuşmalar etkilenmez. Sistem tepsisi menüsünden de açılıp kapatılabilir.")
                            checked: appSettings.get(appSettings.revision, "ui/dnd")
                            onToggled: (v) => appSettings.setValue("ui/dnd", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Masaüstü bildirimleri")
                            description: qsTr("Pencere arka plandayken özel mesaj ve bahsedilme bildirimleri göster.")
                            checked: appSettings.get(appSettings.revision, "ui/notifications")
                            onToggled: (v) => appSettings.setValue("ui/notifications", v)
                        }
                        Divider {}
                        RowLayout {
                            Layout.fillWidth: true
                            Header { text: qsTr("Bildirim sesleri"); small: true; Layout.fillWidth: true }
                            PrimaryButton {
                                variant: "ghost"
                                icon: "refresh"
                                text: qsTr("Tümünü varsayılana döndür")
                                onClicked: app.resetSounds()
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            text: qsTr("Her olay için ayrı ses seçebilirsin. Sesin adına tıklayınca kitaplık açılır; oklarla gezerken her ses çalar.")
                        }
                        SoundSlotRow { slot: "message"; title: qsTr("Mesaj"); description: qsTr("Yeni mesaj, özel mesaj ve bahsedilme"); iconName: "message" }
                        SoundSlotRow { slot: "stream"; title: qsTr("Ekran paylaşımı"); description: qsTr("Odandaki biri yayın başlatınca"); iconName: "screenShare" }
                        SoundSlotRow { slot: "join"; title: qsTr("Odaya katılma"); description: qsTr("Bulunduğun ses odasına biri girince"); iconName: "users" }

                        Divider {}
                        Header { text: qsTr("Diğer sesler"); small: true }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            text: qsTr("Ayrılma, susturma ve bağlantı sesleri bu temayla çalınır. Bir temaya tıklayınca seçilir ve örneği çalınır.")
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 10
                            rowSpacing: 10
                            Repeater {
                                model: [
                                    { n: qsTr("Yumuşak"), d: qsTr("Sıcak, yankılı çan — varsayılan"), i: "bell" },
                                    { n: qsTr("Modern"), d: qsTr("Kısa, tok marimba tınısı"), i: "music" },
                                    { n: qsTr("Kristal"), d: qsTr("Parlak cam çanı, uzun kuyruk"), i: "sparkle" },
                                    { n: qsTr("Damla"), d: qsTr("Hafif su damlası, çok kısa"), i: "droplet" },
                                    { n: qsTr("Klasik"), d: qsTr("Sade elektronik bip"), i: "volume" }
                                ]
                                delegate: Rectangle {
                                    readonly property bool sel: appSettings.get(appSettings.revision, "sound/theme") === index
                                    Layout.fillWidth: true
                                    implicitHeight: 62
                                    radius: 12
                                    color: sel ? Theme.accentSoft : themeMa.containsMouse ? Theme.bg4 : Theme.bg3
                                    border.width: sel ? 2 : 1
                                    border.color: sel ? Theme.accent : Theme.border
                                    Behavior on color { ColorAnimation { duration: Theme.animFast } }
                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 14
                                        anchors.rightMargin: 10
                                        spacing: 12
                                        Rectangle {
                                            Layout.preferredWidth: 34
                                            Layout.preferredHeight: 34
                                            radius: 17
                                            color: parent.parent.sel ? Theme.accent : Theme.bg1
                                            Icon { anchors.centerIn: parent; name: modelData.i; size: 16; color: Theme.textOnColor }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 1
                                            Text { text: modelData.n; color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                            Text { Layout.fillWidth: true; text: modelData.d; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; elide: Text.ElideRight }
                                        }
                                        IconButton {
                                            icon: "play"
                                            iconSize: 14
                                            tooltip: qsTr("Dinle")
                                            onClicked: app.previewSound(index, 4)
                                        }
                                    }
                                    MouseArea {
                                        id: themeMa
                                        anchors.fill: parent
                                        anchors.rightMargin: 44
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: { appSettings.setValue("sound/theme", index); app.previewSound(index, 4) }
                                    }
                                }
                            }
                        }
                        SliderRow {
                            Layout.fillWidth: true
                            title: qsTr("Bildirim sesi seviyesi")
                            suffix: "%"
                            from: 0; to: 100; stepSize: 5
                            value: appSettings.get(appSettings.revision, "sound/volume")
                            onMoved: (v) => appSettings.setValue("sound/volume", Math.round(v))
                        }
                        RowLayout {
                            spacing: 8
                            Text { text: qsTr("Örnekler:"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption }
                            Repeater {
                                model: [{ t: qsTr("Ayrılma"), e: 1 }, { t: qsTr("Susturma"), e: 2 }, { t: qsTr("Mikrofon açma"), e: 3 },
                                        { t: qsTr("Bağlanma"), e: 4 }, { t: qsTr("Bağlantı kesilme"), e: 5 }]
                                delegate: Rectangle {
                                    implicitWidth: exTxt.implicitWidth + 20
                                    implicitHeight: 28
                                    radius: 14
                                    color: exMa.pressed ? Theme.accent : exMa.containsMouse ? Theme.bg4 : Theme.bg3
                                    border.width: 1
                                    border.color: Theme.border
                                    Text { id: exTxt; anchors.centerIn: parent; text: modelData.t; color: Theme.text; font.pixelSize: Theme.fontCaption }
                                    MouseArea {
                                        id: exMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: app.previewSound(appSettings.get(appSettings.revision, "sound/theme"), modelData.e)
                                    }
                                }
                            }
                        }
                        Divider {}
                        Header { text: qsTr("Ne zaman çalsın"); small: true }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Yeni mesaj")
                            description: qsTr("Başka bir odadayken ya da pencere arka plandayken gelen mesajlar")
                            checked: appSettings.get(appSettings.revision, "sound/messages")
                            onToggled: (v) => appSettings.setValue("sound/messages", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Özel mesaj ve bahsedilme")
                            description: qsTr("Sana özel mesaj geldiğinde ya da @adın geçtiğinde")
                            checked: appSettings.get(appSettings.revision, "sound/mentions")
                            onToggled: (v) => appSettings.setValue("sound/mentions", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Ses odası olayları")
                            description: qsTr("Katılma, ayrılma, susturma, bağlantı ve yayın başlangıcı")
                            checked: appSettings.get(appSettings.revision, "audio/cues")
                            onToggled: (v) => appSettings.setValue("audio/cues", v)
                        }
                        Item { height: 10 }
                    }
                }

                // ===================================================== YAYIN
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 18
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            text: qsTr("Ekran GPU üzerinde yakalanır ve donanım kodlayıcıyla (NVENC / AMF / Quick Sync) H.264'e çevrilir. "
                                     + "Kodlayıcı geride kalırsa eski kareler atılır; gecikme asla birikmez.")
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Video kodlayıcı")
                            model: dlg.encoders.map(k => dlg.encoderLabel(k))
                            currentIndex: Math.max(0, dlg.encoders.indexOf(appSettings.get(appSettings.revision, "stream/encoder")))
                            onActivated: (i) => appSettings.setValue("stream/encoder", dlg.encoders[i])
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            ComboRow {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                title: qsTr("Varsayılan çözünürlük")
                                readonly property var vals: [720, 1080, 1440, 0]
                                model: ["720p", "1080p", "1440p", qsTr("Kaynak çözünürlüğü")]
                                currentIndex: Math.max(0, vals.indexOf(appSettings.get(appSettings.revision, "stream/resolution")))
                                onActivated: (i) => appSettings.setValue("stream/resolution", vals[i])
                            }
                            ComboRow {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                title: qsTr("Varsayılan kare hızı")
                                readonly property var vals: [30, 60]
                                model: ["30 FPS", "60 FPS"]
                                currentIndex: Math.max(0, vals.indexOf(appSettings.get(appSettings.revision, "stream/fps")))
                                onActivated: (i) => appSettings.setValue("stream/fps", vals[i])
                            }
                        }
                        SliderRow {
                            Layout.fillWidth: true
                            title: qsTr("Varsayılan bit hızı")
                            valueText: Theme.formatBitrate(Math.round(value))
                            from: 1500; to: 20000; stepSize: 500
                            value: appSettings.get(appSettings.revision, "stream/bitrate")
                            onMoved: (v) => appSettings.setValue("stream/bitrate", Math.round(v))
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Yayın kalite politikası")
                            model: [qsTr("Kalite öncelikli (önerilen)"), qsTr("Sabit kalite"), qsTr("Dengeli (bant genişliği tasarrufu)")]
                            currentIndex: Math.max(0, Math.min(2, appSettings.get(appSettings.revision, "stream/qualityMode")))
                            onActivated: (i) => appSettings.setValue("stream/qualityMode", i)
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            text: qsTr("Kalite öncelikli: seçtiğiniz hedef, yalnızca bağlantı süreklilik gösteren biçimde yetersizse düşürülür ve düzelince hızla geri yükselir. "
                                     + "Sabit kalite: hedef hiç düşürülmez, bağlantı yetersizse görüntü takılabilir ve nedeni bildirilir. "
                                     + "Dengeli: eski uyarlama, daha az bant genişliği kullanır.")
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Fare imlecini göster")
                            checked: appSettings.get(appSettings.revision, "stream/cursor")
                            onToggled: (v) => appSettings.setValue("stream/cursor", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: app.loopbackSupported
                            title: qsTr("Sistem sesini varsayılan olarak paylaş")
                            description: app.loopbackSupported ? "" : qsTr("Yalnızca Windows")
                            checked: appSettings.get(appSettings.revision, "stream/audio")
                            onToggled: (v) => appSettings.setValue("stream/audio", v)
                        }
                    }
                }

                // =================================================== GENEL
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 18
                        // language names are written in their own language; "Dil / Language" so it can be found in any language
                        LanguagePicker {
                            objectName: "languageRow"
                            Layout.fillWidth: true
                            title: "Dil / Language"
                            current: appSettings.get(appSettings.revision, "ui/language") || "system"
                            onChosen: (code) => appSettings.setValue("ui/language", code)
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Arayüz yazı tipi")
                            readonly property var codes: ["", "system"].concat(typography.uiFamilies())
                            model: [qsTr("Sona varsayılanı"), qsTr("Sistem varsayılanı")].concat(typography.uiFamilies())
                            currentIndex: Math.max(0, codes.indexOf(appSettings.get(appSettings.revision, "ui/fontFamily")))
                            onActivated: (i) => appSettings.setValue("ui/fontFamily", codes[i])
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            horizontalAlignment: Text.AlignLeft
                            text: qsTr("Arayüz yazı tipi, Sona yeniden başlatılınca uygulanır.")
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Sohbet yazı tipi")
                            readonly property var codes: ["", "system", "noto", "mono"]
                            model: [qsTr("Arayüz ile aynı"), qsTr("Sistem sans-serif"), "Noto Sans", qsTr("Eşit aralıklı (monospace)")]
                            currentIndex: Math.max(0, codes.indexOf(appSettings.get(appSettings.revision, "ui/chatFont")))
                            onActivated: (i) => appSettings.setValue("ui/chatFont", codes[i])
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Arayüz yazı boyutu")
                            readonly property var sizes: [90, 100, 110, 120]
                            model: sizes.map(v => Number(v / 100).toLocaleString(Qt.locale(), "f", 1) + "×")
                            currentIndex: Math.max(0, sizes.indexOf(Number(appSettings.get(appSettings.revision, "ui/fontScale"))))
                            onActivated: (i) => appSettings.setValue("ui/fontScale", sizes[i])
                        }
                        ComboRow {
                            Layout.fillWidth: true
                            title: qsTr("Sohbet yazı boyutu")
                            readonly property var sizes: [12, 13, 14, 15, 16, 18, 20]
                            model: sizes.map(v => String(v))
                            currentIndex: Math.max(0, sizes.indexOf(Number(appSettings.get(appSettings.revision, "ui/chatFontSize"))))
                            onActivated: (i) => appSettings.setValue("ui/chatFontSize", sizes[i])
                        }
                        Header { text: qsTr("Görünüm"); small: true }
                        // ---- theme cards: a small interface preview
                        Flow {
                            Layout.fillWidth: true
                            spacing: 12
                            Repeater {
                                model: Theme.themeOrder
                                delegate: Rectangle {
                                    id: themeCard
                                    required property string modelData
                                    readonly property var tp: Theme.themes[modelData]
                                    readonly property bool selected: Theme.name === modelData
                                    width: 132; height: 104
                                    radius: 12
                                    color: tp.bg2
                                    border.width: selected ? 2 : 1
                                    border.color: selected ? Theme.accent : themeMa.containsMouse ? Theme.borderStrong : Theme.border
                                    clip: true
                                    // sidebar + chat + message lines
                                    Rectangle { x: 1; y: 1; width: 38; height: parent.height - 2; radius: 11; color: themeCard.tp.bg1 }
                                    Rectangle { x: 8; y: 12; width: 24; height: 6; radius: 3; color: Theme.accent }
                                    Rectangle { x: 8; y: 24; width: 22; height: 5; radius: 2.5; color: themeCard.tp.textMuted; opacity: 0.6 }
                                    Rectangle { x: 8; y: 34; width: 18; height: 5; radius: 2.5; color: themeCard.tp.textMuted; opacity: 0.6 }
                                    Rectangle { x: 50; y: 14; width: 60; height: 6; radius: 3; color: themeCard.tp.text }
                                    Rectangle { x: 50; y: 26; width: 70; height: 5; radius: 2.5; color: themeCard.tp.textDim; opacity: 0.8 }
                                    Rectangle { x: 50; y: 38; width: 52; height: 5; radius: 2.5; color: themeCard.tp.textDim; opacity: 0.8 }
                                    Rectangle { x: 50; y: 52; width: 72; height: 14; radius: 5; color: themeCard.tp.bg3; border.width: 1; border.color: themeCard.tp.border }
                                    Text {
                                        anchors.left: parent.left
                                        anchors.bottom: parent.bottom
                                        anchors.leftMargin: 48
                                        anchors.bottomMargin: 9
                                        text: themeCard.tp.title
                                        color: themeCard.tp.text
                                        font.pixelSize: Theme.fontCaption
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle {
                                        visible: themeCard.selected
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 7
                                        width: 18; height: 18; radius: 9
                                        color: Theme.accent
                                        Icon { anchors.centerIn: parent; name: "check"; size: 11; strokeWidth: 3; color: Theme.textOnColor }
                                    }
                                    MouseArea {
                                        id: themeMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: appSettings.setValue("ui/theme", themeCard.modelData)
                                    }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: qsTr("Vurgu rengi"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                Text { text: qsTr("Düğmeler, seçili öğeler ve bağlantılar"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption }
                            }
                            Row {
                                spacing: 8
                                Repeater {
                                    model: Theme.accentOrder
                                    delegate: Rectangle {
                                        required property string modelData
                                        readonly property bool selected: Theme.accentName === modelData
                                        width: 28; height: 28; radius: 14
                                        color: Theme.accents[modelData].c
                                        border.width: selected ? 3 : 0
                                        border.color: Theme.bg2
                                        Rectangle {
                                            anchors.fill: parent
                                            anchors.margins: -3
                                            radius: width / 2
                                            color: "transparent"
                                            border.width: parent.selected ? 2 : 0
                                            border.color: parent.color
                                        }
                                        MouseArea {
                                            id: accMa
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: appSettings.setValue("ui/accent", parent.modelData)
                                        }
                                        ToolTip.visible: accMa.containsMouse
                                        ToolTip.delay: Theme.tooltipDelay
                                        ToolTip.text: Theme.accents[modelData].title
                                    }
                                }
                            }
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Kompakt görünüm")
                            description: qsTr("Mesajlar ve kişi listeleri daha sık aralıklı; aynı ekrana daha çok satır sığar.")
                            checked: Number(appSettings.get(appSettings.revision, "ui/density")) === 1
                            onToggled: (v) => appSettings.setValue("ui/density", v ? 1 : 0)
                        }
                        Divider {}
                        Header { text: qsTr("Bağlantı önizlemeleri"); small: true }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Sohbette bağlantı önizlemesi göster")
                            description: qsTr("YouTube, Steam, Sahibinden, Spotify, GitHub, Twitch, Reddit, Wikipedia gibi tanınan sitelerin bağlantıları kart olarak gösterilir. Önizleme için bu bilgisayar bağlantıdaki siteye bağlanır; IP adresin o siteye görünür. Kapatırsan hiçbir istek atılmaz.")
                            checked: appSettings.get(appSettings.revision, "ui/linkPreviews")
                            onToggled: (v) => appSettings.setValue("ui/linkPreviews", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: appSettings.get(appSettings.revision, "ui/linkPreviews")
                            title: qsTr("Diğer siteler için de önizleme (genel)")
                            description: qsTr("Tanınan listede olmayan sitelere de bağlanıp başlık ve resim çeker. Varsayılan kapalıdır: rastgele sitelere IP adresin görünür.")
                            checked: appSettings.get(appSettings.revision, "ui/linkPreviewsGeneric")
                            onToggled: (v) => appSettings.setValue("ui/linkPreviewsGeneric", v)
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Component.onCompleted: linkPreviews.refreshDiskUsage()   // measured in the background (the main thread does not wait)
                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Önizleme önbelleği: %1 MB (en çok 128 MB; başlıklar ve küçük resimler, Sona yeniden açılınca tekrar indirilmez)")
                                      .arg((linkPreviews.diskUsage / 1048576).toFixed(1))
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.WordWrap
                            }
                            PrimaryButton { variant: "ghost"; text: qsTr("Önbelleği temizle"); icon: "trash"; onClicked: linkPreviews.clearCache() }
                        }
                        Divider {}
                        Header { text: qsTr("Pencere"); small: true }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: app.trayAvailable
                            title: qsTr("Kapatınca sistem tepsisine küçült")
                            description: qsTr("Pencereyi kapattığında Sona arka planda çalışmaya ve sesi iletmeye devam eder. Tamamen çıkmak için tepsi simgesine sağ tıkla → Çıkış.")
                            checked: appSettings.get(appSettings.revision, "ui/closeToTray")
                            onToggled: (v) => appSettings.setValue("ui/closeToTray", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            visible: app.shortcutsSupported
                            title: qsTr("Windows açılınca başlat")
                            description: qsTr("Bilgisayar açıldığında Sona kendiliğinden çalışır (otomatik bağlanma açıksa sunucuna da bağlanır).")
                            checked: appSettings.get(appSettings.revision, "ui/autostart")
                            onToggled: (v) => app.setAutostart(v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            visible: app.shortcutsSupported
                            enabled: appSettings.get(appSettings.revision, "ui/autostart") && app.trayAvailable
                            opacity: enabled ? 1 : 0.5
                            title: qsTr("Sistem tepsisinde başlat")
                            description: qsTr("Otomatik başlatıldığında pencere açılmaz; Sona tepside bekler. Tepsi simgesine tıklayınca açılır.")
                            checked: appSettings.get(appSettings.revision, "ui/startHidden")
                            onToggled: (v) => appSettings.setValue("ui/startHidden", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            visible: app.shortcutsSupported
                            title: qsTr("Başlat menüsünde göster")
                            description: qsTr("Sona, Başlat menüsünde ve Windows aramasında uygulama olarak görünür; \"Başlangıç'a sabitle\" ve görev çubuğuna sabitleme çalışır. Uygulama klasörünü taşırsan kısayol bir sonraki açılışta kendini günceller.")
                            checked: appSettings.get(appSettings.revision, "ui/startMenuShortcut")
                            onToggled: (v) => app.setStartMenuShortcut(v)
                        }
                        ToggleSwitch {
                            id: assocSwitch
                            Layout.fillWidth: true
                            visible: app.shortcutsSupported
                            title: qsTr(".sona dosyalarını Sona ile aç")
                            description: qsTr("Bir bağlantı dosyasına çift tıkladığınızda Sona açılır. Başka bir uygulamaya ait ilişkilendirme değiştirilmez.")
                            checked: app.fileAssociated()
                            onToggled: (v) => { app.setFileAssociation(v); checked = Qt.binding(() => app.fileAssociated()) }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            visible: app.shortcutsSupported
                            spacing: 16
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: qsTr("Masaüstü kısayolu"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("Masaüstüne Sona simgeli bir kısayol ekler.")
                                    color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap
                                }
                            }
                            PrimaryButton {
                                text: qsTr("Kısayol oluştur")
                                icon: "plus"
                                variant: "secondary"
                                onClicked: app.createDesktopShortcut()
                            }
                        }
                        Divider {}
                        Header { text: qsTr("Performans"); small: true }
                        ComboRow {
                            id: gfxCombo
                            Layout.fillWidth: true
                            title: qsTr("Grafik arabirimi (yeniden başlatınca uygulanır)")
                            readonly property var keys: Qt.platform.os === "windows"
                                                        ? ["auto", "d3d11", "d3d12", "opengl", "software"]
                                                        : ["auto", "opengl", "vulkan", "software"]
                            readonly property var labels: Qt.platform.os === "windows"
                                ? [qsTr("Otomatik — klasik sunum, monitörün GPU'su (önerilen)"), qsTr("Direct3D 11 — modern (FLIP) sunum"),
                                   qsTr("Direct3D 12"), qsTr("OpenGL"), qsTr("Yazılım (GPU yok / sorunlu sürücü)")]
                                : [qsTr("Otomatik (önerilen)"), qsTr("OpenGL"), qsTr("Vulkan"), qsTr("Yazılım")]
                            model: labels
                            currentIndex: Math.max(0, keys.indexOf(appSettings.get(appSettings.revision, "ui/graphicsApi")))
                            onActivated: (i) => {
                                appSettings.setValue("ui/graphicsApi", keys[i])
                                app.toast(qsTr("Değişiklik uygulamayı yeniden başlatınca geçerli olur"), false)
                            }
                        }
                        Divider {}
                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Performans ve bağlantı: CPU, RAM, GPU, ağ, ses ve görüntü durumu (yalnızca gözlem)")
                                color: Theme.textDim
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.WordWrap
                            }
                            PrimaryButton { variant: "secondary"; text: qsTr("Aç"); onClicked: window.openPerformance() }
                        }
                        Divider {}
                        Header { text: qsTr("Dosyalar"); small: true }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            text: qsTr("Resimler tıklayınca önbellekten açılır (önbellekte yoksa önce sunucudan önbelleğe iner). Yarım kalan yükleme ve indirmeler uygulama yeniden açıldığında kaldığı yerden devam eder. Sunucu toplam depolama kotasını aşınca en eski dosyalar silinir.")
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            title: qsTr("Kaydederken konum sor")
                            description: qsTr("Açıkken her dosya için nereye kaydedileceği sorulur (son seçtiğin klasör hatırlanır). Kapalıyken dosyalar doğrudan İndirilenler/Sona klasörüne iner.")
                            checked: appSettings.get(appSettings.revision, "files/askLocation")
                            onToggled: (v) => appSettings.setValue("files/askLocation", v)
                        }
                        RowLayout {
                            id: cacheRow
                            Layout.fillWidth: true
                            spacing: 10
                            property double cacheBytes: -1
                            // the size is computed only once when the page opens (not every frame)
                            function refreshSize() { cacheBytes = app.transfers.previewCacheSize() }
                            Connections {
                                target: dlg
                                function onPageChanged() { if (dlg.page === 4) cacheRow.refreshSize() }
                                function onOpened() { if (dlg.page === 4) cacheRow.refreshSize() }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: qsTr("Resim önbelleği"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: (cacheRow.cacheBytes >= 0 ? app.transfers.formatSize(cacheRow.cacheBytes) + " · " : "")
                                          + qsTr("sohbetteki resimlerin önizlemeleri; silinirse gerektiğinde yeniden iner")
                                    color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap
                                }
                            }
                            PrimaryButton {
                                text: qsTr("İndirme klasörü")
                                icon: "folder"
                                variant: "secondary"
                                onClicked: Qt.openUrlExternally(app.transfers.defaultSaveFolder())
                            }
                            PrimaryButton {
                                text: qsTr("Önbelleği temizle")
                                icon: "trash"
                                variant: "secondary"
                                onClicked: { app.transfers.clearPreviewCache(); cacheRow.refreshSize() }
                            }
                        }

                        Divider {}
                        Header { text: qsTr("Klavye kısayolları"); small: true }
                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 18
                            rowSpacing: 8
                            Repeater {
                                model: [
                                    ["Ctrl + K", qsTr("Oda ya da kişi ara, hızlı geçiş")],
                                    ["Ctrl + Shift + M", qsTr("Mikrofonu aç/kapat")],
                                    ["Ctrl + Shift + D", qsTr("Sağırlaştır (sesi kapat)")],
                                    ["Ctrl + ,", qsTr("Ayarlar")],
                                    ["Ctrl + Shift + Y", qsTr("Ses odasından ayrıl")],
                                    ["Alt + ↑ / ↓", qsTr("Önceki / sonraki oda")],
                                    ["Alt + Shift + ↑ / ↓", qsTr("Okunmamış mesajı olan oda")],
                                    ["F / M", qsTr("Yayın: tam ekran / yayın sesini kapat-aç")],
                                    ["Ctrl + " + qsTr("tekerlek"), qsTr("Yayını yakınlaştır / uzaklaştır")],
                                    ["Esc", qsTr("Yakınlaştırmayı sıfırla, tam ekrandan çık, açık pencereyi kapat")],
                                    ["Shift + " + qsTr("sil"), qsTr("Mesajı onay sormadan sil")],
                                    [qsTr("Çift tık (oda)"), qsTr("Ses odasına katıl")],
                                    [qsTr("Tık (avatar / ad)"), qsTr("Profil kartı; çift tık: özel mesaj")]
                                ]
                                delegate: RowLayout {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Rectangle {
                                        implicitWidth: keyTxt.implicitWidth + 14
                                        implicitHeight: 22
                                        radius: 5
                                        color: Theme.bg3
                                        border.width: 1
                                        border.color: Theme.borderStrong
                                        Text { id: keyTxt; anchors.centerIn: parent; text: modelData[0]; color: Theme.text; font.pixelSize: Theme.fontSmall; font.weight: Font.DemiBold }
                                    }
                                    Text { Layout.fillWidth: true; text: modelData[1]; color: Theme.textDim; font.pixelSize: Theme.fontCaption; elide: Text.ElideRight }
                                }
                            }
                        }
                        Item { height: 10 }
                    }
                }

                // ================================================= SUNUCULAR
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 14

                        // ---- name and icon of the connected server (changes for everyone)
                        Header { text: qsTr("Bağlı sunucu"); small: true; visible: app.connectionState === 2 }
                        Rectangle {
                            visible: app.connectionState === 2
                            Layout.fillWidth: true
                            implicitHeight: srvCol.implicitHeight + 32
                            radius: 14
                            color: Theme.bg3
                            border.width: 1
                            border.color: Theme.border
                            ColumnLayout {
                                id: srvCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 16
                                spacing: 14
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 16
                                    Item {
                                        Layout.preferredWidth: 64
                                        Layout.preferredHeight: 64
                                        Rectangle {
                                            anchors.fill: parent
                                            visible: app.serverIcon === ""
                                            radius: 18
                                            gradient: Gradient {
                                                GradientStop { position: 0; color: Theme.accentHover }
                                                GradientStop { position: 1; color: Qt.darker(Theme.accent, 1.55) }
                                            }
                                            Text {
                                                anchors.centerIn: parent
                                                text: app.serverName.length ? typography.initial(app.serverName) : "S"
                                                color: Theme.textOnColor
                                                font.pixelSize: Theme.fontDisplay
                                                font.weight: Font.Black
                                            }
                                        }
                                        Avatar {
                                            anchors.fill: parent
                                            visible: app.serverIcon !== ""
                                            name: app.serverName
                                            imageKey: "#sunucu"
                                            desc: app.serverIcon
                                            size: 64
                                            square: true
                                            showRing: false
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 6
                                        Text { text: qsTr("Sunucu adı"); color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold }
                                        Text {
                                            Layout.fillWidth: true
                                            text: app.serverName
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBodyLg
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Text {
                                        Layout.fillWidth: true
                                        text: admin.loggedIn
                                              ? qsTr("Bu sunucuda %1 olarak yönetici oturumun açık. Sunucu adı, simgesi, kullanıcılar, odalar ve ayarlar Admin Panelinden yönetilir.").arg(admin.adminName)
                                              : qsTr("Sunucu adı, simgesi, kullanıcılar, odalar ve ayarlar Admin Panelinden yönetilir. Yönetici hesabı sunucu şifresinden ayrıdır.")
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        wrapMode: Text.WordWrap
                                    }
                                    // Single entry point (15.2.2): admin sign-in without a session, else straight to the panel (window.openAdmin).
                                    // An admin session belongs to this connection only; dropped on disconnect (AdminController::reset).
                                    PrimaryButton {
                                        variant: "ghost"; text: qsTr("Admin Paneli"); icon: "shield"
                                        enabled: app.connectionState === 2 && !admin.busy
                                        onClicked: { dlg.close(); window.openAdmin() }
                                    }
                                }
                            }
                        }
                        Header { text: qsTr("Kayıtlı sunucular"); small: true }
                        Text {
                            visible: appSettings.savedServers.length === 0
                            text: qsTr("Henüz kayıtlı sunucu yok. Başarılı her bağlantı otomatik kaydedilir.")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                        }
                        Repeater {
                            model: appSettings.savedServers
                            delegate: Card {
                                implicitHeight: 72
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: 14
                                    spacing: 12
                                    Rectangle {
                                        Layout.preferredWidth: 42; Layout.preferredHeight: 42; radius: 12
                                        color: Theme.avatarColor(modelData.name)
                                        Text { anchors.centerIn: parent; text: typography.initial(modelData.name || "?"); color: Theme.textOnColor; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 0
                                        TextField {
                                            Layout.fillWidth: true
                                            text: modelData.name
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBodyLg
                                            font.weight: Font.DemiBold
                                            leftPadding: 4
                                            background: Rectangle { radius: 6; color: parent.activeFocus ? Theme.bg0 : "transparent"; border.width: parent.activeFocus ? 1 : 0; border.color: Theme.accent }
                                            onEditingFinished: appSettings.setServerName(index, text)
                                        }
                                        Text {
                                            leftPadding: 4
                                            text: modelData.username + " @ " + typography.ltr(modelData.host + ":" + modelData.port) + (modelData.hasPassword ? qsTr("  ·  şifre kayıtlı") : "")
                                            color: Theme.textMuted
                                            font.pixelSize: Theme.fontCaption
                                        }
                                    }
                                    ToggleSwitch {
                                        Layout.preferredWidth: 170
                                        enabled: modelData.hasPassword
                                        title: qsTr("Otomatik bağlan")
                                        checked: modelData.autoConnect
                                        onToggled: (v) => appSettings.setAutoConnect(index, v)
                                    }
                                    IconButton {
                                        icon: "trash"
                                        iconColor: hovered ? Theme.danger : Theme.textDim
                                        tooltip: qsTr("Sil")
                                        onClicked: appSettings.removeServer(index)
                                    }
                                }
                            }
                        }
                    }
                }

                // ============================================= UPDATES
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 14
                        Text {
                            Layout.fillWidth: true
                            color: Theme.textDim
                            font.pixelSize: Theme.fontBody
                            text: qsTr("Mevcut sürüm: %1").arg(updates.currentVersion)
                                  + (updates.lastCheck > 0 ? "  ·  " + qsTr("Son denetim: %1").arg(updates.timeText(updates.lastCheck)) : "")
                            wrapMode: Text.WordWrap
                        }
                        UpdatePanel { Layout.fillWidth: true }
                        Divider {}
                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: updates.configured
                            title: qsTr("Güncellemeleri otomatik denetle")
                            description: qsTr("Yaklaşık altı saatte bir sürüm bilgisini okur. Kişisel bilgi ya da kullanım verisi gönderilmez.")
                            checked: appSettings.get(appSettings.revision, "update/enabled")
                            onToggled: (v) => appSettings.setValue("update/enabled", v)
                        }
                        ToggleSwitch {
                            Layout.fillWidth: true
                            enabled: updates.configured && updates.canInstall
                            title: qsTr("Güncellemeyi otomatik indir")
                            description: qsTr("Kurulum yine senin onayınla yapılır.")
                            checked: appSettings.get(appSettings.revision, "update/autoDownload")
                            onToggled: (v) => appSettings.setValue("update/autoDownload", v)
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            enabled: updates.configured
                            opacity: enabled ? 1 : 0.45
                            Text { Layout.fillWidth: true; text: qsTr("Güncelleme kanalı"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Medium }
                            Segmented {
                                options: [{ v: "stable", t: qsTr("Kararlı") }, { v: "beta", t: qsTr("Beta") }]
                                value: appSettings.get(appSettings.revision, "update/channel")
                                onPicked: (v) => appSettings.setValue("update/channel", v)
                            }
                        }
                    }
                }

                // ================================================== HAKKINDA
                Page {
                    ColumnLayout {
                        width: parent.width
                        spacing: 14
                        RowLayout {
                            spacing: 14
                            Rectangle {
                                Layout.preferredWidth: 56; Layout.preferredHeight: 56; radius: 16
                                gradient: Gradient {
                                    GradientStop { position: 0; color: Theme.accentHover }
                                    GradientStop { position: 1; color: Qt.darker(Theme.accent, 1.55) }
                                }
                                Icon { anchors.centerIn: parent; name: "radio"; size: 30; color: Theme.textOnColor }
                            }
                            ColumnLayout {
                                spacing: 0
                                Text { text: "Sona " + app.appVersion; color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                                Text { text: qsTr("Yüksek performanslı sesli sohbet ve ekran paylaşımı"); color: Theme.textDim; font.pixelSize: Theme.fontBody }
                            }
                        }
                        // The project name and address are not translated
                        Text { text: "Sona Project · sona.opensource@gmail.com"; color: Theme.textDim; font.pixelSize: Theme.fontCaption }
                        Card {
                            implicitHeight: tech.implicitHeight + 32
                            Column {
                                id: tech
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 16
                                spacing: 8
                                Repeater {
                                    model: [
                                        app.noiseSuppressionAvailable
                                            ? qsTr("Ses: 48 kHz Opus (FEC), uyarlamalı jitter buffer, RNNoise gürültü engelleme, SpeexDSP yankı engelleme")
                                            : qsTr("Ses: 48 kHz Opus (FEC), uyarlamalı jitter buffer, SpeexDSP yankı engelleme"),
                                        qsTr("Yayın: izleyici bağlantısına göre uyarlamalı bit hızı ve kare hızı"),
                                        qsTr("Dosya: duraklatılabilir / devam ettirilebilir aktarım, sunucuda kalıcı geçmiş"),
                                        qsTr("Görüntü: H.264 — NVENC / AMF / Quick Sync / x264, DXGI GPU yakalama"),
                                        qsTr("Ağ: TCP kontrol + UDP medya, anahtar kare isteğiyle hızlı toparlanma"),
                                        qsTr("Güvenlik: TLS 1.3 ve AES-256-GCM taşıma şifrelemesi (uçtan uca değil; eski sunucuda yok)"),
                                        qsTr("Arayüz: Qt %1 Quick, GPU hızlandırmalı").arg("6")
                                    ]
                                    delegate: Row {
                                        spacing: 8
                                        Icon { name: "check"; size: 15; color: Theme.success }
                                        Text { text: modelData; color: Theme.textDim; font.pixelSize: Theme.fontBody }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    FileDialog {
        id: imgDialog
        property int kind: 0
        title: kind === 0 ? qsTr("Avatar resmi seç") : kind === 2 ? qsTr("Sunucu simgesi seç") : qsTr("Arka plan resmi seç")
        nameFilters: [qsTr("Resimler (*.png *.jpg *.jpeg *.webp *.bmp *.gif)")]
        onAccepted: app.setProfileImageFile(kind, selectedFile.toString())
    }

    // ------------------------------------------------------------ components
    component Page: Item {
        id: pg
        default property alias content: inner.data
        ScrollView {
            id: sv
            anchors.fill: parent
            clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: ThinScrollBar {
                parent: sv
                x: sv.width - width - 4
                y: 4
                height: sv.height - 8
            }
            Item {
                width: sv.availableWidth
                implicitHeight: inner.childrenRect.height + 48
                Item {
                    id: inner
                    x: 32
                    y: 22
                    width: parent.width - 64
                    height: childrenRect.height
                }
            }
        }
        FadeEdges { anchors.fill: sv; target: sv.contentItem; color: Theme.bg2; size: 30 }
    }

    component Header: Text {
        property bool small: false
        color: Theme.text
        font.pixelSize: small ? 15 : 22
        font.weight: Font.Bold
        Layout.topMargin: small ? 4 : 0
    }

    // Recently used profile picture tile: click → reuse, × on hover → remove from history
    component RecentTile: Item {
        id: rt
        property string url
        property bool round: true
        property bool selected: false
        signal picked()
        signal forget()
        opacity: app.connectionState === 2 ? 1 : 0.5
        Rectangle {
            anchors.fill: parent
            radius: rt.round ? width / 2 : 12
            color: "transparent"
            border.width: rt.selected ? 3 : (rt.round ? 0 : 1)
            border.color: rt.selected ? Theme.accent : Theme.border
        }
        Image {
            anchors.fill: parent
            anchors.margins: rt.round ? 4 : 3
            source: rt.url
            sourceSize.width: width * 2
            sourceSize.height: height * 2
            asynchronous: true
            cache: false
            fillMode: Image.PreserveAspectCrop
        }
        MouseArea {
            id: rtMa
            anchors.fill: parent
            hoverEnabled: true
            enabled: app.connectionState === 2
            cursorShape: Qt.PointingHandCursor
            onClicked: rt.picked()
        }
        ToolTip.visible: rtMa.containsMouse
        ToolTip.delay: Theme.tooltipDelay
        ToolTip.text: rt.selected ? qsTr("Şu an kullanılıyor") : qsTr("Yeniden kullan")
        Rectangle {
            visible: (rtMa.containsMouse || xMa.containsMouse) && !rt.selected
            width: 20; height: 20; radius: 10
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: rt.round ? -2 : -6
            color: xMa.containsMouse ? Theme.danger : Theme.bg4
            border.width: 2
            border.color: Theme.bg1
            Icon { anchors.centerIn: parent; name: "x"; size: 10; color: Theme.textOnColor }
            MouseArea {
                id: xMa
                anchors.fill: parent
                anchors.margins: -3
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: rt.forget()
            }
        }
    }

    SoundPicker { id: soundPicker }
    function openSoundPicker(slot) {
        openPage(2)
        soundPicker.openFor(slot, slot === "stream" ? qsTr("Ekran paylaşımı") : slot === "join" ? qsTr("Odaya katılma") : qsTr("Mesaj"))
    }

    // Notification sound of an event: name of the current sound (click → library), listen, back to default
    component SoundSlotRow: Rectangle {
        id: ssr
        property string slot
        property string title
        property string description
        property string iconName
        readonly property string current: (app.soundsRevision, appSettings.revision, app.soundForSlot(slot))
        readonly property bool isDefault: (app.soundsRevision, current === app.defaultSoundForSlot(slot))
        Layout.fillWidth: true
        implicitHeight: 64
        radius: 12
        color: Theme.bg3
        border.width: 1
        border.color: Theme.border
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 10
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 36
                Layout.preferredHeight: 36
                radius: 18
                color: Theme.accentSoft
                Icon { anchors.centerIn: parent; name: ssr.iconName; size: 17; color: Theme.accentText }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text { text: ssr.title; color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold }
                Text { Layout.fillWidth: true; text: ssr.description; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; elide: Text.ElideRight }
            }
            // current sound: click opens the picker
            Rectangle {
                Layout.preferredWidth: Math.min(230, Math.max(140, curTxt.implicitWidth + 44))
                Layout.preferredHeight: 34
                radius: 8
                color: curMa.containsMouse ? Theme.bg4 : Theme.bg1
                border.width: 1
                border.color: curMa.containsMouse ? Theme.accent : Theme.borderStrong
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    spacing: 6
                    Text {
                        id: curTxt
                        Layout.fillWidth: true
                        text: (app.soundsRevision, app.soundTitle(ssr.current)) + (ssr.isDefault ? qsTr("  · varsayılan") : "")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                    }
                    Icon { name: "chevronDown"; size: 14; color: Theme.textDim }
                }
                MouseArea {
                    id: curMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: soundPicker.openFor(ssr.slot, ssr.title)
                }
            }
            IconButton { icon: "play"; tooltip: qsTr("Dinle"); onClicked: app.playSound(ssr.current) }
            IconButton {
                icon: "refresh"
                enabled: !ssr.isDefault
                opacity: enabled ? 1 : 0.35
                tooltip: qsTr("Varsayılana dön")
                onClicked: { app.setSoundForSlot(ssr.slot, app.defaultSoundForSlot(ssr.slot)); app.playSound(app.defaultSoundForSlot(ssr.slot)) }
            }
        }
    }

    component Divider: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.border
    }

    component Card: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 120
        radius: 12
        color: Theme.bg3
        border.width: 1
        border.color: Theme.border
    }

    component Segmented: Rectangle {
        id: seg
        property var options: []
        property var value
        signal picked(var v)
        implicitWidth: segRow.implicitWidth + 6
        implicitHeight: 38
        radius: 9
        color: Theme.bg0
        border.width: 1
        border.color: Theme.border
        Row {
            id: segRow
            anchors.centerIn: parent
            spacing: 2
            Repeater {
                model: seg.options
                delegate: Rectangle {
                    width: optTxt.implicitWidth + 28
                    height: 32
                    radius: 7
                    color: seg.value === modelData.v ? Theme.accent : optMa.containsMouse ? Theme.bg3 : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }
                    Text {
                        id: optTxt
                        anchors.centerIn: parent
                        text: modelData.t
                        color: seg.value === modelData.v ? Theme.textOnColor : Theme.textDim
                        font.pixelSize: Theme.fontBody
                        font.weight: Font.DemiBold
                    }
                    MouseArea { id: optMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: seg.picked(modelData.v) }
                }
            }
        }
    }

    // Microphone level bar + draggable threshold
    component LevelMeter: Item {
        id: lm
        property real level: 0          // 0..1 (−80..0 dB)
        property real thresholdDb: -50
        signal thresholdDragged(real db)
        implicitHeight: 26
        readonly property real thrPos: Math.max(0, Math.min(1, (thresholdDb + 80) / 80))

        Rectangle {
            id: track
            anchors.fill: parent
            radius: 6
            color: Theme.bg0
            clip: true
            Rectangle {
                width: lm.thrPos * parent.width
                height: parent.height
                color: Theme.warningSoft
                visible: lm.thresholdDb > -100
            }
            Rectangle {
                height: parent.height
                width: lm.level * parent.width
                radius: 6
                Behavior on width { NumberAnimation { duration: 50 } }
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: Theme.meterGood }
                    GradientStop { position: 0.75; color: Theme.speaking }
                    GradientStop { position: 1; color: Theme.warning }
                }
                opacity: lm.level >= lm.thrPos || lm.thresholdDb <= -100 ? 1 : 0.35
            }
        }
        Rectangle {
            visible: lm.thresholdDb > -100
            x: lm.thrPos * lm.width - width / 2
            y: -4
            width: 4
            height: lm.height + 8
            radius: 2
            color: Theme.textOnColor
            MouseArea {
                anchors.fill: parent
                anchors.margins: -8
                cursorShape: Qt.SizeHorCursor
                onPositionChanged: (m) => {
                    if (!pressed) return
                    const p = mapToItem(lm, m.x, 0).x / lm.width
                    lm.thresholdDragged(Math.max(-80, Math.min(-10, p * 80 - 80)))
                }
            }
        }
    }
}
