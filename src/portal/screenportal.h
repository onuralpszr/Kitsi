// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

/**
 * A screen or a window to share, chosen through xdg-desktop-portal.
 *
 * The portal is the only way to ask for this on Wayland, and it is the right way
 * on X11 too: the picker belongs to the desktop, so KDE shows the KDE one and
 * GNOME shows the GNOME one, and the person chooses what to give away rather than
 * being asked to trust us with all of it.
 *
 * Getting there takes four conversations with the portal, each answered on its own
 * object path: open a session, say what kinds of thing may be picked, let the
 * person pick, and finally ask for a PipeWire connection to what they picked.
 */
class ScreenPortal : public QObject
{
    Q_OBJECT

public:
    explicit ScreenPortal(QObject *parent = nullptr);
    ~ScreenPortal() override;

    /** Whether the desktop offers screen casting at all. */
    static bool isAvailable();

    /** Opens the desktop's own picker. Emits shareReady or shareFailed. */
    void requestShare();

    /** Hands the shared stream back, closing the session. */
    void stopShare();

    /** Whether a stream is currently being shared. */
    bool isSharing() const;

Q_SIGNALS:
    /**
     * A stream is ready to be read.
     *
     * @p fd is a PipeWire connection the caller owns and must close, and @p nodeId
     * names the stream to read from it.
     */
    void shareReady(int fd, uint nodeId);
    /** Nothing will be shared, and why. Cancelling the picker comes through here. */
    void shareFailed(const QString &reason);
    /** The desktop took the stream back, usually because the person stopped it. */
    void shareStopped();

private Q_SLOTS:
    // Connected by name through the D-Bus string based connect, so these have to
    // be slots. One per step, because each step is answered on its own path.
    void onSessionCreated(uint response, const QVariantMap &results);
    void onSourcesSelected(uint response, const QVariantMap &results);
    void onStarted(uint response, const QVariantMap &results);
    void onSessionClosed();

private:
    /** Subscribes to the reply for a step and returns the token it will carry. */
    QString listenForResponse(const char *slot);
    void fail(const QString &reason);
    void forgetSession();

    QString m_sessionHandle;
    QString m_sessionToken;
    uint m_nodeId = 0;
    int m_fd = -1;
    bool m_sharing = false;
};
