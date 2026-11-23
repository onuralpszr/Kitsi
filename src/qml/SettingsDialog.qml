// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.formcard as FormCard
import org.kde.kirigamiaddons.components as Components
import org.kde.kitsi

/**
 * Who you are and which devices you use, changeable during a call.
 *
 * Everything here takes effect as it is typed rather than on closing: the name and
 * the picture go out as presence, and the devices are switched underneath the call.
 * There is nothing to confirm, so there is no OK button to press.
 */
Kirigami.Dialog {
    id: dialog

    required property var controller

    title: i18nc("@title:window", "Settings")
    preferredWidth: Kirigami.Units.gridUnit * 26
    standardButtons: Kirigami.Dialog.Close

    ColumnLayout {
        spacing: 0

        FormCard.FormHeader {
            Layout.fillWidth: true
            title: i18nc("@title:group", "Profile")
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.AbstractFormDelegate {
                Layout.fillWidth: true
                background: null

                contentItem: RowLayout {
                    spacing: Kirigami.Units.largeSpacing

                    Components.Avatar {
                        Layout.preferredWidth: Kirigami.Units.gridUnit * 3
                        Layout.preferredHeight: Kirigami.Units.gridUnit * 3
                        name: dialog.controller.displayName
                        source: dialog.controller.avatarUrl
                    }

                    QQC2.Label {
                        Layout.fillWidth: true
                        text: dialog.controller.avatarUrl !== ""
                            ? i18n("This is how others see you.")
                            : i18n("Add an email address to show your Gravatar instead of your initials.")
                        wrapMode: Text.Wrap
                        opacity: 0.7
                    }
                }
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormTextFieldDelegate {
                label: i18nc("@label:textbox", "Your name")
                text: dialog.controller.displayName
                onTextChanged: dialog.controller.displayName = text
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormTextFieldDelegate {
                label: i18nc("@label:textbox", "Gravatar email")
                placeholderText: "you@example.org"
                text: dialog.controller.email
                onTextChanged: dialog.controller.email = text
                statusMessage: i18n("Used only to find your picture. It is not shown to anyone.")
                status: Kirigami.MessageType.Information
            }
        }

        FormCard.FormHeader {
            Layout.fillWidth: true
            title: i18nc("@title:group", "Audio")
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.FormComboBoxDelegate {
                text: i18nc("@label:listbox", "Microphone")
                model: MediaDevices.microphones
                textRole: "name"
                valueRole: "id"
                enabled: count > 0
                displayText: count > 0 ? currentText : i18n("No microphone found")
                onActivated: dialog.controller.microphoneId = currentValue
                Component.onCompleted: {
                    const index = indexOfValue(dialog.controller.microphoneId)
                    if (index >= 0) {
                        currentIndex = index
                    }
                }
            }
        }

        FormCard.FormHeader {
            Layout.fillWidth: true
            title: i18nc("@title:group", "Video")
        }

        FormCard.FormCard {
            Layout.fillWidth: true

            FormCard.FormComboBoxDelegate {
                text: i18nc("@label:listbox", "Camera")
                model: MediaDevices.cameras
                textRole: "name"
                valueRole: "id"
                enabled: count > 0
                displayText: count > 0 ? currentText : i18n("No camera found")
                onActivated: dialog.controller.cameraId = currentValue
                Component.onCompleted: {
                    const index = indexOfValue(dialog.controller.cameraId)
                    if (index >= 0) {
                        currentIndex = index
                    }
                }
            }

            FormCard.FormDelegateSeparator {}

            FormCard.FormComboBoxDelegate {
                text: i18nc("@label:listbox", "Frame rate")
                description: i18n("A lower rate uses less of your connection and processor, which suits a shared screen.")
                model: [
                    { text: i18nc("@item:inlistbox frames per second", "%1 fps", 5), value: 5 },
                    { text: i18nc("@item:inlistbox frames per second", "%1 fps", 15), value: 15 },
                    { text: i18nc("@item:inlistbox frames per second", "%1 fps", 30), value: 30 },
                ]
                textRole: "text"
                valueRole: "value"
                onActivated: dialog.controller.frameRate = currentValue
                Component.onCompleted: currentIndex = Math.max(0, indexOfValue(dialog.controller.frameRate))
            }
        }
    }
}
