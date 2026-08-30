// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDomElement>
#include <QObject>
#include <QUrl>

class QWebSocket;

/**
 * An XMPP connection over a WebSocket, as defined by RFC 7395.
 *
 * Jitsi only offers XMPP over WebSocket and BOSH, and every deployment prefers the
 * WebSocket. The framing is a gift compared to the usual TCP transport: each frame
 * carries one complete XML element, so there is no partial stream to reassemble and
 * no incremental parser to write.
 *
 * This class owns framing only. Authentication and binding live in XmppClient.
 */
class XmppSocket : public QObject
{
    Q_OBJECT

public:
    explicit XmppSocket(QObject *parent = nullptr);
    ~XmppSocket() override;

    void open(const QUrl &url, const QString &domain);
    void close();
    bool isOpen() const;

    /** Sends one already serialised stanza. */
    void sendFrame(const QString &xml);

    /** Sends the RFC 7395 stream open frame, also used to restart after SASL. */
    void sendStreamOpen();

Q_SIGNALS:
    /** The server answered our stream open. */
    void streamOpened();
    /** A stanza or stream level element arrived. */
    void elementReceived(const QDomElement &element);
    /** Every frame in both directions, for the protocol dump. */
    void frameLogged(bool outgoing, const QString &xml);
    void errorOccurred(const QString &message);
    void closed();

private:
    void handleTextMessage(const QString &message);

    QWebSocket *m_socket = nullptr;
    QString m_domain;
    /** Set while we are the ones hanging up, so the close is not reported as a fault. */
    bool m_closing = false;
};
