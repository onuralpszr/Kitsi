// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDomElement>
#include <QHash>
#include <QObject>
#include <QUrl>

#include <functional>

class QTimer;
class XmppSocket;

/**
 * Drives an anonymous XMPP session: stream open, SASL ANONYMOUS, stream restart,
 * resource binding, and answering the capability queries Jitsi's focus sends us.
 *
 * Only the pieces Jitsi actually needs are implemented. There is no roster, no
 * presence subscription and no message archive.
 */
class XmppClient : public QObject
{
    Q_OBJECT

public:
    using IqHandler = std::function<void(const QDomElement &)>;

    explicit XmppClient(QObject *parent = nullptr);

    /**
     * The features we advertise over XEP-0030. The focus branches on this list, so
     * it is how we tell Jitsi which parts of the protocol to leave us out of. See
     * the README for what each withheld feature saves us.
     */
    static QStringList advertisedFeatures();

    void connectToRoom(const QUrl &websocketUrl, const QString &domain);
    void disconnectFromServer();

    QString jid() const;
    QString domain() const;

    /** Sends an IQ and invokes @p handler with the reply. */
    void sendIq(const QString &to, const QString &type, const QString &payload, IqHandler handler);
    void sendFrame(const QString &xml);

    static QString escape(const QString &text);
    static QString randomId(int bytes = 8);

    /** The XEP-0115 node we publish our capabilities under. */
    static QString capsNode();
    /** The XEP-0115 verification hash for advertisedFeatures(). */
    static QString capsHash();

Q_SIGNALS:
    /** Binding succeeded and the session is usable. */
    void connected(const QString &jid);
    void elementReceived(const QDomElement &element);
    void frameLogged(bool outgoing, const QString &xml);
    void errorOccurred(const QString &message);
    void disconnected();

private:
    void onStreamOpened();
    void onElement(const QDomElement &element);
    void handleFeatures(const QDomElement &features);
    void handleIq(const QDomElement &iq);
    void replyToDiscoInfo(const QDomElement &iq);
    void bindResource();
    /** Reassures the server we are still here, so it does not hang up on us. */
    void sendPing();

    XmppSocket *m_socket = nullptr;
    QTimer *m_pingTimer = nullptr;
    QString m_domain;
    QString m_jid;
    bool m_authenticated = false;
    QHash<QString, IqHandler> m_pendingIqs;
};
