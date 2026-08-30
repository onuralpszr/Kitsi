// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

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

    Component.onCompleted: {
        page.controller.startPreview(selfView)
        // A form delegate takes the focus as it is created and the flickable
        // obligingly scrolls it into view, pushing the camera and anything the
        // application has to say off the top of the page. Holding the focus here
        // means there is nothing for it to scroll to.
        page.forceActiveFocus()
    }

    // Whatever the layout settles on, the top of the page is where it should start.
    onFlickableChanged: if (page.flickable) {
        page.flickable.contentY = 0
    }

    Component.onDestruction: page.controller.stopPreview(selfView)

    ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        // First thing on the page, so a camera that will not start is not something
        // you have to go looking for.
        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: page.controller.errorMessage !== ""
                ? Kirigami.MessageType.Warning
                : Kirigami.MessageType.Information
            text: page.controller.errorMessage !== ""
                ? page.controller.errorMessage
                : page.controller.statusMessage
            visible: text !== ""
        }

        // Self view. The camera never leaves this machine until you join.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(width * 9 / 16)
            Layout.maximumHeight: Kirigami.Units.gridUnit * 14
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
                source: "camera-off-symbolic"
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
                id: emailField
                label: i18nc("@label:textbox", "Email for your picture (optional)")
                placeholderText: "you@example.org"
                text: page.controller.email
                onTextChanged: page.controller.email = text
                // Nobody in the room is shown this. It is only used to look up a
                // Gravatar, the same way the web client does.
                statusMessage: i18n("Used only to find your Gravatar. It is not shown to anyone.")
                status: Kirigami.MessageType.Information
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
