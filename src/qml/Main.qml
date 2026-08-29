// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.freedesktop.gstreamer.Qt6GLVideoItem

Kirigami.ApplicationWindow {
    id: root

    title: i18nc("@title:window", "Kitsi")

    minimumWidth: Kirigami.Units.gridUnit * 30
    minimumHeight: Kirigami.Units.gridUnit * 20
    width: Kirigami.Units.gridUnit * 46
    height: Kirigami.Units.gridUnit * 30

    pageStack.initialPage: Kirigami.Page {
        title: i18nc("@title", "Conference")
        padding: 0

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            GstGLQt6VideoItem {
                objectName: "videoItem"
                Layout.fillWidth: true
                Layout.fillHeight: true
            }

            Kirigami.InlineMessage {
                Layout.fillWidth: true
                Layout.margins: Kirigami.Units.smallSpacing
                visible: true
                type: Kirigami.MessageType.Information
                text: i18n("Rendering a test pattern. Conference support is not wired up yet.")
            }
        }
    }
}
