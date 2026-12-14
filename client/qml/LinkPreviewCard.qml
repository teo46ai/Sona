import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Chat link preview card. Data comes from the `linkPreviews` service (platform allowlist, client side).
// Texts are Text.PlainText: content from the site is never interpreted as HTML/QML. No autoplay.
// Layout (15.2.1): the card is a NATURAL child of the message column; its height always comes from its content (no
// positioning/overlapping). A short fixed skeleton while loading; space reserved by aspect ratio once an image is known.
// 15.2.2: horizontal layout in wide space (thumbnail left, text right; at most 640 px), vertical when narrow; compact without image.
// A click opens only the original link in the message that passed the policy check (card.url) — no link from the site is opened.
// No network request starts HERE: preview() is read only; the chat view makes requests for visible lines (ChatView).
// The image comes only through image://linkpreview (verified cache); QML goes to no external address.
Item {
    id: card
    property string url
    property real maxWidth: 440
    // revision updates are merged per event loop turn; only created cards are re-evaluated
    readonly property var d: { linkPreviews.revision; return linkPreviews.preview(url) }
    readonly property string st: d.state !== undefined ? d.state : "none"
    readonly property bool loading: st === "loading" || st === "idle"
    readonly property bool imgBroken: img.status === Image.Error
    readonly property bool imageReady: img.status === Image.Ready   // regression measurement
    readonly property bool hasImage: !loading && !imgBroken && d.image !== undefined && d.image !== ""
    readonly property bool imageSlot: !loading && !imgBroken && (hasImage || d.imagePending === true)
    // aspect: real if known, else 16:9; very tall images are limited
    readonly property real aspect: (d.imageW > 0 && d.imageH > 0) ? Math.min(1.25, d.imageH / d.imageW) : 9 / 16
    readonly property bool isVideo: d.kind === "video" || d.kind === "shorts"
    // wide layout: if there is room and an image
    readonly property bool wide: maxWidth >= 520 && imageSlot
    readonly property real contentW: box.width - 32
    readonly property real thumbW: wide ? Math.round(Math.min(260, Math.max(180, contentW * 0.4))) : contentW
    readonly property real thumbH: imageSlot ? Math.round(thumbW * (wide ? Math.min(card.aspect, 1.0) : card.aspect)) : 0
    readonly property bool hovered: ma.containsMouse || xMa.containsMouse
    readonly property bool clickable: !loading
    readonly property bool pointerCursor: ma.enabled && ma.cursorShape === Qt.PointingHandCursor   // test report   // regression measurement: cursor/click only on a loaded card

    function platformIcon(p) {
        return p === "youtube" || p === "twitch" ? "play" : p === "steam" ? "gamepad" : p === "spotify" ? "music"
             : p === "wikipedia" ? "book" : p === "github" ? "code" : "globe"
    }
    function open() { if (card.url !== "") Qt.openUrlExternally(card.url) }

    visible: st !== "none"
    width: Math.min(maxWidth, wide ? 640 : imageSlot ? 440 : 520)
    implicitWidth: width
    implicitHeight: visible ? box.height : 0
    height: implicitHeight

    Rectangle {
        id: box
        width: parent.width
        height: (card.wide ? Math.max(textCol.implicitHeight, thumb.height)
                           : textCol.implicitHeight + (card.imageSlot ? thumb.height + 10 : 0)) + 24
        radius: Theme.radiusMd
        color: ma.pressed ? Theme.bg3 : Theme.bg2
        border.width: 1
        border.color: card.hovered && card.clickable ? Theme.cardBorderHover : Theme.cardBorder

        Rectangle {   // slight tint on hover (no animation/timer)
            anchors.fill: parent
            radius: parent.radius
            color: Theme.hoverTint
            visible: card.hovered && card.clickable && !ma.pressed
        }
        Rectangle {   // left accent line
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: 4
            radius: 2
            color: card.loading ? Theme.border : Theme.accent
        }

        // thumbnail: left in wide layout, under the text in narrow
        Item {
            id: thumb
            visible: card.imageSlot
            x: 16
            y: card.wide ? 12 : textCol.y + textCol.implicitHeight + 10
            width: card.thumbW
            height: visible ? card.thumbH : 0
            Rectangle { anchors.fill: parent; radius: Theme.radius; color: Theme.bg3; visible: img.status !== Image.Ready }
            Image {
                id: img
                anchors.fill: parent
                source: (!card.loading && card.d.image !== undefined) ? card.d.image : ""   // not bound to hasImage (to avoid a loop)
                asynchronous: true
                cache: false            // single copy: the decoded image is in the service's 24 MB store
                fillMode: Image.PreserveAspectCrop
                sourceSize.width: 640   // the cached thumbnail is already ≤640 px; a wide card does not download a bigger one
                smooth: true
                visible: status === Image.Ready
            }
            Rectangle {   // video indicator (does not play; only opens the link)
                visible: card.isVideo && img.status === Image.Ready
                anchors.centerIn: parent
                width: 40; height: 40; radius: 20
                color: Qt.rgba(0, 0, 0, 0.55)
                Icon { anchors.centerIn: parent; anchors.horizontalCenterOffset: 2; name: "play"; size: 16; color: "#ffffff" }
            }
        }

        ColumnLayout {
            id: textCol
            x: card.wide ? 16 + card.thumbW + 14 : 16
            y: 12
            width: card.wide ? card.contentW - card.thumbW - 14 : card.contentW
            spacing: 4

            RowLayout {   // platform + site + external link icon
                Layout.fillWidth: true
                spacing: 6
                Icon { visible: !card.loading; name: card.platformIcon(card.d.platform || ""); size: 13; color: Theme.textMuted }
                Text {
                    Layout.fillWidth: true
                    text: card.loading ? qsTr("Önizleme yükleniyor…") : (card.d.site || "")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                }
                Icon {
                    visible: !card.loading
                    Layout.rightMargin: 22   // room for the hide button
                    name: "external"; size: 13
                    color: card.hovered ? Theme.textDim : Theme.textMuted
                }
            }
            Text {
                visible: !card.loading && text !== ""
                Layout.fillWidth: true
                text: card.d.title || ""
                color: Theme.accentText
                font.pixelSize: Theme.fontBodyLg
                font.weight: Font.DemiBold
                font.underline: card.hovered
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
            Text {
                visible: !card.loading && text !== ""
                Layout.fillWidth: true
                text: card.d.subtitle || ""
                color: Theme.textDim
                font.pixelSize: Theme.fontCaption
                textFormat: Text.PlainText
                elide: Text.ElideRight
            }
            Text {
                visible: !card.loading && text !== ""
                Layout.fillWidth: true
                text: card.d.description || ""
                color: Theme.textDim
                font.pixelSize: Theme.fontCaption
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: card.wide ? 4 : 3
                elide: Text.ElideRight
            }
            RowLayout {   // fiyat / indirim (Steam, ilan)
                visible: !card.loading && ((card.d.price || "") !== "" || (card.d.badge || "") !== "")
                spacing: 8
                Rectangle {
                    visible: (card.d.badge || "") !== ""
                    radius: Theme.radiusSm
                    color: Theme.success
                    implicitWidth: badgeText.implicitWidth + 12
                    implicitHeight: badgeText.implicitHeight + 6
                    Text { id: badgeText; anchors.centerIn: parent; text: card.d.badge || ""; color: Theme.textOnColor; font.pixelSize: Theme.fontCaption; font.weight: Font.Bold; textFormat: Text.PlainText }
                }
                Text {
                    text: card.d.price || ""
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    textFormat: Text.PlainText
                }
            }
            // skeleton: short fixed height while loading
            Rectangle {
                visible: card.loading
                Layout.fillWidth: true
                Layout.preferredHeight: 18
                radius: Theme.radius
                color: Theme.bg3
            }
        }

        // Clickable surface: left click only (right click goes to the message menu). Card text is not selectable (Text).
        MouseArea {
            id: ma
            anchors.fill: parent
            z: 1
            enabled: card.clickable
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.PointingHandCursor
            onClicked: card.open()
            ToolTip.visible: containsMouse && card.clickable
            ToolTip.delay: 900
            ToolTip.text: typography.ltr(card.url)
        }

        // hide the card
        Rectangle {
            z: 2
            visible: card.hovered && !card.loading
            anchors { top: parent.top; right: parent.right; margins: 6 }
            width: 22; height: 22; radius: 11
            color: Qt.rgba(0, 0, 0, 0.5)
            Text { anchors.centerIn: parent; text: "✕"; color: "#ffffff"; font.pixelSize: 11 }
            MouseArea {   // on top: consumes the click, the card's "open link" click does not fire
                id: xMa
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: linkPreviews.hide(card.url)
            }
            ToolTip.visible: xMa.containsMouse
            ToolTip.text: qsTr("Önizlemeyi gizle")
            ToolTip.delay: 400
        }
    }
}
