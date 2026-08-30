// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

/**
 * Camera access through xdg-desktop-portal.
 *
 * Inside a sandbox this is the only way to reach a camera at all, and outside one
 * it is still the honest path, because it asks the user rather than opening the
 * device behind their back. The portal hands back a PipeWire file descriptor which
 * pipewiresrc consumes directly.
 */
class CameraPortal : public QObject
{
    Q_OBJECT

public:
    explicit CameraPortal(QObject *parent = nullptr);
    ~CameraPortal() override;

    /** Whether the portal service is reachable and reports a camera. */
    static bool isAvailable();

    /** Whether the application is running inside a sandbox, where the portal is mandatory. */
    static bool isSandboxed();

    /**
     * Asks the user for camera access. Emits accessGranted or accessDenied.
     *
     * Calling this again once access has been granted reuses the earlier answer,
     * so it is cheap to call before every preview.
     */
    void requestAccess();

    /** The PipeWire descriptor, or -1 when access has not been granted. */
    int pipeWireFd() const;

    /**
     * Opens a further connection to the cameras access was granted to, returning a
     * descriptor the caller owns and must close, or -1.
     *
     * Every capture element needs a connection of its own. Handing two of them
     * copies of one descriptor gives them the same socket to speak PipeWire's
     * protocol over, and neither of them can then be understood.
     */
    int openRemote() const;

    /**
     * The object path the portal will answer a request on.
     *
     * The portal derives it from the caller's unique bus name, so it can be worked
     * out ahead of the call and subscribed to before the answer can arrive.
     */
    static QString requestPathFor(const QString &baseService, const QString &token);

Q_SIGNALS:
    void accessGranted();
    void accessDenied(const QString &reason);

private Q_SLOTS:
    // Connected by name through the D-Bus string based connect, so it must be a slot.
    void onResponse(uint response, const QVariantMap &results);

private:
    void takeFirstRemote();

    int m_fd = -1;
    bool m_granted = false;
    QString m_requestPath;
};
