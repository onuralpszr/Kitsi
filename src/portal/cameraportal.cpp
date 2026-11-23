// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cameraportal.h"

#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QRandomGenerator>

#include <unistd.h>

#include "kitsi_media_debug.h"

namespace {
constexpr auto PortalService = "org.freedesktop.portal.Desktop";
constexpr auto PortalPath = "/org/freedesktop/portal/desktop";
constexpr auto CameraInterface = "org.freedesktop.portal.Camera";
constexpr auto RequestInterface = "org.freedesktop.portal.Request";

QString randomToken()
{
    return QStringLiteral("kitsi%1").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
}
}

QString CameraPortal::requestPathFor(const QString &baseService, const QString &token)
{
    // A unique name like :1.1907 becomes 1_1907 in the object path.
    QString sender = baseService;
    if (sender.startsWith(QLatin1Char(':'))) {
        sender.remove(0, 1);
    }
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));

    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

CameraPortal::CameraPortal(QObject *parent)
    : QObject(parent)
{
}

CameraPortal::~CameraPortal()
{
    if (m_fd >= 0) {
        ::close(m_fd);
    }
}

bool CameraPortal::isSandboxed()
{
    return QFile::exists(QStringLiteral("/.flatpak-info")) || qEnvironmentVariableIsSet("SNAP");
}

bool CameraPortal::isAvailable()
{
    QDBusInterface properties(QLatin1String(PortalService), QLatin1String(PortalPath),
        QStringLiteral("org.freedesktop.DBus.Properties"), QDBusConnection::sessionBus());
    if (!properties.isValid()) {
        return false;
    }

    const QDBusReply<QVariant> reply
        = properties.call(QStringLiteral("Get"), QLatin1String(CameraInterface), QStringLiteral("IsCameraPresent"));
    return reply.isValid() && reply.value().toBool();
}

int CameraPortal::pipeWireFd() const { return m_fd; }

void CameraPortal::requestAccess()
{
    if (m_granted && m_fd >= 0) {
        Q_EMIT accessGranted();
        return;
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        Q_EMIT accessDenied(i18n("The desktop portal is not reachable."));
        return;
    }

    // The reply object path is predictable, so subscribe before making the call to
    // avoid missing an immediate answer.
    const QString token = randomToken();
    m_requestPath = requestPathFor(bus.baseService(), token);

    bus.connect(QLatin1String(PortalService), m_requestPath, QLatin1String(RequestInterface),
        QStringLiteral("Response"), this, SLOT(onResponse(uint, QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);

    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(CameraInterface), QStringLiteral("AccessCamera"));
    call << options;

    const QDBusMessage reply = bus.call(call);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        qCWarning(KITSI_MEDIA) << "Camera portal refused the request:" << reply.errorMessage();
        Q_EMIT accessDenied(reply.errorMessage());
    }
}

void CameraPortal::onResponse(uint response, const QVariantMap &results)
{
    Q_UNUSED(results)

    QDBusConnection::sessionBus().disconnect(QLatin1String(PortalService), m_requestPath,
        QLatin1String(RequestInterface), QStringLiteral("Response"), this, SLOT(onResponse(uint, QVariantMap)));

    // 0 is success, 1 is the user cancelling, 2 is the request ending some other way.
    if (response != 0) {
        Q_EMIT accessDenied(
            response == 1 ? i18n("Camera access was declined.") : i18n("The camera request was closed."));
        return;
    }

    takeFirstRemote();
}

int CameraPortal::openRemote() const
{
    QDBusMessage call = QDBusMessage::createMethodCall(QLatin1String(PortalService), QLatin1String(PortalPath),
        QLatin1String(CameraInterface), QStringLiteral("OpenPipeWireRemote"));
    call << QVariantMap();

    const QDBusMessage reply = QDBusConnection::sessionBus().call(call);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        qCWarning(KITSI_MEDIA) << "The camera portal would not open a connection:" << reply.errorMessage();
        return -1;
    }

    const QList<QVariant> arguments = reply.arguments();
    if (arguments.isEmpty()) {
        qCWarning(KITSI_MEDIA) << "The camera portal returned no connection";
        return -1;
    }

    const QDBusUnixFileDescriptor descriptor = arguments.constFirst().value<QDBusUnixFileDescriptor>();
    if (!descriptor.isValid()) {
        qCWarning(KITSI_MEDIA) << "The camera portal returned an unusable connection";
        return -1;
    }

    // The wrapper closes the descriptor it holds, so the caller gets a copy.
    return ::dup(descriptor.fileDescriptor());
}

void CameraPortal::takeFirstRemote()
{
    const int fd = openRemote();
    if (fd < 0) {
        Q_EMIT accessDenied(i18n("The portal did not return a camera connection."));
        return;
    }

    if (m_fd >= 0) {
        ::close(m_fd);
    }

    // This one is kept only as proof that access was granted. Anything that
    // actually captures asks for a connection of its own.
    m_fd = fd;
    m_granted = true;
    qCDebug(KITSI_MEDIA) << "Camera portal granted access";
    Q_EMIT accessGranted();
}
