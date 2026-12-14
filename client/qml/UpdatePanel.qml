import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Update state, release notes, progress and actions (shared by the Settings page and the update window).
// "Verified" is shown only after the signature and package checks pass.
ColumnLayout {
    id: root
    spacing: Theme.sp3
    signal later()

    // order of UpdateManager.State
    readonly property int stUnconfigured: 0
    readonly property int stChecking: 2
    readonly property int stUpToDate: 3
    readonly property int stAvailable: 4
    readonly property int stDownloading: 5
    readonly property int stVerifying: 6
    readonly property int stReady: 7
    readonly property int stInstalling: 8
    readonly property int stError: 9
    readonly property int st: updates.state
    readonly property bool offered: st >= stAvailable && st <= stInstalling

    function install() {
        const busy = updates.busyReasons()
        window.confirm({
            title: qsTr("Güncelle ve yeniden başlat"),
            text: busy.length === 0
                  ? qsTr("Sona kapanıp yeni sürümle yeniden açılacak.")
                  : qsTr("Şu etkin işler kesilecek: %1. Şimdi güncellemek yerine daha sonra güncelleyebilirsin.").arg(busy.join(", ")),
            confirmText: busy.length === 0 ? qsTr("Güncelle") : qsTr("Yine de güncelle"),
            danger: busy.length !== 0,
            enterAccepts: busy.length === 0
        }, () => updates.installAndRestart())
    }

    Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: root.st === root.stError ? Theme.warning : Theme.text
        font.pixelSize: Theme.fontBodyLg
        font.weight: Font.DemiBold
        text: {
            switch (root.st) {
            case root.stUnconfigured: return qsTr("Bu derlemede güncelleme kaynağı tanımlı değil; internet güncellemesi kapalı.")
            case root.stChecking: return qsTr("Güncellemeler denetleniyor…")
            case root.stUpToDate: return qsTr("Sona güncel.")
            case root.stAvailable: return qsTr("Yeni sürüm: %1 (%2)").arg(updates.newVersion).arg(updates.sizeText(updates.packageSize))
            case root.stDownloading: return qsTr("Sürüm %1 indiriliyor… %%2").arg(updates.newVersion).arg(Math.floor(updates.progress * 100))
            case root.stVerifying: return qsTr("Paket doğrulanıyor…")
            case root.stReady: return qsTr("Sürüm %1 indirildi ve doğrulandı.").arg(updates.newVersion)
            case root.stInstalling: return qsTr("Güncelleme başlatılıyor…")
            case root.stError: return updates.errorText
            default: return qsTr("Henüz denetlenmedi.")
            }
        }
    }
    Text {
        visible: updates.notice !== ""
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.warning
        font.pixelSize: Theme.fontBody
        text: updates.notice
    }
    Text {
        visible: root.st === root.stAvailable && !updates.canInstall
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
        text: qsTr("Bu kurulum kendini güncelleyemiyor (yazma izni yok ya da eski paket). Yeni sürümü sürüm sayfasından elle indirin.")
    }
    Rectangle {
        visible: root.st === root.stDownloading || root.st === root.stVerifying
        Layout.fillWidth: true
        implicitHeight: 6
        radius: 3
        color: Theme.bg0
        Rectangle { width: parent.width * updates.progress; height: parent.height; radius: 3; color: Theme.accent }
    }
    Rectangle {
        visible: root.offered && updates.notes !== ""
        Layout.fillWidth: true
        implicitHeight: Math.min(150, notesText.implicitHeight + 20)
        radius: Theme.radiusLg
        color: Theme.bg3
        border.width: 1
        border.color: Theme.border
        ScrollView {
            anchors.fill: parent
            anchors.margins: 10
            clip: true
            contentWidth: availableWidth
            Text {
                id: notesText
                width: parent.width
                text: updates.notes
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                color: Theme.textDim
                font.pixelSize: Theme.fontBody
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.sp2
        PrimaryButton {
            visible: updates.configured && (root.st < root.stAvailable || root.st === root.stError)
            text: qsTr("Güncellemeleri denetle")
            icon: "refresh"
            variant: "secondary"
            busy: root.st === root.stChecking
            onClicked: updates.checkNow()
        }
        PrimaryButton {
            visible: root.st === root.stAvailable && updates.canInstall
            text: qsTr("İndir")
            onClicked: updates.download()
        }
        PrimaryButton {
            visible: root.st === root.stAvailable && !updates.canInstall && updates.pageUrl.toString() !== ""
            text: qsTr("Sürüm sayfasını aç")
            onClicked: Qt.openUrlExternally(updates.pageUrl)
        }
        PrimaryButton {
            visible: root.st === root.stReady
            text: qsTr("Güncelle ve yeniden başlat")
            onClicked: root.install()
        }
        PrimaryButton {
            visible: root.st === root.stDownloading || root.st === root.stVerifying
            text: qsTr("İptal")
            variant: "ghost"
            onClicked: updates.cancel()
        }
        Item { Layout.fillWidth: true }
        PrimaryButton {
            visible: root.offered && root.st !== root.stInstalling
            text: qsTr("Daha sonra")
            variant: "ghost"
            onClicked: { updates.dismiss(); root.later() }
        }
    }
}
