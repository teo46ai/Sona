import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Searchable language picker. A single data model (languages); no separate component for 30 languages. No flags.
ColumnLayout {
    id: root
    property string title
    property string current: "system"
    signal chosen(string code)
    spacing: 6

    // code: catalog code, native: the language's own name (not translated), name: its name in the interface language
    readonly property var languages: [
        { code: "system", native: qsTr("Sistem dili"), name: "" },
        { code: "tr", native: "Türkçe", name: qsTr("Türkçe") },
        { code: "en", native: "English", name: qsTr("İngilizce") },
        { code: "de", native: "Deutsch", name: qsTr("Almanca") },
        { code: "fr", native: "Français", name: qsTr("Fransızca") },
        { code: "es", native: "Español", name: qsTr("İspanyolca") },
        { code: "it", native: "Italiano", name: qsTr("İtalyanca") },
        { code: "pt_BR", native: "Português (Brasil)", name: qsTr("Portekizce (Brezilya)") },
        { code: "pt_PT", native: "Português (Portugal)", name: qsTr("Portekizce (Portekiz)") },
        { code: "nl", native: "Nederlands", name: qsTr("Felemenkçe") },
        { code: "ru", native: "Русский", name: qsTr("Rusça") },
        { code: "uk", native: "Українська", name: qsTr("Ukraynaca") },
        { code: "pl", native: "Polski", name: qsTr("Lehçe") },
        { code: "cs", native: "Čeština", name: qsTr("Çekçe") },
        { code: "ro", native: "Română", name: qsTr("Rumence") },
        { code: "sv", native: "Svenska", name: qsTr("İsveççe") },
        { code: "el", native: "Ελληνικά", name: qsTr("Yunanca") },
        { code: "zh_CN", native: "简体中文", name: qsTr("Çince (Basitleştirilmiş)") },
        { code: "zh_TW", native: "繁體中文", name: qsTr("Çince (Geleneksel)") },
        { code: "ja", native: "日本語", name: qsTr("Japonca") },
        { code: "ko", native: "한국어", name: qsTr("Korece") },
        { code: "hi", native: "हिन्दी", name: qsTr("Hintçe") },
        { code: "bn", native: "বাংলা", name: qsTr("Bengalce") },
        { code: "ur", native: "اردو", name: qsTr("Urduca") },
        { code: "ar", native: "العربية", name: qsTr("Arapça") },
        { code: "fa", native: "فارسی", name: qsTr("Farsça") },
        { code: "he", native: "עברית", name: qsTr("İbranice") },
        { code: "id", native: "Bahasa Indonesia", name: qsTr("Endonezce") },
        { code: "vi", native: "Tiếng Việt", name: qsTr("Vietnamca") },
        { code: "th", native: "ไทย", name: qsTr("Tayca") },
        { code: "az", native: "Azərbaycanca", name: qsTr("Azerice") }
    ]
    readonly property var selected: languages.find(l => l.code === current) || languages[0]
    // Search: own name, translated name and locale code (case and accent form folded)
    function filtered(query) {
        const q = typography.fold(query.trim())
        if (q === "") return languages
        return languages.filter(l => typography.fold(l.native + " " + l.name + " " + l.code.replace("_", "-") + " " + l.code).indexOf(q) >= 0)
    }
    function open() { popup.open() }

    Text {
        visible: root.title !== ""
        text: root.title
        color: Theme.textDim
        font.pixelSize: Theme.fontSmall
        font.weight: Font.Bold
        font.letterSpacing: 0.6
        font.capitalization: Font.AllUppercase
    }

    ItemDelegate {
        id: button
        objectName: "languageButton"
        Layout.fillWidth: true
        implicitHeight: 42
        activeFocusOnTab: true
        Accessible.role: Accessible.ComboBox
        Accessible.name: root.title + ": " + root.selected.native
        onClicked: popup.opened ? popup.close() : popup.open()
        Keys.onReturnPressed: popup.open()
        Keys.onSpacePressed: popup.open()
        contentItem: RowLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: root.selected.native
                color: Theme.text
                font.pixelSize: Theme.fontBodyLg
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
            }
            Text { text: "▾"; color: Theme.textMuted; font.pixelSize: Theme.fontBody }
        }
        background: Rectangle {
            radius: 8
            color: Theme.bg0
            border.width: 1
            border.color: button.activeFocus ? Theme.focusRing : button.hovered ? Theme.borderStrong : Theme.border
        }

        Popup {
            id: popup
            y: button.height + 4
            width: button.width
            height: 360
            padding: 6
            focus: true
            onAboutToShow: {
                search.text = ""
                list.currentIndex = Math.max(0, root.languages.findIndex(l => l.code === root.current))
                list.positionViewAtIndex(list.currentIndex, ListView.Center)
                search.forceActiveFocus()
            }
            onClosed: button.forceActiveFocus()
            function accept() {
                const item = list.model[list.currentIndex]
                if (item) root.chosen(item.code)
                popup.close()
            }
            background: Rectangle { radius: 8; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
            contentItem: ColumnLayout {
                spacing: 6
                LayoutMirroring.enabled: language.rightToLeft
                LayoutMirroring.childrenInherit: true
                TextField {
                    id: search
                    objectName: "languageSearch"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Dil ara…")
                    placeholderTextColor: Theme.textMuted
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle { radius: Theme.radius; color: Theme.bg0; border.width: 1; border.color: search.activeFocus ? Theme.focusRing : Theme.border }
                    onTextChanged: list.currentIndex = 0
                    Keys.onDownPressed: list.incrementCurrentIndex()
                    Keys.onUpPressed: list.decrementCurrentIndex()
                    Keys.onReturnPressed: if (!search.inputMethodComposing) popup.accept()
                    Keys.onEnterPressed: if (!search.inputMethodComposing) popup.accept()
                }
                ListView {
                    id: list
                    objectName: "languageList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: root.filtered(search.text)
                    highlightMoveDuration: 0
                    ScrollBar.vertical: ThinScrollBar {}
                    delegate: ItemDelegate {
                        id: row
                        required property var modelData
                        required property int index
                        width: ListView.view.width
                        height: 40
                        highlighted: ListView.isCurrentItem
                        Accessible.name: modelData.native + (modelData.name !== "" ? " — " + modelData.name : "")
                        onClicked: { list.currentIndex = index; popup.accept() }
                        contentItem: RowLayout {
                            spacing: 8
                            Text {
                                text: row.modelData.native
                                color: row.modelData.code === root.current ? Theme.accentText : Theme.text
                                font.pixelSize: Theme.fontBodyLg
                            }
                            Text {
                                Layout.fillWidth: true
                                text: row.modelData.name !== row.modelData.native ? row.modelData.name : ""
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignLeft
                            }
                            Icon { name: "check"; size: 14; color: Theme.accentText; visible: row.modelData.code === root.current }
                        }
                        background: Rectangle { radius: 6; color: row.highlighted ? Theme.bg4 : row.hovered ? Theme.hoverTint : "transparent" }
                    }
                }
            }
        }
    }
}
