// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import org.kde.kirigami as Kirigami
import org.kde.kitsi

Kirigami.ApplicationWindow {
    id: root

    // QQmlApplicationEngine does not show windows on its own, so without this the
    // application starts, runs, and draws nothing anyone can see.
    visible: true

    title: controller.state === ConferenceController.Joined && controller.roomName !== ""
        ? i18nc("@title:window room name", "%1 - Kitsi", controller.roomName)
        : i18nc("@title:window", "Kitsi")

    minimumWidth: Kirigami.Units.gridUnit * 34
    minimumHeight: Kirigami.Units.gridUnit * 26
    width: Kirigami.Units.gridUnit * 52
    height: Kirigami.Units.gridUnit * 34

    ConferenceController {
        id: controller
    }

    pageStack.initialPage: PrejoinPage {
        controller: controller
        onJoinRequested: {
            controller.join()
            root.pageStack.push(conferencePage)
        }
    }

    Component {
        id: conferencePage

        ConferencePage {
            controller: controller
            onLeaveRequested: {
                controller.leave()
                root.pageStack.pop()
            }
        }
    }
}
