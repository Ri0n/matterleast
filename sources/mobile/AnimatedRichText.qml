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
    // Both renderers size themselves to the actual laid-out text. For the
    // TextEdit this is contentHeight, not its unconstrained implicit size.
    implicitHeight: loader.item ? loader.item.height : 0
    height: implicitHeight
    Loader {
        id: loader
        width: root.width
        sourceComponent: root.hasAnimation ? animatedText : ordinaryText
    }
    // The animated renderer is a document layout/paint surface only.
    // Links use a passive tap, so the bubble retains long-press, swipe
    // and Flickable arbitration even when a GIF sits under the finger.
    TapHandler {
        enabled: root.hasAnimation && !!loader.item
        acceptedButtons: Qt.LeftButton
        gesturePolicy: TapHandler.DragThreshold
        property bool held: false
        onPressedChanged: if (pressed) held = false
        onLongPressed: held = true
        onTapped: function(eventPoint) {
            if (held || !loader.item)
                return
            const pos = loader.item.mapFromItem(root, eventPoint.position.x, eventPoint.position.y)
            const link = loader.item.linkAt(pos.x, pos.y)
            if (link.length)
                root.linkActivated(link)
        }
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
            objectName: "animatedMessageText"
            // readOnly/activeFocusOnPress alone do not prevent TextEdit
            // from taking a pointer grab. Disable its input entirely.
            enabled: false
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
            Repeater {
                model: edit.placements
                delegate: Item {
                    id: placement
                    required property var modelData
                    x: Number(modelData.x)
                    y: Number(modelData.y)
                    width: Number(modelData.width)
                    height: Number(modelData.height)
                    EmojiGlyph {
                        objectName: "inlineAnimatedEmoji"
                        anchors.fill: parent
                        // Derive the extent from the document's explicit image
                        // metrics, not the glyph's implicit size.
                        glyphExtent: Math.ceil(Math.max(Number(placement.modelData.width),
                                                       Number(placement.modelData.height)))
                        presentation: placement.modelData.presentation
                    }
                }
            }
        }
    }
}
