import QtQuick

// Body of a long or code-containing chat message (it. 24.9): ordinary text and code blocks as separate segments.
// Only this component knows about segments; the raw message is the model's "raw" role and is what "Copy message" copies.
Column {
    id: body
    property string raw: ""
    property var themeHtml: (h) => h          // ChatView.themeHtml: colors of the active theme
    property real emojiSize: Theme.chatSize
    // the segments are computed when the delegate is created (visible rows only), not for the whole history
    readonly property var segments: app.richSegments(raw)
    spacing: 6

    Repeater {
        model: body.segments
        delegate: Loader {
            required property var modelData
            width: body.width
            sourceComponent: modelData.code ? codeComp : textComp
            Component {
                id: textComp
                TextEdit {
                    width: body.width
                    text: body.themeHtml(modelData.html)
                    textFormat: TextEdit.RichText
                    wrapMode: TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    color: Theme.text
                    selectionColor: Theme.accent
                    font.pixelSize: Theme.chatSize
                    font.family: Theme.chatFamily
                    onLinkActivated: (link) => Qt.openUrlExternally(link)
                    HoverHandler { cursorShape: parent.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor }
                }
            }
            Component {
                id: codeComp
                CodeBlock {
                    width: body.width
                    code: modelData.text
                    preview: modelData.preview
                    lang: modelData.lang
                    hl: modelData.hl
                    lines: modelData.lines
                    plain: modelData.plain
                }
            }
        }
    }
}
