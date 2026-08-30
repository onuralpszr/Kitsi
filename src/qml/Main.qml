// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import org.kde.kirigami as Kirigami
import org.kde.kitsi

Kirigami.ApplicationWindow {
    id: root

    // QQmlApplicationEngine does not show windows on its own, so without this the
    // application starts, runs, and draws nothing anyone can see.
    visible: true

    title: conference.state === ConferenceController.Joined && conference.roomName !== ""
        ? i18nc("@title:window room name", "%1 - Kitsi", conference.roomName)
        : i18nc("@title:window", "Kitsi")

    minimumWidth: Kirigami.Units.gridUnit * 34
    minimumHeight: Kirigami.Units.gridUnit * 26
    width: Kirigami.Units.gridUnit * 52
    height: Kirigami.Units.gridUnit * 34

    // Not called "controller": each page has a property of that name, and inside a
    // Component the page is the component root, so the name would resolve to the
    // page's own empty property rather than to this.
    ConferenceController {
        id: conference
    }

    pageStack.initialPage: prejoinPage

    Component {
        id: prejoinPage

        PrejoinPage {
            controller: conference
            onJoinRequested: {
                conference.join()
                root.pageStack.replace(conferencePage)
            }
        }
    }

    Component {
        id: conferencePage

        ConferencePage {
            controller: conference
            onLeaveRequested: {
                conference.leave()
                root.pageStack.replace(prejoinPage)
            }
        }
    }
}
