import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Full window image viewer: zoom with wheel, drag, double click 1:1 / fit.
// Download at top right; also from the context menu. Esc or clicking empty space closes.
Popup {
    id: viewer
    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width : 800
    height: parent ? parent.height : 600
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property string source
    property real fileId: 0
    property string fileName
    property real fileSize: 0
    property string author
    readonly property bool animated: fileName.toLowerCase().endsWith(".gif") || fileName.toLowerCase().endsWith(".webp")
    readonly property var st: { app.transfers.revision; return fileId > 0 ? app.transfers.fileState(fileId, fileName, fileSize) : ({}) }
    readonly property bool downloaded: st.state === 3 && st.isPreview === false

    // image state
    property real zoom: 1
    property real fitZoom: 1
    readonly property int topReserve: 72      // top bar
    readonly property int bottomReserve: 80   // zoom bar
    readonly property Item img: loader.item
    readonly property real natW: img && img.implicitWidth > 0 ? img.implicitWidth : 1
    readonly property real natH: img && img.implicitHeight > 0 ? img.implicitHeight : 1
    readonly property bool ready: img !== null && img.status === Image.Ready

    function show(src, id, name, size, who) {
        source = src
        fileId = id || 0
        fileName = name || ""
        fileSize = size || 0
        author = who || ""
        open()
    }

    function fit() {
        if (!ready) return
        fitZoom = Math.min(1, (area.width - 80) / natW, (area.height - topReserve - bottomReserve) / natH)
        setZoom(fitZoom, area.width / 2, area.height / 2, true)
    }
    function setZoom(z, px, py, center) {
        z = Math.max(Math.min(fitZoom, 0.05) * 0.5, Math.min(z, 12))
        if (center) {
            stage.width = natW * z
            stage.height = natH * z
            stage.x = (area.width - stage.width) / 2
            stage.y = topReserve + (area.height - topReserve - bottomReserve - stage.height) / 2
        } else {
            // keep the point under the cursor in place
            const k = z / zoom
            stage.x = px - (px - stage.x) * k
            stage.y = py - (py - stage.y) * k
            stage.width = natW * z
            stage.height = natH * z
        }
        zoom = z
    }
    function download() {
        if (fileId > 0) window.saveFile(fileId, fileName, fileSize)
    }
    function showLocal() { app.transfers.showInFolder(fileId, fileName, fileSize) }

    onReadyChanged: if (ready) fit()
    onClosed: { source = ""; zoom = 1 }

    Overlay.modal: Rectangle { color: Qt.rgba(0.01, 0.012, 0.02, 0.92) }
    background: Item {}
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } }

    contentItem: Item {
        Item {
            id: area
            anchors.fill: parent
            clip: true
            onWidthChanged: Qt.callLater(viewer.fit)
            onHeightChanged: Qt.callLater(viewer.fit)

            // close on click in empty space
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                onClicked: viewer.close()
            }

            Item {
                id: stage
                Loader {
                    id: loader
                    anchors.fill: parent
                    active: viewer.visible && viewer.source !== ""
                    sourceComponent: viewer.animated ? animComp : stillComp
                }
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: drag.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    drag.target: stage
                    drag.threshold: 2
                    onClicked: (m) => { if (m.button === Qt.RightButton) ctx.popup() }
                    onDoubleClicked: (m) => {
                        if (Math.abs(viewer.zoom - 1) < 0.01) viewer.fit()
                        else viewer.setZoom(1, stage.x + m.x, stage.y + m.y, false)
                    }
                }
            }

            WheelHandler {
                target: null
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: (e) => {
                    const p = e.angleDelta.y !== 0 ? e.angleDelta.y : e.pixelDelta.y * 3
                    viewer.setZoom(viewer.zoom * Math.pow(1.0018, p), e.x, e.y, false)
                }
            }

            BusyIndicator {
                anchors.centerIn: parent
                width: 40; height: 40
                running: viewer.visible && !viewer.ready
                visible: running
            }
        }

        // ------------------------------------------------- top bar
        Rectangle {
            id: topBar
            anchors.left: parent.left
            anchors.right: parent.right
            height: 64
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.72) }
                GradientStop { position: 1; color: "transparent" }
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 14
                anchors.bottomMargin: 10
                spacing: 6
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        Layout.fillWidth: true
                        text: typography.fileLabel(viewer.fileName)
                        textFormat: Text.PlainText
                        color: Theme.textOnColor
                        font.pixelSize: Theme.fontBodyLg
                        font.weight: Font.DemiBold
                        elide: Text.ElideMiddle
                    }
                    Text {
                        text: [viewer.author, viewer.fileSize > 0 ? app.transfers.formatSize(viewer.fileSize) : "",
                               viewer.ready ? Math.round(viewer.natW) + " × " + Math.round(viewer.natH) : ""].filter(s => s !== "").join("  ·  ")
                        color: Qt.rgba(1, 1, 1, 0.6)
                        font.pixelSize: Theme.fontCaption
                    }
                }
                ViewerButton { icon: "copy"; tooltip: qsTr("Panoya kopyala"); onClicked: app.copyImageToClipboard(viewer.source) }
                ViewerButton { icon: "external"; tooltip: qsTr("Varsayılan uygulamada aç"); onClicked: Qt.openUrlExternally(viewer.source) }
                ViewerButton {
                    visible: viewer.downloaded
                    icon: "folder"
                    tooltip: qsTr("Klasörde göster")
                    onClicked: viewer.showLocal()
                }
                // prominent download button
                Rectangle {
                    visible: viewer.fileId > 0
                    Layout.preferredHeight: 36
                    Layout.preferredWidth: dlRow.implicitWidth + 26
                    Layout.leftMargin: 4
                    radius: 18
                    color: viewer.downloaded ? Qt.rgba(1, 1, 1, 0.12) : dlMa.containsMouse ? Theme.accentHover : Theme.accent
                    Row {
                        id: dlRow
                        anchors.centerIn: parent
                        spacing: 8
                        Icon { name: viewer.downloaded ? "check" : "download"; size: 16; color: Theme.textOnColor; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            text: viewer.downloaded ? qsTr("Kaydedildi") : qsTr("Kaydet")
                            color: Theme.textOnColor
                            font.pixelSize: Theme.fontBody
                            font.weight: Font.DemiBold
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                    MouseArea {
                        id: dlMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: viewer.downloaded ? viewer.showLocal() : viewer.download()
                    }
                }
                Item { Layout.preferredWidth: 6 }
                ViewerButton { icon: "x"; tooltip: qsTr("Kapat (Esc)"); onClicked: viewer.close() }
            }
        }

        // ------------------------------------------ bottom: zoom
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 22
            height: 40
            width: zoomRow.implicitWidth + 16
            radius: 20
            color: Qt.rgba(0, 0, 0, 0.6)
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.08)
            Row {
                id: zoomRow
                anchors.centerIn: parent
                spacing: 2
                ViewerButton { icon: "minus"; tooltip: qsTr("Uzaklaştır"); onClicked: viewer.setZoom(viewer.zoom / 1.25, area.width / 2, area.height / 2, false) }
                Text {
                    width: 56
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignHCenter
                    text: Math.round(viewer.zoom * 100) + "%"
                    color: Theme.textOnColor
                    font.pixelSize: Theme.fontCaption
                    font.weight: Font.DemiBold
                }
                ViewerButton { icon: "plus"; tooltip: qsTr("Yakınlaştır"); onClicked: viewer.setZoom(viewer.zoom * 1.25, area.width / 2, area.height / 2, false) }
                Rectangle { width: 1; height: 20; color: Qt.rgba(1, 1, 1, 0.15); anchors.verticalCenter: parent.verticalCenter }
                ViewerButton { icon: "maximize"; tooltip: qsTr("Sığdır"); onClicked: viewer.fit() }
                ViewerButton { icon: "focus"; tooltip: qsTr("Gerçek boyut (1:1)"); onClicked: viewer.setZoom(1, area.width / 2, area.height / 2, true) }
            }
        }
    }

    AppMenu {
        id: ctx
        AppMenuItem { text: qsTr("Farklı kaydet…"); iconName: "download"; enabled: viewer.fileId > 0; onTriggered: viewer.download() }
        AppMenuItem { visible: viewer.downloaded; text: qsTr("Klasörde göster"); iconName: "folder"; onTriggered: viewer.showLocal() }
        AppMenuItem { text: qsTr("Panoya kopyala"); iconName: "copy"; onTriggered: app.copyImageToClipboard(viewer.source) }
        AppMenuItem { text: qsTr("Varsayılan uygulamada aç"); iconName: "external"; onTriggered: Qt.openUrlExternally(viewer.source) }
        AppMenuItem { text: qsTr("Sığdır"); iconName: "maximize"; onTriggered: viewer.fit() }
    }

    Component {
        id: stillComp
        Image {
            source: viewer.source
            asynchronous: true
            smooth: true
            mipmap: true
            autoTransform: true
            fillMode: Image.Stretch
        }
    }
    Component {
        id: animComp
        AnimatedImage {
            source: viewer.source
            asynchronous: true
            smooth: true
            playing: viewer.visible && !frame.moving
            fillMode: Image.Stretch
        }
    }

    component ViewerButton: Rectangle {
        id: vb
        property string icon
        property string tooltip
        signal clicked()
        width: 36
        height: 36
        radius: 18
        color: vbMa.pressed ? Qt.rgba(1, 1, 1, 0.22) : vbMa.containsMouse ? Qt.rgba(1, 1, 1, 0.12) : "transparent"
        Icon { anchors.centerIn: parent; name: vb.icon; size: 18; color: Theme.textOnColor }
        MouseArea { id: vbMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: vb.clicked() }
        ToolTip.visible: vbMa.containsMouse && vb.tooltip !== ""
        ToolTip.text: vb.tooltip
        ToolTip.delay: Theme.tooltipDelay
    }
}
