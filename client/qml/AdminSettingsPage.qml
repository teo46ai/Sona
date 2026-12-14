import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

// Server settings: the server configuration is updated atomically (unknown lines, comments, TLS kept). Those applied at once and
// those needing a restart are marked separately. TLS key, port, storage migration and values that turn security off are NOT here.
Item {
    id: pg
    property var panel
    property var rows: []
    property var edits: ({})
    property int dirty: 0
    function load() { panel.run("settings.get", {}, (ok, msg, r) => { if (ok) { rows = r; edits = ({}); dirty = 0 } else panel.say(msg, false) }) }
    onPanelChanged: if (panel) load()
    function setVal(k, v) { edits[k] = v; dirty = Object.keys(edits).length }
    function save() {
        panel.run("settings.set", edits, (ok, msg) => { panel.say(msg, ok); if (ok) load() })
    }
    function listValue(d) {
        const v = pg.edits[d.key] !== undefined ? pg.edits[d.key] : d.value
        return v.indexOf("*") >= 0 ? "cizim,sunum" : v
    }
    // Setting names come from the server in Turkish; translated by the fixed key/category (unknown: server text)
    function descText(d) {
        switch (d.key) {
        case "server_name": return qsTr("Sunucu adı")
        case "password": return qsTr("Sunucu ortak şifresi (yeni bağlantılar için; yönetici parolasından bağımsız)")
        case "max_users": return qsTr("Aynı anda en çok kullanıcı")
        case "max_channels": return qsTr("En çok oda sayısı")
        case "allow_channel_edit": return qsTr("Kullanıcılar oda oluşturup düzenleyebilsin")
        case "history_size": return qsTr("Bellekte tutulan ve ilk açılışta gönderilen mesaj sayısı")
        case "max_file_mb": return qsTr("Tek dosya üst sınırı (MB)")
        case "file_quota_mb": return qsTr("Toplam dosya kotası (MB); aşılırsa en eski dosyalar silinir")
        case "activities_allow": return qsTr("Kullanıcılara sunulan etkinlikler (yalnız güvenilir: cizim, sunum)")
        case "convert_sandbox": return qsTr("Sunum dönüştürme yalıtımı: auto | require")
        case "convert_timeout": return qsTr("Sunum dönüştürme zaman aşımı (sn)")
        case "stats_interval": return qsTr("Durum satırı aralığı (sn)")
        case "rekey_seconds": return qsTr("UDP anahtar yenileme aralığı (sn) — yeniden başlatma gerekir")
        }
        return d.desc
    }
    function catText(c) {
        switch (c) {
        case "Genel": return qsTr("Genel")
        case "Limitler": return qsTr("Limitler")
        case "Odalar": return qsTr("Odalar")
        case "Sohbet": return qsTr("Sohbet")
        case "Dosyalar": return qsTr("Dosyalar")
        case "Etkinlikler": return qsTr("Etkinlikler")
        case "Sunum": return qsTr("Sunum")
        case "Günlük": return qsTr("Günlük")
        case "Güvenlik": return qsTr("Güvenlik")
        }
        return c
    }
    function cats() { const s = []; for (const r of rows) if (s.indexOf(r.category) < 0) s.push(r.category); return s }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Sunucu Ayarları"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("Geri al"); enabled: pg.dirty > 0; onClicked: pg.load() }
            PrimaryButton { text: qsTr("Kaydet"); enabled: pg.dirty > 0 && panel.isOwner; onClicked: pg.save() }
        }
        Text { visible: !panel.isOwner; color: Theme.warning; font.pixelSize: Theme.fontBody; text: qsTr("Ayarları yalnız sahip değiştirebilir; burada salt okunur görünür.") }
        ScrollView {
            Layout.fillWidth: true; Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: parent.width; spacing: 16
                // Server icon: owner only (the server also verifies the owner admin session). Name: the "server_name" line below.
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 6
                    Text { text: qsTr("Sunucu simgesi"); color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 }
                    Rectangle {
                        Layout.fillWidth: true; implicitHeight: iconCol.implicitHeight + 24; radius: 10; color: Theme.bg2; border.width: 1; border.color: Theme.border
                        ColumnLayout {
                            id: iconCol
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 12; spacing: 10
                            Flow {
                                Layout.fillWidth: true; spacing: 8
                                Repeater {
                                    model: Theme.avatarEmojis.length
                                    delegate: Rectangle {
                                        required property int index
                                        readonly property bool sel: app.serverIcon === "preset:" + index
                                        width: 42; height: 42; radius: 12; color: "transparent"
                                        border.width: sel ? 3 : 0; border.color: Theme.accent
                                        opacity: panel.isOwner ? 1 : 0.5
                                        Avatar { anchors.centerIn: parent; name: app.serverName; desc: "preset:" + index; size: 34; square: true; showRing: false }
                                        MouseArea { anchors.fill: parent; enabled: panel.isOwner; cursorShape: Qt.PointingHandCursor; onClicked: app.setServerIconPreset(index) }
                                    }
                                }
                            }
                            RowLayout {
                                spacing: 10
                                PrimaryButton { text: qsTr("Resim yükle"); icon: "image"; enabled: panel.isOwner; onClicked: iconDialog.open() }
                                PrimaryButton { variant: "ghost"; text: qsTr("Simgeyi kaldır"); enabled: panel.isOwner && app.serverIcon !== ""; onClicked: app.setServerIconPreset(-1) }
                                Text { Layout.fillWidth: true; text: qsTr("Değişiklik herkeste anında görünür."); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; wrapMode: Text.WordWrap }
                            }
                        }
                    }
                }
                Repeater {
                    model: pg.cats()
                    delegate: ColumnLayout {
                        required property string modelData
                        Layout.fillWidth: true; spacing: 6
                        Text { text: pg.catText(modelData); color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 }
                        Repeater {
                            model: pg.rows.filter(r => r.category === modelData)
                            delegate: Rectangle {
                                id: rowItem
                                required property var modelData
                                Layout.fillWidth: true; implicitHeight: 54; radius: 10; color: Theme.bg2; border.width: 1; border.color: Theme.border
                                RowLayout {
                                    anchors.fill: parent; anchors.margins: 12; spacing: 10
                                    ColumnLayout {
                                        Layout.fillWidth: true; spacing: 1
                                        Text { text: pg.descText(modelData); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight; Layout.fillWidth: true }
                                        Text { text: modelData.key + (modelData.kind === "ro" ? "" : modelData.live === "1" ? qsTr("  ·  anında uygulanır") : qsTr("  ·  YENİDEN BAŞLATMA GEREKİR"))
                                               color: modelData.kind !== "ro" && modelData.live !== "1" ? Theme.warning : Theme.textMuted; font.pixelSize: Theme.fontSmall }
                                    }
                                    Item {
                                        Layout.preferredWidth: 230
                                        Layout.preferredHeight: 34
                                        Text { visible: rowItem.modelData.kind === "ro"; anchors.fill: parent; verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignRight
                                               text: rowItem.modelData.value; color: Theme.textDim; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                                        ToggleSwitch { visible: rowItem.modelData.kind === "bool"; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                                       checked: rowItem.modelData.value === "1"; enabled: panel.isOwner; onToggled: (v) => pg.setVal(rowItem.modelData.key, v ? "1" : "0") }
                                        ComboBox { visible: rowItem.modelData.kind === "enum"; anchors.fill: parent; model: ["auto", "require"]
                                                   currentIndex: model.indexOf(rowItem.modelData.value); enabled: panel.isOwner; onActivated: pg.setVal(rowItem.modelData.key, model[currentIndex]) }
                                        Row {
                                            visible: rowItem.modelData.kind === "list"; anchors.right: parent.right; spacing: 8
                                            Repeater {
                                                model: ["cizim"].concat(pg.listValue(rowItem.modelData).split(",").filter(x => x && x !== "cizim"))
                                                delegate: CheckBox {
                                                    required property string modelData
                                                    text: modelData; enabled: panel.isOwner
                                                    checked: ("," + pg.listValue(rowItem.modelData) + ",").indexOf("," + modelData + ",") >= 0
                                                    onToggled: {
                                                        const cur = pg.listValue(rowItem.modelData).split(",").filter(x => x)
                                                        const i = cur.indexOf(modelData)
                                                        if (checked && i < 0) cur.push(modelData); else if (!checked && i >= 0) cur.splice(i, 1)
                                                        pg.setVal(rowItem.modelData.key, cur.join(","))
                                                    }
                                                }
                                            }
                                        }
                                        TextField {
                                            visible: rowItem.modelData.kind === "int" || rowItem.modelData.kind === "str" || rowItem.modelData.kind === "secret"
                                            anchors.fill: parent
                                            text: rowItem.modelData.kind === "secret" ? "" : rowItem.modelData.value
                                            placeholderText: rowItem.modelData.kind === "secret" ? (rowItem.modelData.value ? qsTr("(ayarlı — değiştirmek için yaz)") : qsTr("ayarlanmamış")) : ""
                                            echoMode: rowItem.modelData.kind === "secret" ? TextInput.Password : TextInput.Normal
                                            enabled: panel.isOwner; color: Theme.text; selectByMouse: true
                                            onTextEdited: {
                                                const changed = rowItem.modelData.kind === "secret" ? text !== "" : text !== rowItem.modelData.value
                                                if (changed) pg.setVal(rowItem.modelData.key, text)
                                                else { delete pg.edits[rowItem.modelData.key]; pg.dirty = Object.keys(pg.edits).length }
                                            }
                                            background: Rectangle { radius: 8; color: Theme.bg1; border.width: 1; border.color: parent.activeFocus ? Theme.accent : Theme.border }
                                        }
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
        id: iconDialog
        title: qsTr("Sunucu simgesi seç")
        nameFilters: [qsTr("Resimler (*.png *.jpg *.jpeg *.webp *.bmp *.gif)")]
        onAccepted: app.setProfileImageFile(2, selectedFile.toString())
    }
}
