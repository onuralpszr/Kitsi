// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "screenportal.h"

#include <KLocalizedString>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QRandomGenerator>

#include <unistd.h>

#include "cameraportal.h"
#include "kitsi_media_debug.h"

namespace {
constexpr auto PortalService = "org.freedesktop.portal.Desktop";
constexpr auto PortalPath = "/org/freedesktop/portal/desktop";
constexpr auto ScreenCastInterface = "org.freedesktop.portal.ScreenCast";
constexpr auto SessionInterface = "org.freedesktop.portal.Session";
constexpr auto RequestInterface = "org.freedesktop.portal.Request";

/** Monitors and windows both, so the person is not made to choose the kind first. */
constexpr uint MonitorsAndWindows = 3;
/** Draw the pointer into the picture, which is what makes a demonstration readable. */
constexpr uint CursorEmbedded = 2;

QString randomToken()
{
    return QStringLiteral("kitsi%1").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
}
}

ScreenPortal::ScreenPortal(QObject *parent)
    : QObject(parent)
{
}

ScreenPortal::~ScreenPortal() { stopShare(); }

bool ScreenPortal::isSharing() const { return m_sharing; }

bool ScreenPortal::isAvailable()
{
    // Asked for through the properties interface rather than by reading the property
    // off an interface object. The portal does not describe itself when asked, so an
    // interface built from it looks empty and every property on it reads as nothing,
    // which would hide screen sharing on a desktop that offers it perfectly well.
    QDBusInterface properties(QLatin1String(PortalService), QLatin1String(PortalPath),
        QStringLiteral("org.freedesktop.DBus.Properties"), QDBusConnection::sessionBus());
    if (!properties.isValid()) {
        return false;
    }

    const QDBusReply<QVariant> reply = properties.call(
        QStringLiteral("Get"), QLatin1String(ScreenCastInterface), QStringLiteral("AvailableSourceTypes"));

    // The value says which kinds may be picked, so anything but nothing will do.
    return reply.isValid() && reply.value().toUInt() != 0;
}

QString ScreenPortal::listenForResponse(const char *slot)
{
    const QString token = randomToken();
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(QLatin1String(PortalService), CameraPortal::requestPathFor(bus.baseService(), token),
        QLatin1String(RequestInterface), QStringLiteral("Response"), this, slot);
    return token;
}

void ScreenPortal::requestShare()
{
    if (m_sharing) {
        Q_EMIT shareReady(m_fd, m_nodeId);
        return;
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        fail(i18n("The desktop portal is not reachable."));
        return;
    }

    // The session is named by us rather than by the portal, so that it can be
    // closed later without having to remember what came back.
    m_sessionToken = randomToken();

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), listenForResponse(SLOT(onSessionCreated(uint, QVariantMap))));
    options.insert(QStringLiteral("session_handle_token"), m_sessionToken);

    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(ScreenCastInterface), QStringLiteral("CreateSession"));
    call << options;

    const QDBusMessage reply = bus.call(call);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        fail(reply.errorMessage());
    }
}

void ScreenPortal::onSessionCreated(uint response, const QVariantMap &results)
{
    if (response != 0) {
        fail(i18n("The desktop would not open a sharing session."));
        return;
    }

    m_sessionHandle = results.value(QStringLiteral("session_handle")).toString();
    if (m_sessionHandle.isEmpty()) {
        fail(i18n("The desktop returned no sharing session."));
        return;
    }

    // Told once, so that the picture stops being read the moment the desktop takes
    // it back rather than the next time something asks for a frame.
    QDBusConnection::sessionBus().connect(QLatin1String(PortalService), m_sessionHandle,
        QLatin1String(SessionInterface), QStringLiteral("Closed"), this, SLOT(onSessionClosed()));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), listenForResponse(SLOT(onSourcesSelected(uint, QVariantMap))));
    options.insert(QStringLiteral("types"), MonitorsAndWindows);
    options.insert(QStringLiteral("multiple"), false);
    options.insert(QStringLiteral("cursor_mode"), CursorEmbedded);

    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(ScreenCastInterface), QStringLiteral("SelectSources"));
    call << QDBusObjectPath(m_sessionHandle) << options;

    const QDBusMessage reply = QDBusConnection::sessionBus().call(call);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        fail(reply.errorMessage());
    }
}

void ScreenPortal::onSourcesSelected(uint response, const QVariantMap &results)
{
    Q_UNUSED(results)

    if (response != 0) {
        fail(i18n("Sharing was not set up."));
        return;
    }

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), listenForResponse(SLOT(onStarted(uint, QVariantMap))));

    // No parent window is given. Kitsi has no native handle to hand over here, and
    // the portal is content to place the picker itself.
    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(ScreenCastInterface), QStringLiteral("Start"));
    call << QDBusObjectPath(m_sessionHandle) << QString() << options;

    const QDBusMessage reply = QDBusConnection::sessionBus().call(call);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        fail(reply.errorMessage());
    }
}

void ScreenPortal::onStarted(uint response, const QVariantMap &results)
{
    if (response != 0) {
        // One of these is the person changing their mind, which is not a fault.
        forgetSession();
        Q_EMIT shareFailed(response == 1 ? i18n("Sharing was cancelled.") : i18n("Sharing was not started."));
        return;
    }

    // streams is a(ua{sv}): a node id and its properties, one per chosen thing.
    const QDBusArgument streams = results.value(QStringLiteral("streams")).value<QDBusArgument>();
    uint nodeId = 0;
    bool found = false;

    streams.beginArray();
    while (!streams.atEnd()) {
        streams.beginStructure();
        uint id = 0;
        QVariantMap properties;
        streams >> id >> properties;
        streams.endStructure();

        if (!found) {
            nodeId = id;
            found = true;
        }
    }
    streams.endArray();

    if (!found) {
        fail(i18n("The desktop shared nothing."));
        return;
    }

    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(ScreenCastInterface), QStringLiteral("OpenPipeWireRemote"));
    call << QDBusObjectPath(m_sessionHandle) << QVariantMap();

    const QDBusMessage reply = QDBusConnection::sessionBus().call(call);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
        fail(i18n("The desktop would not open a connection to the shared picture."));
        return;
    }

    const QDBusUnixFileDescriptor descriptor = reply.arguments().constFirst().value<QDBusUnixFileDescriptor>();
    if (!descriptor.isValid()) {
        fail(i18n("The desktop returned an unusable connection."));
        return;
    }

    // The wrapper closes the descriptor it holds, so a copy is kept instead.
    m_fd = ::dup(descriptor.fileDescriptor());
    m_nodeId = nodeId;
    m_sharing = true;

    qCDebug(KITSI_MEDIA) << "The desktop is sharing node" << nodeId;
    Q_EMIT shareReady(m_fd, m_nodeId);
}

void ScreenPortal::onSessionClosed()
{
    if (!m_sharing) {
        return;
    }

    qCDebug(KITSI_MEDIA) << "The desktop took the shared picture back";
    forgetSession();
    Q_EMIT shareStopped();
}

void ScreenPortal::stopShare()
{
    if (m_sessionHandle.isEmpty()) {
        return;
    }

    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(PortalService), m_sessionHandle, QLatin1String(SessionInterface), QStringLiteral("Close"));
    QDBusConnection::sessionBus().asyncCall(call);

    forgetSession();
}

void ScreenPortal::forgetSession()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_nodeId = 0;
    m_sharing = false;
    m_sessionHandle.clear();
    m_sessionToken.clear();
}

void ScreenPortal::fail(const QString &reason)
{
    qCWarning(KITSI_MEDIA) << "Screen sharing failed:" << reason;
    forgetSession();
    Q_EMIT shareFailed(reason);
}
