// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.formcard as FormCard
import org.freedesktop.gstreamer.Qt6GLVideoItem

/** Choose a name, a camera and a microphone, see yourself, then join. */
Kirigami.ScrollablePage {
    id: page

    required property var controller

    signal joinRequested()

    title: i18nc("@title", "Join a conference")

    Component.onCompleted: page.controller.startPreview(selfView)
    Component.onDestruction: page.controller.stopPreview()

    ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        // Self view. The camera never leaves this machine until you join.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(width * 9 / 16)
            Layout.maximumHeight: Kirigami.Units.gridUnit * 18
            radius: Kirigami.Units.cornerRadius
            color: Kirigami.Theme.alternateBackgroundColor

            GstGLQt6VideoItem {
                id: selfView
                anchors.fill: parent
                anchors.margins: 1
                visible: page.controller.cameraEnabled
            }

            Kirigami.Icon {
                anchors.centerIn: parent
                source: "camera-disabled-symbolic"
                width: Kirigami.Units.iconSizes.huge
                height: width
                visible: !page.controller.cameraEnabled
            }

            QQC2.Label {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Kirigami.Units.largeSpacing
                text: i18n("Camera is off")
                visible: !page.controller.cameraEnabled
            }
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.FormTextFieldDelegate {
                id: nameField
                label: i18nc("@label:textbox", "Your name")
                text: page.controller.displayName
                onTextChanged: page.controller.displayName = text
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormTextFieldDelegate {
                id: urlField
                label: i18nc("@label:textbox", "Conference address")
                placeholderText: "https://meet.example.org/room"
                text: page.controller.serverUrl
                onTextChanged: page.controller.serverUrl = text
            }
        }

        FormCard.FormHeader {
            Layout.fillWidth: true
            title: i18nc("@title:group", "Camera")
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.FormSwitchDelegate {
                text: i18nc("@option:check", "Share my camera")
                checked: page.controller.cameraEnabled
                onToggled: page.controller.cameraEnabled = checked
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormComboBoxDelegate {
                id: cameraBox
                text: i18nc("@label:listbox", "Camera")
                enabled: page.controller.cameraEnabled && count > 0
                model: MediaDevices.cameras
                textRole: "name"
                valueRole: "id"
                displayText: count > 0 ? currentText : i18n("No camera found")
                onActivated: page.controller.cameraId = currentValue
                Component.onCompleted: {
                    const index = indexOfValue(page.controller.cameraId)
                    if (index >= 0) {
                        currentIndex = index
                    }
                }
            }
        }

        FormCard.FormHeader {
            Layout.fillWidth: true
            title: i18nc("@title:group", "Microphone")
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.FormSwitchDelegate {
                text: i18nc("@option:check", "Share my microphone")
                checked: page.controller.microphoneEnabled
                onToggled: page.controller.microphoneEnabled = checked
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormComboBoxDelegate {
                id: microphoneBox
                text: i18nc("@label:listbox", "Microphone")
                enabled: page.controller.microphoneEnabled && count > 0
                model: MediaDevices.microphones
                textRole: "name"
                valueRole: "id"
                displayText: count > 0 ? currentText : i18n("No microphone found")
                onActivated: page.controller.microphoneId = currentValue
                Component.onCompleted: {
                    const index = indexOfValue(page.controller.microphoneId)
                    if (index >= 0) {
                        currentIndex = index
                    }
                }
            }
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Warning
            text: page.controller.errorMessage
            visible: page.controller.errorMessage !== ""
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Information
            visible: true
            text: i18n("Audio and video are not sent yet, so you can join and chat but not be heard.")
        }
    }

    footer: QQC2.ToolBar {
        RowLayout {
            anchors.fill: parent

            Item {
                Layout.fillWidth: true
            }

            QQC2.Button {
                text: i18nc("@action:button", "Join")
                icon.name: "call-start-symbolic"
                enabled: page.controller.displayName.trim() !== "" && page.controller.serverUrl.trim() !== ""
                onClicked: page.joinRequested()
            }
        }
    }
}
