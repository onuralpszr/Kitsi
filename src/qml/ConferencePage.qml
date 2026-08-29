// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.freedesktop.gstreamer.Qt6GLVideoItem

/** Inside the room: who is here, the chat, and the local camera. */
Kirigami.Page {
    id: page

    required property var controller

    signal leaveRequested()

    title: page.controller.roomName !== "" ? page.controller.roomName : i18nc("@title", "Conference")
    padding: 0

    Component.onCompleted: page.controller.startPreview(selfView)

    actions: [
        Kirigami.Action {
            text: page.controller.microphoneEnabled ? i18nc("@action", "Mute") : i18nc("@action", "Unmute")
            icon.name: page.controller.microphoneEnabled ? "audio-input-microphone-symbolic" : "microphone-disabled-symbolic"
            checkable: true
            checked: !page.controller.microphoneEnabled
            onTriggered: page.controller.microphoneEnabled = !page.controller.microphoneEnabled
        },
        Kirigami.Action {
            text: page.controller.cameraEnabled ? i18nc("@action", "Stop camera") : i18nc("@action", "Start camera")
            icon.name: page.controller.cameraEnabled ? "camera-video-symbolic" : "camera-disabled-symbolic"
            checkable: true
            checked: !page.controller.cameraEnabled
            onTriggered: page.controller.cameraEnabled = !page.controller.cameraEnabled
        },
        Kirigami.Action {
            text: i18nc("@action", "Leave")
            icon.name: "call-stop-symbolic"
            onTriggered: page.leaveRequested()
        }
    ]

    RowLayout {
        anchors.fill: parent
        spacing: 0

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Kirigami.InlineMessage {
                Layout.fillWidth: true
                Layout.margins: Kirigami.Units.smallSpacing
                type: page.controller.state === ConferenceController.Failed
                    ? Kirigami.MessageType.Error
                    : Kirigami.MessageType.Information
                text: page.controller.errorMessage !== "" ? page.controller.errorMessage : page.controller.statusMessage
                visible: text !== ""
            }

            // Remote video goes here once the media path is connected. Until then
            // this shows your own camera so the window is not empty.
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Kirigami.Theme.alternateBackgroundColor

                GstGLQt6VideoItem {
                    id: selfView
                    anchors.fill: parent
                    anchors.margins: Kirigami.Units.largeSpacing
                    visible: page.controller.cameraEnabled
                }

                Kirigami.PlaceholderMessage {
                    anchors.centerIn: parent
                    width: parent.width - Kirigami.Units.gridUnit * 4
                    visible: !page.controller.cameraEnabled
                    icon.name: "camera-disabled-symbolic"
                    text: i18n("Your camera is off")
                }
            }
        }

        Kirigami.Separator {
            Layout.fillHeight: true
        }

        // Participants above, chat below.
        ColumnLayout {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 18
            Layout.fillHeight: true
            spacing: 0

            Kirigami.ListSectionHeader {
                Layout.fillWidth: true
                text: i18ncp("@title:group", "%1 participant", "%1 participants", page.controller.participants.count)
            }

            QQC2.ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Kirigami.Units.gridUnit * 9

                ListView {
                    model: page.controller.participants
                    clip: true

                    delegate: QQC2.ItemDelegate {
                        required property string name
                        required property bool speaking

                        width: ListView.view.width
                        hoverEnabled: false
                        down: false

                        contentItem: RowLayout {
                            spacing: Kirigami.Units.smallSpacing

                            Kirigami.Icon {
                                source: "user-symbolic"
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                            }

                            QQC2.Label {
                                Layout.fillWidth: true
                                text: parent.parent.name
                                elide: Text.ElideRight
                                font.bold: parent.parent.speaking
                            }
                        }
                    }
                }
            }

            Kirigami.ListSectionHeader {
                Layout.fillWidth: true
                text: i18nc("@title:group", "Chat")
            }

            QQC2.ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: chatView
                    model: page.controller.chat
                    clip: true
                    spacing: Kirigami.Units.smallSpacing
                    onCountChanged: positionViewAtEnd()

                    delegate: ColumnLayout {
                        required property string author
                        required property string body
                        required property bool isOwn

                        width: ListView.view.width
                        spacing: 0

                        QQC2.Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: Kirigami.Units.smallSpacing
                            text: parent.author
                            font.bold: true
                            font.pointSize: Kirigami.Theme.smallFont.pointSize
                            color: parent.isOwn ? Kirigami.Theme.positiveTextColor : Kirigami.Theme.disabledTextColor
                            elide: Text.ElideRight
                        }

                        QQC2.Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: Kirigami.Units.smallSpacing
                            Layout.rightMargin: Kirigami.Units.smallSpacing
                            text: parent.body
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: Kirigami.Units.smallSpacing

                QQC2.TextField {
                    id: chatField
                    Layout.fillWidth: true
                    placeholderText: i18nc("@info:placeholder", "Write a message")
                    enabled: page.controller.state === ConferenceController.Joined
                    onAccepted: {
                        page.controller.sendChatMessage(text)
                        text = ""
                    }
                }

                QQC2.Button {
                    icon.name: "document-send-symbolic"
                    enabled: chatField.enabled && chatField.text.trim() !== ""
                    onClicked: {
                        page.controller.sendChatMessage(chatField.text)
                        chatField.text = ""
                    }
                }
            }
        }
    }
}
