// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include "portal/cameraportal.h"

/*
 * The portal answers on an object path it derives from the caller's bus name, and
 * the client has to subscribe to that path before making the call or it can miss an
 * immediate reply. Getting the derivation wrong means the request simply hangs, so
 * it is worth pinning down.
 */
class CameraPortalTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void buildsTheRequestPath_data()
    {
        QTest::addColumn<QString>("baseService");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("expected");

        // This is the shape a live portal returned on a real session.
        QTest::newRow("real reply") << QStringLiteral(":1.1907") << QStringLiteral("kitsitest1")
                                    << QStringLiteral("/org/freedesktop/portal/desktop/request/1_1907/kitsitest1");

        QTest::newRow("several dots") << QStringLiteral(":1.23.45") << QStringLiteral("tok")
                                      << QStringLiteral("/org/freedesktop/portal/desktop/request/1_23_45/tok");

        // Defensive: a name without the leading colon must not lose a character.
        QTest::newRow("no leading colon") << QStringLiteral("1.5") << QStringLiteral("tok")
                                          << QStringLiteral("/org/freedesktop/portal/desktop/request/1_5/tok");
    }

    void buildsTheRequestPath()
    {
        QFETCH(QString, baseService);
        QFETCH(QString, token);
        QFETCH(QString, expected);

        QCOMPARE(CameraPortal::requestPathFor(baseService, token), expected);
    }

    void reportsSandboxStateWithoutCrashing()
    {
        // Only that it answers. The value depends on where the tests run.
        const bool sandboxed = CameraPortal::isSandboxed();
        QVERIFY(sandboxed == true || sandboxed == false);
    }

    void startsWithNoDescriptor()
    {
        CameraPortal portal;
        QCOMPARE(portal.pipeWireFd(), -1);
    }
};

QTEST_GUILESS_MAIN(CameraPortalTest)
#include "cameraportaltest.moc"
