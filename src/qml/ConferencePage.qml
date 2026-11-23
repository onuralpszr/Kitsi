// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.components as Components
import org.kde.kitsi
import org.freedesktop.gstreamer.Qt6GLVideoItem

/** Inside the room: the video on the left, who is here and the chat on the right. */
Kirigami.Page {
    id: page

    required property var controller

    /** Who the chat field is writing to privately, or empty for the whole room. */
    property string privateJid
    property string privateName

    function messagePrivately(jid: string, name: string) {
        page.privateJid = jid
        page.privateName = name
        chatField.forceActiveFocus()
    }

    function sendChat() {
        page.controller.sendChatMessage(chatField.text, page.privateJid)
        chatField.text = ""
    }

    signal leaveRequested()

    title: page.controller.roomName !== "" ? page.controller.roomName : i18nc("@title", "Conference")
    padding: 0

    Component.onCompleted: page.controller.startPreview(selfView)

    // Only the preview is given back by name. The remote view belongs to the call
    // and is released with it, so a page leaving has nothing to hand over.
    Component.onDestruction: page.controller.stopPreview(selfView)

    Component {
        id: settingsDialog

        SettingsDialog {
            controller: page.controller
            onClosed: destroy()
        }
    }

    // Anchors rather than a RowLayout on purpose. A ColumnLayout nested in a
    // RowLayout fills the width by default, so the sidebar and the video would
    // each claim the whole page and draw on top of one another.
    Item {
        anchors.fill: parent

        Rectangle {
            id: stage

            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: sidebar.left
            color: "#101014"

            /**
             * Which camera fills the frame, by stream id, or zero for a plain grid.
             *
             * Clicking a tile puts it on stage and moves everyone else to a strip
             * along the bottom. Clicking it again gives the grid back.
             */
            property int focused: 0

            /**
             * One tile per camera, moved rather than rebuilt.
             *
             * A stream can only be drawn into one place at a time, so switching
             * between the grid and the stage changes where each tile is rather than
             * making a second one: a duplicate would be handed a stream that is
             * already being drawn elsewhere, and would sit there black.
             */
            Item {
                id: tiles

                anchors.fill: parent
                anchors.margins: Kirigami.Units.smallSpacing
                visible: page.controller.remoteVideos.count > 0

                readonly property int spacing: Kirigami.Units.smallSpacing
                readonly property int count: page.controller.remoteVideos.count
                readonly property int columns: Math.max(1, Math.ceil(Math.sqrt(count)))
                readonly property int rows: Math.max(1, Math.ceil(count / columns))
                readonly property int stripHeight: Kirigami.Units.gridUnit * 6
                readonly property bool onStage: stage.focused !== 0

                Repeater {
                    model: page.controller.remoteVideos

                    delegate: Rectangle {
                        id: tile

                        required property int index
                        required property int streamId
                        required property string name
                        required property string avatarUrl
                        required property bool muted

                        readonly property bool isFocused: tile.streamId === stage.focused
                        // Position along the bottom strip. The tile on stage leaves
                        // its slot empty, which is a gap rather than a shuffle.
                        readonly property int stripIndex: tile.index

                        color: "#18181d"
                        radius: Kirigami.Units.cornerRadius
                        clip: true

                        x: tiles.onStage
                            ? (isFocused ? 0 : stripIndex * (Kirigami.Units.gridUnit * 8 + tiles.spacing))
                            : (tile.index % tiles.columns) * (width + tiles.spacing)
                        y: tiles.onStage
                            ? (isFocused ? 0 : tiles.height - tiles.stripHeight)
                            : Math.floor(tile.index / tiles.columns) * (height + tiles.spacing)
                        width: tiles.onStage
                            ? (isFocused ? tiles.width : Kirigami.Units.gridUnit * 8)
                            : (tiles.width - (tiles.columns - 1) * tiles.spacing) / tiles.columns
                        height: tiles.onStage
                            ? (isFocused ? tiles.height - tiles.stripHeight - tiles.spacing : tiles.stripHeight)
                            : (tiles.height - (tiles.rows - 1) * tiles.spacing) / tiles.rows

                        Behavior on x { NumberAnimation { duration: Kirigami.Units.shortDuration } }
                        Behavior on y { NumberAnimation { duration: Kirigami.Units.shortDuration } }
                        Behavior on width { NumberAnimation { duration: Kirigami.Units.shortDuration } }
                        Behavior on height { NumberAnimation { duration: Kirigami.Units.shortDuration } }

                        border.width: tileHover.hovered ? 2 : 0
                        border.color: Kirigami.Theme.highlightColor

                        HoverHandler {
                            id: tileHover
                        }

                        TapHandler {
                            onTapped: stage.focused = tile.isFocused ? 0 : tile.streamId
                        }

                        // Their picture sits underneath, so a tile whose camera has
                        // not arrived yet shows who it belongs to rather than a
                        // black rectangle with nothing to say for itself.
                        Components.Avatar {
                            anchors.centerIn: parent
                            width: Math.min(parent.width, parent.height) / 3
                            height: width
                            name: tile.name
                            source: tile.avatarUrl
                        }

                        GstGLQt6VideoItem {
                            id: remoteView
                            anchors.fill: parent
                            // A camera that has been switched off simply stops
                            // sending, which on screen is the last picture frozen
                            // rather than no picture. Hiding it shows the person
                            // instead, which is what actually happened.
                            visible: !tile.muted
                            // The stream is drawn here from the moment it exists, so
                            // moving between the grid and the stage never rebuilds it.
                            Component.onCompleted: page.controller.attachRemoteVideo(tile.streamId, remoteView)
                        }

                        QQC2.Label {
                            anchors.left: parent.left
                            anchors.bottom: parent.bottom
                            anchors.margins: Kirigami.Units.smallSpacing
                            text: tile.name
                            visible: text !== ""
                            color: "white"
                            font: Kirigami.Theme.smallFont
                            elide: Text.ElideRight
                            width: parent.width - Kirigami.Units.smallSpacing * 2
                        }
                    }
                }
            }

            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: Math.min(parent.width - Kirigami.Units.gridUnit * 4, Kirigami.Units.gridUnit * 24)
                visible: page.controller.remoteVideos.count === 0
                    && page.controller.state !== ConferenceController.Failed
                icon.name: "camera-video-symbolic"
                text: page.controller.participants.count > 0
                    ? i18n("Nobody is sharing a camera yet")
                    : i18n("Waiting for someone else to join")
            }

            // A call that has stopped is not an emergency. It says what happened and
            // offers the one thing worth doing about it.
            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: Math.min(parent.width - Kirigami.Units.gridUnit * 4, Kirigami.Units.gridUnit * 24)
                visible: page.controller.state === ConferenceController.Failed
                icon.name: "network-disconnect-symbolic"
                text: i18n("The call ended")
                explanation: page.controller.errorMessage

                helpfulAction: Kirigami.Action {
                    icon.name: "view-refresh-symbolic"
                    text: i18nc("@action:button", "Try again")
                    onTriggered: page.controller.join()
                }
            }

            // Your own camera, in the corner of the room rather than beside it.
            Rectangle {
                id: selfFrame

                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: Kirigami.Units.largeSpacing
                width: Math.max(Kirigami.Units.gridUnit * 8, Math.min(Kirigami.Units.gridUnit * 12, stage.width / 4))
                height: Math.round(width * 9 / 16)
                radius: Kirigami.Units.cornerRadius
                color: "#18181d"
                clip: true

                GstGLQt6VideoItem {
                    id: selfView
                    anchors.fill: parent
                    visible: page.controller.cameraEnabled
                }

                // With the camera off there is still a person there, so show who,
                // rather than a crossed out lens. Kirigami builds the initials from
                // the name, and would take a picture instead if there were one.
                Components.Avatar {
                    anchors.centerIn: parent
                    width: Math.min(parent.height / 2, Kirigami.Units.gridUnit * 3)
                    height: width
                    visible: !page.controller.cameraEnabled
                    name: page.controller.displayName
                    source: page.controller.avatarUrl
                }

                QQC2.Label {
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: Kirigami.Units.smallSpacing
                    text: i18nc("@label the local camera preview", "You")
                    color: "white"
                    font: Kirigami.Theme.smallFont
                    visible: page.controller.cameraEnabled
                }
            }

            // Progress sits over the picture rather than above it, where every
            // passing remark would push the whole call down and pull it back up
            // again. A call that has actually stopped is reported in the middle
            // instead, so this stays quiet and informational.
            Kirigami.InlineMessage {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: Kirigami.Units.largeSpacing
                type: Kirigami.MessageType.Information
                text: page.controller.statusMessage
                visible: text !== "" && page.controller.state !== ConferenceController.Failed
            }

            // The call controls, over the picture and out of the way, in the place
            // every other video client puts them.
            Rectangle {
                id: toolbar

                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Kirigami.Units.largeSpacing
                width: controls.implicitWidth + Kirigami.Units.largeSpacing * 2
                height: controls.implicitHeight + Kirigami.Units.smallSpacing * 2
                radius: Kirigami.Units.cornerRadius * 2
                color: Qt.rgba(0, 0, 0, 0.65)

                RowLayout {
                    id: controls

                    anchors.centerIn: parent
                    spacing: Kirigami.Units.smallSpacing

                    CallControl {
                        active: page.controller.microphoneEnabled
                        activeIcon: "audio-input-microphone-symbolic"
                        inactiveIcon: "microphone-sensitivity-muted-symbolic"
                        text: page.controller.microphoneEnabled
                            ? i18nc("@action:button", "Mute")
                            : i18nc("@action:button", "Unmute")
                        chooseText: i18nc("@action:button", "Choose a microphone")
                        devices: MediaDevices.microphones
                        currentDevice: page.controller.microphoneId
                        onToggled: page.controller.microphoneEnabled = !page.controller.microphoneEnabled
                        onDeviceChosen: id => page.controller.microphoneId = id
                    }

                    CallControl {
                        active: page.controller.cameraEnabled
                        activeIcon: "camera-video-symbolic"
                        inactiveIcon: "camera-off-symbolic"
                        text: page.controller.cameraEnabled
                            ? i18nc("@action:button", "Stop camera")
                            : i18nc("@action:button", "Start camera")
                        chooseText: i18nc("@action:button", "Choose a camera")
                        devices: MediaDevices.cameras
                        currentDevice: page.controller.cameraId
                        onToggled: page.controller.cameraEnabled = !page.controller.cameraEnabled
                        onDeviceChosen: id => page.controller.cameraId = id
                    }

                    QQC2.ToolButton {
                        visible: page.controller.screenSharingAvailable
                        icon.name: page.controller.screenSharing
                            ? "media-playback-stop-symbolic"
                            : "video-display-symbolic"
                        display: QQC2.AbstractButton.IconOnly
                        checkable: true
                        checked: page.controller.screenSharing
                        text: page.controller.screenSharing
                            ? i18nc("@action:button", "Stop sharing your screen")
                            : i18nc("@action:button", "Share your screen")
                        onClicked: page.controller.screenSharing
                            ? page.controller.stopScreenShare()
                            : page.controller.startScreenShare()

                        QQC2.ToolTip.text: text
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    }

                    QQC2.ToolButton {
                        icon.name: "configure"
                        display: QQC2.AbstractButton.IconOnly
                        text: i18nc("@action:button", "Settings")
                        onClicked: settingsDialog.createObject(page).open()

                        QQC2.ToolTip.text: text
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    }

                    Kirigami.Separator {
                        Layout.fillHeight: true
                        Layout.topMargin: Kirigami.Units.smallSpacing
                        Layout.bottomMargin: Kirigami.Units.smallSpacing
                    }

                    QQC2.Button {
                        icon.name: "call-stop-symbolic"
                        display: QQC2.AbstractButton.IconOnly
                        text: i18nc("@action:button", "Leave the call")
                        onClicked: page.leaveRequested()
                        icon.color: Kirigami.Theme.negativeTextColor

                        QQC2.ToolTip.text: text
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    }
                }
            }
        }

        Kirigami.Separator {
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: sidebar.left
        }

        Rectangle {
            id: sidebar

            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.round(Math.min(Kirigami.Units.gridUnit * 18, parent.width * 0.4))
            color: Kirigami.Theme.backgroundColor

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Kirigami.ListSectionHeader {
                    Layout.fillWidth: true
                    text: i18ncp("@title:group", "%1 person in the call", "%1 people in the call", page.controller.participantCount)
                }

                ListView {
                    id: participantView

                    Layout.fillWidth: true
                    // Room for everyone in a small call, and never more than a third
                    // of the sidebar in a large one.
                    Layout.preferredHeight: Math.min(contentHeight, sidebar.height / 3)
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: page.controller.participants

                    QQC2.ScrollBar.vertical: QQC2.ScrollBar {}

                    delegate: QQC2.ItemDelegate {
                        id: participantDelegate

                        required property string name
                        required property string jid
                        required property bool speaking
                        required property bool moderator
                        required property string avatarUrl

                        width: participantView.width
                        down: false
                        // Room on the right for the button that sits over the text.
                        rightPadding: Kirigami.Units.gridUnit * 2

                        text: participantDelegate.name

                        contentItem: RowLayout {
                            spacing: Kirigami.Units.smallSpacing

                            Components.Avatar {
                                Layout.preferredWidth: Kirigami.Units.iconSizes.medium
                                Layout.preferredHeight: Kirigami.Units.iconSizes.medium
                                name: participantDelegate.name
                                source: participantDelegate.avatarUrl
                            }

                            QQC2.Label {
                                Layout.fillWidth: true
                                text: participantDelegate.moderator
                                    ? i18nc("@item:inlistbox a participant who is a moderator", "%1 — moderator",
                                        participantDelegate.name)
                                    : participantDelegate.name
                                font.bold: participantDelegate.speaking
                                elide: Text.ElideRight
                            }

                            Kirigami.Icon {
                                source: "audio-volume-high-symbolic"
                                visible: participantDelegate.speaking
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                            }
                        }

                        QQC2.ToolButton {
                            anchors.right: parent.right
                            anchors.rightMargin: Kirigami.Units.smallSpacing
                            anchors.verticalCenter: parent.verticalCenter
                            icon.name: "overflow-menu"
                            display: QQC2.AbstractButton.IconOnly
                            text: i18nc("@action:button", "More actions for this participant")
                            onClicked: participantMenu.popup()

                            QQC2.ToolTip.text: text
                            QQC2.ToolTip.visible: hovered
                            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                            QQC2.Menu {
                                id: participantMenu

                                QQC2.MenuItem {
                                    icon.name: "mail-message-new-symbolic"
                                    text: i18nc("@action:inmenu", "Send a private message")
                                    onTriggered: page.messagePrivately(participantDelegate.jid, participantDelegate.name)
                                }

                                QQC2.MenuSeparator {
                                    visible: page.controller.isModerator
                                    height: visible ? implicitHeight : 0
                                }

                                QQC2.MenuItem {
                                    visible: page.controller.isModerator
                                    height: visible ? implicitHeight : 0
                                    icon.name: "microphone-sensitivity-muted-symbolic"
                                    text: i18nc("@action:inmenu", "Mute")
                                    onTriggered: page.controller.muteParticipant(participantDelegate.jid, true)
                                }

                                QQC2.MenuItem {
                                    visible: page.controller.isModerator
                                    height: visible ? implicitHeight : 0
                                    icon.name: "camera-off-symbolic"
                                    text: i18nc("@action:inmenu", "Turn camera off")
                                    onTriggered: page.controller.muteParticipant(participantDelegate.jid, false)
                                }

                                QQC2.MenuSeparator {
                                    visible: page.controller.isModerator
                                    height: visible ? implicitHeight : 0
                                }

                                QQC2.MenuItem {
                                    visible: page.controller.isModerator
                                    height: visible ? implicitHeight : 0
                                    icon.name: "list-remove-user-symbolic"
                                    text: i18nc("@action:inmenu", "Remove from the call")
                                    onTriggered: page.controller.kickParticipant(participantDelegate.jid)
                                }
                            }
                        }
                    }
                }

                Kirigami.Separator {
                    Layout.fillWidth: true
                }

                Kirigami.ListSectionHeader {
                    Layout.fillWidth: true
                    text: i18nc("@title:group", "Chat")
                }

                ListView {
                    id: chatView

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: page.controller.chat
                    spacing: Kirigami.Units.largeSpacing
                    topMargin: Kirigami.Units.smallSpacing
                    bottomMargin: Kirigami.Units.smallSpacing
                    boundsBehavior: Flickable.StopAtBounds

                    // Sits at the newest message, and keeps sitting there, unless
                    // the reader has scrolled back to look at something earlier.
                    //
                    // A message is counted before it is measured, so going to the
                    // end the moment one arrives goes to where the end used to be
                    // and stops short, leaving the newest message below the edge.
                    // Waiting for the layout, and following the height afterwards,
                    // is what actually keeps it at the bottom.
                    property bool following: true

                    onCountChanged: if (following) Qt.callLater(chatView.positionViewAtEnd)
                    onContentHeightChanged: if (following) Qt.callLater(chatView.positionViewAtEnd)
                    onHeightChanged: if (following) Qt.callLater(chatView.positionViewAtEnd)
                    onMovementEnded: following = atYEnd

                    QQC2.ScrollBar.vertical: QQC2.ScrollBar {}

                    delegate: Item {
                        id: messageDelegate

                        required property string author
                        required property string body
                        required property bool isOwn
                        required property bool isPrivate
                        required property string peerJid
                        required property string peerName

                        width: chatView.width
                        implicitHeight: bubble.implicitHeight

                        Rectangle {
                            id: bubble

                            // Your own messages sit against the right edge, the way
                            // every chat since the first one has arranged them.
                            anchors.right: messageDelegate.isOwn ? parent.right : undefined
                            anchors.left: messageDelegate.isOwn ? undefined : parent.left
                            anchors.margins: Kirigami.Units.smallSpacing
                            width: Math.min(messageDelegate.width - Kirigami.Units.gridUnit * 2,
                                Math.max(text.implicitWidth, name.implicitWidth) + Kirigami.Units.largeSpacing * 2)
                            implicitHeight: column.implicitHeight + Kirigami.Units.smallSpacing * 2
                            radius: Kirigami.Units.cornerRadius
                            color: messageDelegate.isOwn
                                ? Kirigami.Theme.highlightColor
                                : Kirigami.Theme.alternateBackgroundColor
                            border.width: messageDelegate.isPrivate ? 1 : 0
                            border.color: Kirigami.Theme.neutralTextColor

                            readonly property bool canReply: messageDelegate.isPrivate && !messageDelegate.isOwn

                            Accessible.role: canReply ? Accessible.Button : Accessible.Grouping
                            Accessible.name: canReply
                                ? i18nc("@action:button", "Reply privately to %1", messageDelegate.author)
                                : ""
                            Accessible.onPressAction: {
                                if (canReply) {
                                    page.messagePrivately(messageDelegate.peerJid, messageDelegate.peerName)
                                }
                            }

                            TapHandler {
                                enabled: bubble.canReply
                                onTapped: page.messagePrivately(messageDelegate.peerJid, messageDelegate.peerName)
                            }

                            ColumnLayout {
                                id: column

                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.leftMargin: Kirigami.Units.largeSpacing
                                anchors.rightMargin: Kirigami.Units.largeSpacing
                                spacing: 0

                                QQC2.Label {
                                    id: name

                                    Layout.fillWidth: true
                                    text: !messageDelegate.isPrivate
                                        ? messageDelegate.author
                                        : messageDelegate.isOwn
                                            ? i18nc("@info a chat message only one person sees", "Privately to %1", messageDelegate.peerName)
                                            : i18nc("@info a chat message only we see", "Privately from %1", messageDelegate.author)
                                    font: Kirigami.Theme.smallFont
                                    opacity: 0.7
                                    color: messageDelegate.isOwn
                                        ? Kirigami.Theme.highlightedTextColor
                                        : Kirigami.Theme.textColor
                                    elide: Text.ElideRight
                                    visible: !messageDelegate.isOwn || messageDelegate.isPrivate
                                }

                                QQC2.Label {
                                    id: text

                                    Layout.fillWidth: true
                                    text: messageDelegate.body
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                    color: messageDelegate.isOwn
                                        ? Kirigami.Theme.highlightedTextColor
                                        : Kirigami.Theme.textColor
                                }
                            }
                        }
                    }
                }

                Kirigami.Separator {
                    Layout.fillWidth: true
                }

                Kirigami.InlineMessage {
                    Layout.fillWidth: true
                    Layout.margins: Kirigami.Units.smallSpacing
                    visible: page.privateJid !== ""
                    type: Kirigami.MessageType.Information
                    text: i18nc("@info", "Only %1 will see this message", page.privateName)
                    actions: Kirigami.Action {
                        icon.name: "dialog-cancel-symbolic"
                        text: i18nc("@action:button", "Send to everyone")
                        onTriggered: page.privateJid = ""
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.margins: Kirigami.Units.smallSpacing
                    spacing: Kirigami.Units.smallSpacing

                    QQC2.TextField {
                        id: chatField

                        Layout.fillWidth: true
                        placeholderText: page.privateJid !== ""
                            ? i18nc("@info:placeholder", "Write a private message")
                            : i18nc("@info:placeholder", "Write a message")
                        enabled: page.controller.state === ConferenceController.Joined
                        onAccepted: if (text.trim() !== "") page.sendChat()
                    }

                    QQC2.ToolButton {
                        icon.name: "smiley-symbolic"
                        display: QQC2.AbstractButton.IconOnly
                        text: i18nc("@action:button", "Add an emoji")
                        enabled: chatField.enabled
                        checked: emojiPopup.visible
                        onClicked: emojiPopup.open()

                        QQC2.ToolTip.text: text
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                        QQC2.Popup {
                            id: emojiPopup

                            y: -height - Kirigami.Units.smallSpacing
                            x: parent.width - width
                            padding: Kirigami.Units.smallSpacing

                            contentItem: Grid {
                                columns: 8

                                Repeater {
                                    model: ["😀", "😂", "😊", "😍", "🤔", "😮", "😢", "😡",
                                        "👍", "👎", "👏", "🙌", "🙏", "👋", "💪", "🎉",
                                        "❤️", "🔥", "✅", "❌", "⭐", "☕", "🍕", "🚀"]

                                    QQC2.ToolButton {
                                        required property string modelData

                                        text: modelData
                                        font.pointSize: Kirigami.Theme.defaultFont.pointSize * 1.4
                                        onClicked: {
                                            chatField.insert(chatField.cursorPosition, modelData)
                                            emojiPopup.close()
                                            chatField.forceActiveFocus()
                                        }
                                    }
                                }
                            }
                        }
                    }

                    QQC2.Button {
                        icon.name: "document-send-symbolic"
                        display: QQC2.AbstractButton.IconOnly
                        text: i18nc("@action:button", "Send")
                        enabled: chatField.enabled && chatField.text.trim() !== ""
                        onClicked: page.sendChat()
                    }
                }
            }
        }
    }
}
