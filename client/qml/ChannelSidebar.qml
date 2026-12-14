import QtQuick
import QtQml
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    objectName: "channelSidebar"
    color: Theme.bg1
    // Layout report (15.2.2 regression test, TELSIZ_UI_BENCH geom:channelSidebar): rooms on top, DM section below,
    // does not overflow the window, does not overlap the user panel
    function geometryReport() {
        const l = channelList.mapToItem(root, 0, 0), d = dmSection.mapToItem(root, 0, 0), u = userPanel.mapToItem(root, 0, 0)
        return { height: Math.round(root.height), listY: Math.round(l.y), listH: Math.round(channelList.height),
                 listScrollable: channelList.contentHeight > channelList.height + 1, rooms: channelList.count,
                 dmVisible: dmSection.visible, dmY: Math.round(d.y), dmH: Math.round(dmSection.height),
                 dmCount: dmList.count, dmScrollable: dmList.interactive, userY: Math.round(u.y) }
    }
    // Collapsed sections (local setting ui/collapsed/*): collapsed rows are not created
    readonly property bool dmsCollapsed: appSettings.get(appSettings.revision, "ui/collapsed/dms") === true
                                         || appSettings.get(appSettings.revision, "ui/collapsed/dms") === "true"
    readonly property bool onlineCollapsed: appSettings.get(appSettings.revision, "ui/collapsed/online") === true
                                            || appSettings.get(appSettings.revision, "ui/collapsed/online") === "true"
    component SectionHeader: Item {
        id: sh
        property string text
        property bool collapsed: false
        property string iconName: ""      // no icon if empty
        property int badge: 0             // if >0 unread count on the right (visible when collapsed too)
        signal toggled()
        width: parent ? parent.width : 0
        height: 30
        Row {
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            Icon {
                name: "chevronDown"; size: 12
                color: shMa.containsMouse ? Theme.text : Theme.textMuted
                rotation: sh.collapsed ? -90 : 0
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                visible: sh.iconName !== ""
                name: sh.iconName; size: 13
                color: Theme.accent
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: sh.text
                color: shMa.containsMouse ? Theme.text : Theme.textMuted
                font.pixelSize: Theme.fontSmall
                font.weight: Font.Bold
                font.letterSpacing: 0.8
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        Rectangle {
            visible: sh.badge > 0
            anchors.right: parent.right; anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            implicitWidth: Math.max(18, shBadge.implicitWidth + 10); implicitHeight: 16; radius: 8
            color: Theme.danger
            Text { id: shBadge; anchors.centerIn: parent; text: sh.badge > 99 ? "99+" : sh.badge; color: Theme.textOnColor; font.pixelSize: 10; font.weight: Font.Bold }
        }
        MouseArea {
            id: shMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: sh.toggled()
        }
        // keyboard: focus with Tab, Enter/Space collapses-expands
        activeFocusOnTab: true
        Keys.onSpacePressed: sh.toggled()
        Keys.onReturnPressed: sh.toggled()
        Rectangle { anchors.fill: parent; color: "transparent"; border.width: sh.activeFocus ? 2 : 0; border.color: Theme.focusRing; radius: Theme.radius }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ------------------------------------------------ server header
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            color: headMa.containsMouse ? Theme.bg2 : "transparent"
            Behavior on color { ColorAnimation { duration: Theme.animFast } }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 10
                spacing: 10
                // server icon (changed in Settings > Servers)
                Item {
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 32
                    Rectangle {
                        anchors.fill: parent
                        visible: app.serverIcon === ""
                        radius: 9
                        gradient: Gradient {
                            GradientStop { position: 0; color: Theme.accentHover }
                            GradientStop { position: 1; color: Qt.darker(Theme.accent, 1.55) }
                        }
                        Text {
                            anchors.centerIn: parent
                            text: app.serverName.length ? typography.initial(app.serverName) : "S"
                            color: Theme.textOnColor
                            font.pixelSize: Theme.fontTitle
                            font.weight: Font.Black
                        }
                    }
                    Avatar {
                        anchors.fill: parent
                        visible: app.serverIcon !== ""
                        name: app.serverName
                        imageKey: "#sunucu"
                        desc: app.serverIcon
                        size: 32
                        square: true
                        showRing: false
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: app.serverName
                    color: Theme.text
                    font.pixelSize: Theme.fontTitle
                    font.weight: Font.Bold
                    elide: Text.ElideRight
                }
                Icon { name: "chevronDown"; size: 16; color: Theme.textDim; rotation: serverMenu.visible ? 180 : 0; Behavior on rotation { NumberAnimation { duration: Theme.animFast } } }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
            MouseArea {
                id: headMa
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: serverMenu.open()
                // how the server was verified: certificate or fingerprint (unencrypted warning with an old server)
                ToolTip.visible: containsMouse && app.trustSummary !== ""
                ToolTip.delay: 500
                ToolTip.text: app.trustSummary
            }

            AppMenu {
                id: serverMenu
                y: parent.height + 4
                x: 8
                width: parent.width - 16
                AppMenuItem { iconName: "plus"; text: qsTr("Oda oluştur"); onTriggered: window.createRoom() }
                AppMenuItem { iconName: "settings"; text: qsTr("Ayarlar"); onTriggered: window.openSettings(1) }
                // B6: one click switch to another saved server (password stored) — single connection architecture kept
                AppMenu {
                    id: switchMenu
                    title: qsTr("Sunucu değiştir")
                    enabled: switchInst.count > 0
                    Instantiator {
                        id: switchInst
                        model: {
                            const out = []
                            const l = appSettings.savedServers
                            for (let i = 0; i < l.length; ++i)
                                if (l[i].hasPassword && (l[i].host + ":" + l[i].port) !== app.serverAddress)
                                    out.push({ idx: i, name: l[i].name || l[i].host, user: l[i].username })
                            return out
                        }
                        delegate: AppMenuItem {
                            required property var modelData
                            iconName: "globe"
                            text: modelData.name + "  ·  " + modelData.user
                            onTriggered: {
                                const i = modelData.idx
                                app.disconnectFromServer()
                                Qt.callLater(() => app.connectSaved(i))
                            }
                        }
                        onObjectAdded: (i, o) => switchMenu.insertItem(i, o)
                        onObjectRemoved: (i, o) => switchMenu.removeItem(o)
                    }
                }
                MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.border } }
                AppMenuItem { iconName: "logout"; text: qsTr("Bağlantıyı kes"); danger: true; onTriggered: app.disconnectFromServer() }
            }
        }

        // ---------------------------------------------------- odalar
        ListView {
            id: channelList
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 120   // rooms stay visible even if the DM section grows
            clip: true
            model: app.channels
            spacing: 2
            topMargin: 10
            bottomMargin: 10
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ThinScrollBar {}

            header: Item {
                width: channelList.width
                height: 30
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 16
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("ODALAR")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.Bold
                    font.letterSpacing: 0.8
                }
                IconButton {
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24; height: 24
                    icon: "plus"
                    iconSize: 15
                    tooltip: qsTr("Oda oluştur")
                    onClicked: window.createRoom()
                }
            }

            delegate: Column {
                id: chDelegate
                width: channelList.width
                readonly property bool isCurrent: app.currentDm === "" && app.currentChannelId === model.channelId
                readonly property bool isVoice: app.voiceChannelId === model.channelId
                property var roomUsers: model.users
                spacing: 1

                Rectangle {
                    x: 8
                    width: parent.width - 16
                    height: 36
                    radius: 8
                    color: chDelegate.isCurrent ? Theme.bg4 : chMa.containsMouse ? Theme.bg3 : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }

                    Rectangle {
                        visible: model.unread > 0 && !chDelegate.isCurrent
                        width: 4; height: 8; radius: 2
                        x: -6
                        anchors.verticalCenter: parent.verticalCenter
                        color: Theme.text
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 6
                        spacing: 8
                        // room icon (green when in voice) — small speaker badge while in voice
                        Item {
                            implicitWidth: 18
                            implicitHeight: 18
                            RoomIcon {
                                anchors.centerIn: parent
                                icon: model.icon
                                size: 17
                                color: chDelegate.isVoice ? Theme.success
                                     : model.nameColor !== "" ? Theme.readable(model.nameColor, Theme.bg1)
                                     : chDelegate.isCurrent ? Theme.text : Theme.textMuted
                            }
                            Rectangle {
                                visible: chDelegate.isVoice && model.icon !== ""
                                width: 11; height: 11; radius: 5.5
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.margins: -3
                                color: Theme.success
                                border.width: 2
                                border.color: Theme.bg1
                                Icon { anchors.centerIn: parent; name: "volume"; size: 6; strokeWidth: 3; color: Theme.textOnColor }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: model.name
                            color: model.nameColor !== "" ? Theme.readable(model.nameColor, Theme.bg1)
                                 : chDelegate.isCurrent || model.unread > 0 ? Theme.text : Theme.textDim
                            font.pixelSize: Theme.fontBodyLg
                            font.weight: chDelegate.isCurrent || model.unread > 0 ? Font.DemiBold : Font.Medium
                            elide: Text.ElideRight
                        }
                        Rectangle {
                            visible: model.unread > 0 && !chDelegate.isCurrent
                            implicitWidth: Math.max(20, unreadTxt.implicitWidth + 10)
                            implicitHeight: 18
                            radius: 9
                            // unread: neutral pill; red "@N" if someone mentioned me
                            color: model.mentions > 0 ? Theme.mentionBadge : Theme.unreadBadge
                            Text {
                                id: unreadTxt
                                anchors.centerIn: parent
                                text: model.mentions > 0 ? "@" + (model.mentions > 99 ? "99+" : model.mentions)
                                                         : model.unread > 99 ? "99+" : model.unread
                                color: model.mentions > 0 ? Theme.textOnColor : Theme.unreadBadgeText
                                font.pixelSize: Theme.fontTiny
                                font.weight: Font.Bold
                            }
                        }
                        Text {
                            visible: model.userCount > 0 && !chMa.containsMouse
                            text: model.userCount
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontSmall
                        }
                        // join / leave
                        IconButton {
                            visible: chMa.containsMouse || hovered
                            width: 26; height: 26
                            icon: chDelegate.isVoice ? "phoneDown" : "volume"
                            iconSize: 15
                            iconColor: chDelegate.isVoice ? Theme.danger : Theme.success
                            tooltip: chDelegate.isVoice ? qsTr("Sesten ayrıl") : qsTr("Ses odasına katıl")
                            onClicked: chDelegate.isVoice ? app.leaveVoice() : app.joinVoice(model.channelId)
                        }
                    }

                    MouseArea {
                        id: chMa
                        anchors.fill: parent
                        z: -1
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: Qt.PointingHandCursor
                        onClicked: (m) => {
                            if (m.button === Qt.RightButton) {
                                roomMenu.openFor(model.channelId, model.name, model.nameColor, model.icon, chDelegate.isVoice)
                            } else {
                                app.selectChannel(model.channelId)
                            }
                        }
                        onDoubleClicked: app.joinVoice(model.channelId)
                    }
                }

                // people in the room
                Repeater {
                    model: chDelegate.roomUsers
                    delegate: UserRow {
                        x: 26
                        width: chDelegate.width - 34
                        user: modelData
                        compact: true
                    }
                }
                Item { width: 1; height: chDelegate.roomUsers.length > 0 ? 4 : 0 }
            }

            footer: Column {
                width: channelList.width
                topPadding: 14
                spacing: 2

                // ----------------------------- online (not in voice)
                Item { width: 1; height: 6; visible: app.idleUsers.length > 0 }
                SectionHeader {
                    visible: app.idleUsers.length > 0
                    text: qsTr("ÇEVRİMİÇİ — %1").arg(app.idleUserModel.count)
                    collapsed: root.onlineCollapsed
                    onToggled: appSettings.setValue("ui/collapsed/online", !root.onlineCollapsed)
                }
                Repeater {
                    model: root.onlineCollapsed ? null : app.idleUserModel   // targeted update: an unchanged user row is not recreated
                    delegate: UserRow {
                        x: 8
                        width: channelList.width - 16
                        user: modelData
                    }
                }
            }
        }
        FadeEdges { parent: channelList; anchors.fill: parent; target: channelList; color: Theme.bg1; size: 18 }

        // --------------------------------------------- private messages (15.2.2: bottom of the sidebar, separate section)
        // Rooms are on top and fill the remaining space; with few rooms the DM section naturally sits at the bottom. The DM section is as
        // tall as its content but no more than ~40% of the sidebar (the rest scrolls inside); at least ~3 room rows stay visible.
        Rectangle {
            id: dmSection
            readonly property real headerH: 30
            readonly property real rowH: Theme.compact ? 38 : 44
            readonly property real wanted: headerH + (root.dmsCollapsed ? 0 : dmList.contentHeight + 6) + 6
            readonly property real maxH: Math.max(headerH + rowH + 12, root.height * 0.4)
            visible: app.dmConversations.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Layout.rightMargin: 4
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            Layout.preferredHeight: visible ? Math.min(wanted, maxH) : 0
            Layout.minimumHeight: visible ? Math.min(wanted, headerH + rowH + 12) : 0
            radius: Theme.radius
            color: Theme.accentSoft   // separate, slightly highlighted group: easy to tell from the room/channel list

            SectionHeader {
                id: dmHeader
                x: 0; y: 3
                width: parent.width
                text: qsTr("ÖZEL MESAJLAR")
                iconName: "message"
                badge: root.dmsCollapsed ? app.dmUnreadTotal : 0
                collapsed: root.dmsCollapsed
                onToggled: appSettings.setValue("ui/collapsed/dms", !root.dmsCollapsed)
            }
            ListView {
                id: dmList
                anchors { left: parent.left; right: parent.right; top: dmHeader.bottom; bottom: parent.bottom; bottomMargin: 3 }
                visible: !root.dmsCollapsed
                clip: true
                interactive: contentHeight > height
                boundsBehavior: Flickable.StopAtBounds
                spacing: 0
                model: root.dmsCollapsed ? [] : app.dmConversations   // collapsed rows are not created
                ScrollBar.vertical: ThinScrollBar {}
                delegate: Rectangle {
                    id: dmRow
                    x: 4
                    width: dmList.width - 8
                    height: Theme.compact ? 38 : 44
                    radius: 8
                    color: modelData.active ? Theme.bg4 : dmMa.containsMouse ? Theme.bg3 : "transparent"
                    Rectangle {   // etkin sohbet vurgusu
                        visible: modelData.active
                        width: 3; height: parent.height - 14; radius: 1.5
                        anchors.verticalCenter: parent.verticalCenter
                        color: Theme.accent
                    }
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 10
                        Item {
                            Layout.preferredWidth: 30
                            Layout.preferredHeight: 30
                            Avatar { anchors.fill: parent; name: modelData.name; desc: modelData.avatar; size: 30 }
                            Rectangle {
                                width: 12; height: 12; radius: 6
                                anchors.right: parent.right; anchors.bottom: parent.bottom
                                anchors.margins: -2
                                color: Theme.bg1
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 8; height: 8; radius: 4
                                    color: modelData.online ? Theme.success : Theme.textMuted
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.name
                            color: modelData.active || modelData.unread > 0 ? Theme.text : Theme.textDim
                            font.pixelSize: Theme.fontTitle
                            font.weight: modelData.unread > 0 || modelData.active ? Font.DemiBold : Font.Medium
                            elide: Text.ElideRight
                            opacity: modelData.online ? 1 : 0.7
                        }
                        Rectangle {
                            visible: modelData.unread > 0 && !modelData.active
                            implicitWidth: Math.max(20, dmUnread.implicitWidth + 10)
                            implicitHeight: 18
                            radius: 9
                            color: Theme.danger
                            Text { id: dmUnread; anchors.centerIn: parent; text: modelData.unread > 99 ? "99+" : modelData.unread; color: Theme.textOnColor; font.pixelSize: Theme.fontTiny; font.weight: Font.Bold }
                        }
                    }
                    MouseArea {
                        id: dmMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: (m) => {
                            if (m.button === Qt.RightButton) dmMenu.openFor(modelData.name)
                            else app.openDm(modelData.name)
                        }
                    }
                }
            }
        }

        // --------------------------------------------- voice connection panel
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: app.voiceChannelId !== 0 ? voiceCol.implicitHeight + 20 : 0
            visible: Layout.preferredHeight > 0
            clip: true
            color: Theme.bg0
            Behavior on Layout.preferredHeight { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
            Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.border }

            ColumnLayout {
                id: voiceCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 10
                spacing: 8

                // A11: thin row if the room has an activity ("Join" if you have not)
                Rectangle {
                    visible: app.activities.active
                    Layout.fillWidth: true
                    implicitHeight: 28
                    radius: Theme.radius
                    color: actLineMa.containsMouse ? Qt.lighter(Theme.accentSoft, 1.15) : Theme.accentSoft
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 6
                        Icon { name: "gamepad"; size: 14; color: Theme.accentText }
                        Text {
                            Layout.fillWidth: true
                            text: app.activities.name
                            color: Theme.text
                            font.pixelSize: Theme.fontSmall
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            text: app.activities.joined ? qsTr("katıldın") : qsTr("Katıl")
                            color: Theme.accentText
                            font.pixelSize: Theme.fontSmall
                            font.weight: Font.Bold
                        }
                    }
                    MouseArea {
                        id: actLineMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: window.openActivities()
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Icon {
                        name: "signal"
                        size: 18
                        strokeWidth: 2.5
                        // quality: ping and UDP loss together (loss > 5% warning, > 15% bad)
                        color: app.pingMs < 0 ? Theme.textMuted
                             : app.pingMs >= 300 || app.lossPct > 15 ? Theme.danger
                             : app.pingMs >= 150 || app.lossPct > 5 ? Theme.warning : Theme.success
                        HoverHandler { id: sigHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: window.openPerformance() }
                        ToolTip.visible: sigHover.hovered
                        ToolTip.delay: Theme.tooltipDelay
                        ToolTip.text: (app.pingMs >= 0 ? qsTr("Gecikme %1 ms").arg(app.pingMs) : qsTr("Gecikme ölçülüyor"))
                                      + (app.lossPct >= 0 ? qsTr(" · kayıp %%1").arg(app.lossPct) : "")
                                      + (app.udpOk ? " · UDP" : qsTr(" · UDP bekleniyor"))
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Text {
                            text: app.udpOk ? qsTr("Ses bağlandı") : qsTr("Ses bağlanıyor...")
                            color: app.udpOk ? Theme.success : Theme.warning
                            font.pixelSize: Theme.fontBody
                            font.weight: Font.Bold
                        }
                        Text {
                            text: app.voiceChannelName + (app.pingMs >= 0 ? "  ·  " + app.pingMs + " ms" : "")
                                  + (app.lossPct > 0 ? qsTr("  ·  %%1 kayıp").arg(app.lossPct) : "")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontSmall
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    IconButton {
                        icon: app.streaming ? "screenStop" : "screenShare"
                        highlighted: app.streaming
                        tooltip: app.streaming ? qsTr("Yayını durdur") : qsTr("Ekranını paylaş")
                        onClicked: app.streaming ? app.stopStream() : window.openStreamSetup()
                    }
                    IconButton {
                        icon: "phoneDown"
                        iconColor: hovered ? Theme.textOnColor : Theme.danger
                        color: hovered ? Theme.danger : "transparent"
                        tooltip: qsTr("Sesten ayrıl")
                        onClicked: app.leaveVoice()
                    }
                }

                // own stream state
                Rectangle {
                    visible: app.streaming
                    Layout.fillWidth: true
                    radius: 8
                    readonly property bool degraded: app.ownStreamStats.degraded === true
                    implicitHeight: degraded ? 54 : 38
                    color: degraded ? Theme.warningSoft : Theme.liveSoft
                    border.width: 1
                    border.color: degraded ? Qt.rgba(Theme.warning.r, Theme.warning.g, Theme.warning.b, 0.45) : Qt.rgba(Theme.live.r, Theme.live.g, Theme.live.b, 0.35)
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Rectangle {
                            implicitWidth: lv.implicitWidth + 10
                            implicitHeight: 18
                            radius: 4
                            color: Theme.live
                            Text { id: lv; anchors.centerIn: parent; text: qsTr("CANLI"); color: Theme.textOnColor; font.pixelSize: Theme.fontBadge; font.weight: Font.Black }
                        }
                        ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            readonly property var s: app.ownStreamStats
                            text: s.width ? (s.height + "p · " + s.fps + " fps · " + Theme.formatBitrate(s.kbps)) : qsTr("Başlatılıyor...")
                            color: Theme.text
                            font.pixelSize: Theme.fontSmall
                            elide: Text.ElideRight
                            ToolTip.visible: statMa.containsMouse
                            ToolTip.text: s.width ? (s.width + "×" + s.height + "\n" + qsTr("Kodlayıcı: ") + s.encoder + " (" + s.encodeMs + " ms)\n" + qsTr("Yakalama: ") + s.capture
                                + "\n" + qsTr("Seçilen hedef: ") + Theme.formatBitrate(s.userKbps || 0) + " · " + qsTr("etkin hedef: ") + Theme.formatBitrate(s.targetKbps || 0)
                                + " · " + qsTr("gerçek çıkış: ") + Theme.formatBitrate(s.sentKbps || 0)
                                + "\n" + qsTr("Geri bildirim yaşı: ") + (s.feedbackAgeMs >= 0 ? s.feedbackAgeMs + " ms" : qsTr("yok"))
                                + " · " + qsTr("kuyruk: ") + (s.queueDelayMs || 0) + " ms · " + qsTr("pacer: ") + (s.pacerWaitMs || 0) + " ms"
                                + "\n" + qsTr("AEAD/tekrar atılan: ") + (s.aeadDropped || 0) + " · " + qsTr("gönderim hatası: ") + (s.sendFail || 0)) : ""
                            MouseArea { id: statMa; anchors.fill: parent; hoverEnabled: true }
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: app.ownStreamStats.degraded === true || app.ownStreamStats.insufficient === true
                            text: {
                                const s = app.ownStreamStats
                                const why = s.limitReason === 3 ? qsTr("izleyicinin aldığı hız yetersiz")
                                          : s.limitReason === 2 ? qsTr("ağ gecikmesi yüksek") : qsTr("paket kaybı yüksek")
                                return s.insufficient === true
                                    ? qsTr("Bağlantı seçilen kaliteyi taşımıyor (sabit kalite) — %1").arg(why)
                                    : qsTr("Kalite düşürüldü — %1 (hedef %2)").arg(why).arg(Theme.formatBitrate(s.targetKbps || 0))
                            }
                            color: Theme.warning
                            font.pixelSize: Theme.fontTiny
                            elide: Text.ElideRight
                        }
                        }
                    }
                }
            }
        }

        UserPanel { id: userPanel; Layout.fillWidth: true }
    }

    // Context menu of a private chat (single shared instance)
    AppMenu {
        id: dmMenu
        property string peer
        function openFor(name) { peer = name; popup() }
        AppMenuItem { iconName: "message"; text: qsTr("Sohbeti aç"); onTriggered: app.openDm(dmMenu.peer) }
        MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.border } }
        AppMenuItem {
            iconName: "trash"
            text: qsTr("Sohbeti sil")
            danger: true
            onTriggered: {
                const n = dmMenu.peer
                window.confirm({ title: qsTr("Sohbeti sil"), confirmText: qsTr("Sil"),
                                 text: qsTr("\"%1\" ile olan özel mesaj geçmişin yalnızca SENİN görünümünden silinecek. Karşı tarafın kopyası ve sunucu yedekleri silinmez. Yeni mesaj gelirse sohbet listede yeniden görünür, ancak silinen eski mesajlar geri gelmez.").arg(n) },
                               () => app.clearDm(n))
            }
        }
    }

    // Room context menu: single shared instance in the sidebar (no popup per room row)
    AppMenu {
        id: roomMenu
        property int channelId: 0
        property string channelName
        property string channelColor
        property string channelIcon
        property bool isVoice: false
        function openFor(id, name, color, icon, voice) {
            channelId = id; channelName = name; channelColor = color; channelIcon = icon; isVoice = voice
            popup()
        }
        AppMenuItem { iconName: "message"; text: qsTr("Sohbeti aç"); onTriggered: app.selectChannel(roomMenu.channelId) }
        AppMenuItem {
            iconName: roomMenu.isVoice ? "phoneDown" : "volume"
            text: roomMenu.isVoice ? qsTr("Sesten ayrıl") : qsTr("Ses odasına katıl")
            onTriggered: roomMenu.isVoice ? app.leaveVoice() : app.joinVoice(roomMenu.channelId)
        }
        MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.border } }
        AppMenuItem {
            iconName: "edit"
            text: qsTr("Odayı düzenle")
            onTriggered: window.editRoom(roomMenu.channelId, roomMenu.channelName, roomMenu.channelColor, roomMenu.channelIcon)
        }
        AppMenuItem {
            iconName: "trash"
            text: qsTr("Odayı sil")
            danger: true
            onTriggered: {
                const id = roomMenu.channelId
                window.confirm({ title: qsTr("Odayı sil"), confirmText: qsTr("Sil"),
                                 text: qsTr("\"%1\" odası ve sohbet geçmişi kalıcı olarak silinecek. Bu işlem geri alınamaz.").arg(roomMenu.channelName) },
                               () => app.deleteChannel(id))
            }
        }
    }
}
