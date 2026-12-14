// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: root
    property string html: ""
    property var animations: ({})
    property font font: MobileTheme.chatFont
    property color color: MobileTheme.primaryText
    signal linkActivated(string link)
    readonly property bool hasAnimation: {
        for (var key in animations || ({}))
            if (html.indexOf(key) !== -1)
                return true
        return false
    }
    implicitHeight: loader.item ? loader.item.implicitHeight : 0
    height: implicitHeight
    Loader {
        id: loader
        width: root.width
        sourceComponent: root.hasAnimation ? animatedText : ordinaryText
    }
    Component {
        id: ordinaryText
        Text {
            text: root.html
            font: root.font
            color: root.color
            textFormat: Text.RichText
            wrapMode: Text.Wrap
            onLinkActivated: function(link) { root.linkActivated(link) }
        }
    }
    Component {
        id: animatedText
        TextEdit {
            id: edit
            text: root.html
            font: root.font
            color: root.color
            textFormat: TextEdit.RichText
            wrapMode: TextEdit.Wrap
            readOnly: true
            selectByMouse: false
            activeFocusOnPress: false
            cursorVisible: false
            textMargin: 0
            padding: 0
            height: contentHeight
            property var placements: []
            function refreshPlacements() {
                var next = MobileMarkdown.animationPlacements(textDocument, root.animations)
                if (JSON.stringify(next) !== JSON.stringify(placements))
                    placements = next
            }
            function schedulePlacements() { Qt.callLater(refreshPlacements) }
            onTextChanged: schedulePlacements()
            onWidthChanged: schedulePlacements()
            onFontChanged: schedulePlacements()
            onContentWidthChanged: schedulePlacements()
            onContentHeightChanged: schedulePlacements()
            Component.onCompleted: schedulePlacements()
            Connections {
                target: root
                function onAnimationsChanged() { edit.schedulePlacements() }
            }
            onLinkActivated: function(link) { root.linkActivated(link) }
            Repeater {
                model: edit.placements
                delegate: EmojiGlyph {
                    required property var modelData
                    objectName: "inlineAnimatedEmoji"
                    x: Number(modelData.x)
                    y: Number(modelData.y)
                    width: Number(modelData.width)
                    height: Number(modelData.height)
                    glyphExtent: Math.max(width, height)
                    presentation: modelData.presentation
                }
            }
        }
    }
}
