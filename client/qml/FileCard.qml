import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// File attachment in chat.
//  - Image / GIF: thumbnail from the cache (GIF plays). Click opens from the cache; if not cached, first downloaded
//    into the cache from the server, then opened. "Save" saves where the user chooses.
//  - Other files: icon by type (zip, rar, pdf...) + save (asks where) / pause / resume / open.
Item {
    id: card
    property real fileId: 0
    property string fileName
    property real fileSize: 0
    property bool available: true
    property bool isImage: false
    property string author
    property real maxWidth: 440
    property bool deletable: false
    signal deleteRequested()

    readonly property int maxThumbW: Math.min(maxWidth, 360)
    readonly property int maxThumbH: 200

    readonly property var st: { app.transfers.revision; return app.transfers.fileState(fileId, fileName, fileSize) }
    readonly property int fs: st.state !== undefined ? st.state : -1    // -1 none, 0 queued, 1 active, 2 paused, 3 done, 4 error
    readonly property string localUrl: st.localPath !== undefined ? st.localPath : ""
    readonly property bool downloaded: localUrl !== "" && st.isPreview === false
    // was saved earlier but deleted from the computer: clicking the name downloads it again to the same place and opens
    readonly property bool missing: st.missing === true && fs !== 0 && fs !== 1 && fs !== 2
    readonly property bool openable: downloaded || missing
    readonly property bool animated: /\.(gif|webp)$/i.test(fileName)
    readonly property bool tooBigForPreview: fileSize > 30 * 1024 * 1024
    readonly property bool imageMode: isImage && available && !tooBigForPreview && st.previewFailed !== true
    property bool pendingOpen: false     // clicked, the viewer will open once it is in the cache
    onLocalUrlChanged: if (pendingOpen && localUrl !== "") { pendingOpen = false; openViewer() }

    implicitWidth: imageMode ? thumb.width : Math.min(maxWidth, 440)
    implicitHeight: imageMode ? thumb.height : fileBox.height

    Component.onCompleted: if (imageMode && localUrl === "") app.transfers.ensurePreview(fileId, fileName, fileSize)

    function openViewer() {
        if (card.localUrl !== "") {
            window.openImage(card.localUrl, card.fileId, card.fileName, card.fileSize, card.author)
        } else if (card.isImage && card.available) {
            // not cached: download from the server into the cache, open when done
            card.pendingOpen = true
            app.transfers.ensurePreview(card.fileId, card.fileName, card.fileSize, true)
        }
    }
    function download() { window.saveFile(card.fileId, card.fileName, card.fileSize) }
    function openLocal() { app.transfers.openOrFetch(card.fileId, card.fileName, card.fileSize) }
    function redownload() { app.transfers.redownload(card.fileId, card.fileName, card.fileSize) }
    function showLocal() { app.transfers.showInFolder(card.fileId, card.fileName, card.fileSize) }

    // ============================================================ IMAGE
    Rectangle {
        id: thumb
        visible: card.imageMode
        readonly property Item img: imgLoader.item
        readonly property bool ready: img !== null && img.status === Image.Ready && img.implicitWidth > 0
        readonly property real s: ready ? Math.min(card.maxThumbW / img.implicitWidth, card.maxThumbH / img.implicitHeight, 1) : 1
        width: ready ? Math.max(48, Math.round(img.implicitWidth * s)) : Math.min(260, card.maxThumbW)
        height: ready ? Math.max(40, Math.round(img.implicitHeight * s)) : 150
        radius: 10
        color: Theme.bg3
        clip: true
        border.width: ready ? 0 : 1
        border.color: Theme.border

        Loader {
            id: imgLoader
            anchors.fill: parent
            active: card.imageMode && card.localUrl !== ""
            sourceComponent: card.animated ? animThumb : stillThumb
        }

        // loading
        Column {
            anchors.centerIn: parent
            spacing: 8
            visible: !thumb.ready
            FileIcon { anchors.horizontalCenter: parent.horizontalCenter; fileName: card.fileName; width: 30; height: 36; opacity: 0.8 }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: card.st.previewing ? qsTr("Yükleniyor %1%").arg(Math.round((card.st.previewProgress || 0) * 100))
                                         : app.transfers.formatSize(card.fileSize)
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
            }
        }

        // thin frame (over the image)
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: "transparent"
            border.width: 1
            border.color: thumbHover.hovered ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(1, 1, 1, 0.06)
        }

        HoverHandler { id: thumbHover }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: thumb.ready ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: (m) => {
                if (m.button === Qt.RightButton) imgMenu.popup()
                else card.openViewer()
            }
        }

        // GIF rozeti
        Rectangle {
            visible: card.animated && thumb.ready
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: 8
            width: gifTxt.implicitWidth + 10
            height: 18
            radius: 4
            color: Qt.rgba(0, 0, 0, 0.6)
            Text { id: gifTxt; anchors.centerIn: parent; text: "GIF"; color: Theme.textOnColor; font.pixelSize: Theme.fontTiny; font.weight: Font.Black }
        }

        // corner buttons
        Row {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 8
            spacing: 6
            opacity: thumbHover.hovered && thumb.ready ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
            CornerButton { icon: "maximize"; tooltip: qsTr("İncele"); onClicked: card.openViewer() }
            CornerButton {
                visible: !card.missing
                icon: card.downloaded ? "folder" : "download"
                tooltip: card.downloaded ? qsTr("Klasörde göster") : qsTr("Kaydet…")
                onClicked: card.downloaded ? card.showLocal() : card.download()
            }
            CornerButton {
                visible: card.openable
                icon: "refresh"
                tooltip: card.missing ? qsTr("Silinmiş — aynı yere yeniden indir") : qsTr("Yeniden indir")
                onClicked: card.redownload()
            }
        }

        // bottom info strip
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 28
            opacity: thumbHover.hovered && thumb.ready && thumb.height > 90 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
            gradient: Gradient {
                GradientStop { position: 0; color: "transparent" }
                GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.7) }
            }
            Text {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 8
                anchors.bottomMargin: 6
                text: typography.fileLabel(card.fileName) + "  ·  " + app.transfers.formatSize(card.fileSize)
                color: Theme.textOnColor
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideMiddle
            }
        }
    }

    Component {
        id: stillThumb
        Image {
            source: card.localUrl
            asynchronous: true
            smooth: true
            mipmap: true
            autoTransform: true
            fillMode: Image.PreserveAspectCrop
            // thumbnail memory: decode only at the displayed size
            sourceSize.width: 720
        }
    }
    Component {
        id: animThumb
        AnimatedImage {
            source: card.localUrl
            asynchronous: true
            smooth: true
            fillMode: Image.PreserveAspectCrop
            // play only while visible and the window is not being dragged
            playing: card.visible && !frame.moving && Qt.application.state === Qt.ApplicationActive
        }
    }

    AppMenu {
        id: imgMenu
        AppMenuItem { text: qsTr("İncele"); iconName: "maximize"; enabled: thumb.ready; onTriggered: card.openViewer() }
        AppMenuItem { text: qsTr("Farklı kaydet…"); iconName: "download"; onTriggered: card.download() }
        AppMenuItem { visible: card.downloaded; text: qsTr("Klasörde göster"); iconName: "folder"; onTriggered: card.showLocal() }
        AppMenuItem { visible: card.openable; text: qsTr("Yeniden indir"); iconName: "refresh"; onTriggered: card.redownload() }
        AppMenuItem { text: qsTr("Panoya kopyala"); iconName: "copy"; enabled: thumb.ready; onTriggered: app.copyImageToClipboard(card.localUrl) }
        AppMenuItem { text: qsTr("Varsayılan uygulamada aç"); iconName: "external"; enabled: card.localUrl !== ""; onTriggered: app.transfers.openLocalPath(card.localUrl) }
        AppMenuItem { visible: card.deletable; text: qsTr("Mesajı sil"); iconName: "trash"; danger: true; onTriggered: card.deleteRequested() }
    }

    // ============================================================ DOSYA
    Rectangle {
        id: fileBox
        visible: !card.imageMode
        width: parent.width
        height: fileCol.implicitHeight + 20
        radius: 12
        color: fileHover.hovered ? Theme.bg4 : Theme.bg3
        border.width: 1
        border.color: Theme.border
        Behavior on color { ColorAnimation { duration: Theme.animFast } }
        HoverHandler { id: fileHover }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.RightButton
            onClicked: if (card.available || card.deletable) fileMenu.popup()
        }

        ColumnLayout {
            id: fileCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 10
            anchors.leftMargin: 12
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                FileIcon {
                    fileName: card.fileName
                    width: 36
                    height: 44
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 44
                    opacity: card.available ? 1 : 0.4
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3
                    Text {
                        Layout.fillWidth: true
                        text: typography.fileLabel(card.fileName)
                        textFormat: Text.PlainText
                        color: card.available ? (nameMa.containsMouse && card.openable ? Theme.accentText : Theme.text) : Theme.textMuted
                        font.pixelSize: Theme.fontBodyLg
                        font.weight: Font.DemiBold
                        font.underline: nameMa.containsMouse && card.openable
                        elide: Text.ElideMiddle
                        MouseArea {
                            id: nameMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: card.openable && card.available ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: if (card.openable && card.available) card.openLocal()
                            ToolTip.visible: containsMouse && card.openable && card.available
                            ToolTip.delay: Theme.tooltipDelay
                            ToolTip.text: card.missing ? qsTr("Bilgisayarda yok — aynı yere yeniden indirip aç") : qsTr("Aç")
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: text !== ""
                        color: card.fs === 4 ? Theme.danger : Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        elide: Text.ElideRight
                        text: !card.available ? qsTr("Sunucudan silinmiş (depolama kotası doldu)")
                             : card.fs === 1 ? qsTr("İndiriliyor %1%  ·  %2").arg(Math.round((card.st.progress || 0) * 100)).arg(app.transfers.formatSize(card.fileSize))
                             : card.fs === 0 ? qsTr("Sırada · %1").arg(app.transfers.formatSize(card.fileSize))
                             : card.fs === 2 ? qsTr("Duraklatıldı %1%").arg(Math.round((card.st.progress || 0) * 100))
                             : card.fs === 4 ? (card.st.error || qsTr("Hata"))
                             : card.st.previewing ? qsTr("Açılıyor %1%").arg(Math.round((card.st.previewProgress || 0) * 100))
                             : card.downloaded ? qsTr("%1 · indirildi").arg(app.transfers.formatSize(card.fileSize))
                             : card.missing ? qsTr("%1 · bilgisayardan silinmiş, yeniden indirebilirsin").arg(app.transfers.formatSize(card.fileSize))
                             : app.transfers.formatSize(card.fileSize)
                    }
                }

                IconButton {
                    // large images: download into the cache and open in the viewer
                    visible: card.isImage && card.available && !card.imageMode && card.fs !== 1 && card.fs !== 0
                    icon: "maximize"
                    tooltip: qsTr("İncele")
                    onClicked: card.openViewer()
                }
                IconButton {
                    visible: card.available && card.fs !== 1 && card.fs !== 0 && card.fs !== 2 && card.fs !== 4 && !card.openable
                    icon: "download"
                    tooltip: qsTr("Kaydet… (konumu sen seçersin)")
                    onClicked: card.download()
                }
                IconButton {
                    visible: card.fs === 1 || card.fs === 0
                    icon: "pause"
                    tooltip: qsTr("Duraklat")
                    onClicked: app.transfers.pause(card.st.id)
                }
                IconButton {
                    visible: card.fs === 2 || card.fs === 4
                    icon: "play"
                    tooltip: qsTr("Devam et")
                    onClicked: app.transfers.resume(card.st.id)
                }
                IconButton {
                    visible: card.downloaded && card.fs === 3
                    icon: "folder"
                    tooltip: qsTr("Klasörde göster")
                    onClicked: card.showLocal()
                }
                IconButton {
                    // downloaded, or deleted after download: download again to the same place
                    visible: card.available && card.openable && card.fs !== 0 && card.fs !== 1 && card.fs !== 2
                    icon: "refresh"
                    iconColor: card.missing ? Theme.accentText : (hovered ? Theme.text : Theme.textDim)
                    tooltip: card.missing ? qsTr("Silinmiş — aynı yere yeniden indir") : qsTr("Yeniden indir")
                    onClicked: card.redownload()
                }
            }

            Rectangle {
                visible: card.fs === 1 || card.fs === 2
                Layout.fillWidth: true
                Layout.preferredHeight: 4
                radius: 2
                color: Theme.bg0
                Rectangle {
                    width: parent.width * (card.st.progress || 0)
                    height: parent.height
                    radius: 2
                    color: card.fs === 2 ? Theme.warning : Theme.accent
                    Behavior on width { NumberAnimation { duration: 200 } }
                }
            }
        }
    }

    AppMenu {
        id: fileMenu
        AppMenuItem { visible: card.openable; text: qsTr("Aç"); iconName: "external"; onTriggered: card.openLocal() }
        AppMenuItem { visible: card.available && card.openable; text: qsTr("Yeniden indir"); iconName: "refresh"; onTriggered: card.redownload() }
        AppMenuItem { visible: card.available; text: card.downloaded ? qsTr("Farklı kaydet…") : qsTr("Kaydet…"); iconName: "download"; onTriggered: card.download() }
        AppMenuItem { visible: card.isImage && card.available; text: qsTr("İncele"); iconName: "maximize"; onTriggered: card.openViewer() }
        AppMenuItem { visible: card.downloaded; text: qsTr("Klasörde göster"); iconName: "folder"; onTriggered: card.showLocal() }
        AppMenuItem { visible: card.deletable; text: qsTr("Mesajı sil"); iconName: "trash"; danger: true; onTriggered: card.deleteRequested() }
    }

    component CornerButton: Rectangle {
        id: cb
        property string icon
        property string tooltip
        signal clicked()
        width: 30
        height: 30
        radius: 8
        color: cbMa.pressed ? Qt.rgba(0, 0, 0, 0.85) : cbMa.containsMouse ? Qt.rgba(0.1, 0.1, 0.14, 0.92) : Qt.rgba(0, 0, 0, 0.62)
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.12)
        Icon { anchors.centerIn: parent; name: cb.icon; size: 15; color: Theme.textOnColor }
        MouseArea { id: cbMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: cb.clicked() }
        ToolTip.visible: cbMa.containsMouse
        ToolTip.text: cb.tooltip
        ToolTip.delay: Theme.tooltipDelay
    }
}
