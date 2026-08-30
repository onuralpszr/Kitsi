// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

/**
 * One call control: a button that turns something on and off, and a smaller one
 * beside it for choosing which device it uses.
 *
 * Splitting the two apart is what lets somebody change microphone mid-sentence
 * without muting themselves to get at the list.
 */
RowLayout {
    id: control

    /** Whether the thing this controls is currently on. */
    required property bool active
    required property string activeIcon
    required property string inactiveIcon
    /** What the toggle does, used as its tooltip. */
    required property string text
    /** What the chooser does, used as its tooltip. */
    required property string chooseText
    /** The devices to offer, as the list of id and name maps MediaDevices hands out. */
    required property var devices
    /** The id of the device currently in use, so it can be shown as chosen. */
    required property string currentDevice

    signal toggled()
    signal deviceChosen(string id)

    spacing: 0

    QQC2.ToolButton {
        icon.name: control.active ? control.activeIcon : control.inactiveIcon
        display: QQC2.AbstractButton.IconOnly
        text: control.text
        onClicked: control.toggled()

        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
    }

    QQC2.ToolButton {
        icon.name: "arrow-up-symbolic"
        display: QQC2.AbstractButton.IconOnly
        text: control.chooseText
        // A list of one is not a choice, and an empty one is not worth offering.
        enabled: control.devices.length > 1
        opacity: enabled ? 1 : 0.4
        implicitWidth: Kirigami.Units.gridUnit * 1.5
        onClicked: deviceMenu.popup()

        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

        QQC2.Menu {
            id: deviceMenu

            Instantiator {
                model: control.devices

                delegate: QQC2.MenuItem {
                    required property var modelData

                    text: modelData.name
                    checkable: true
                    checked: modelData.id === control.currentDevice
                    onTriggered: control.deviceChosen(modelData.id)
                }

                onObjectAdded: (index, object) => deviceMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => deviceMenu.removeItem(object)
            }
        }
    }
}
