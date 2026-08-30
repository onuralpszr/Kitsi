// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "xmppsocket.h"

#include <QDomDocument>
#include <QNetworkRequest>
#include <QWebSocket>
#include <QWebSocketHandshakeOptions>

#include "kitsi_xmpp_debug.h"

namespace {
constexpr auto FramingNamespace = "urn:ietf:params:xml:ns:xmpp-framing";

/**
 * What to tell somebody when the connection fails.
 *
 * Qt's own wording describes a socket, and a person in a call does not have one of
 * those. What they have is a conference that stopped working, and a useful message
 * says which part of it went wrong rather than which function reported it.
 */
QString explain(QAbstractSocket::SocketError error)
{
    switch (error) {
    case QAbstractSocket::HostNotFoundError:
    case QAbstractSocket::ConnectionRefusedError:
        return XmppSocket::tr("That conference server could not be reached. Check the address and your connection.");
    case QAbstractSocket::SocketTimeoutError:
        return XmppSocket::tr("The conference server is not answering.");
    case QAbstractSocket::SslHandshakeFailedError:
        return XmppSocket::tr("The connection to the conference server could not be secured.");
    case QAbstractSocket::RemoteHostClosedError:
        return XmppSocket::tr("The conference server ended the connection.");
    default:
        return XmppSocket::tr("The connection to the conference was interrupted.");
    }
}
}

XmppSocket::XmppSocket(QObject *parent)
    : QObject(parent)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    connect(m_socket, &QWebSocket::connected, this, &XmppSocket::sendStreamOpen);
    connect(m_socket, &QWebSocket::textMessageReceived, this, &XmppSocket::handleTextMessage);
    connect(m_socket, &QWebSocket::disconnected, this, &XmppSocket::closed);
    connect(m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        // The precise wording is worth keeping, but in the log rather than in front
        // of somebody who is only trying to join a call.
        qCWarning(KITSI_XMPP) << "Web socket error:" << m_socket->errorString();

        // Hanging up closes the socket, and being told that it closed is not news.
        if (m_closing) {
            return;
        }
        Q_EMIT errorOccurred(explain(error));
    });
}

XmppSocket::~XmppSocket() = default;

void XmppSocket::open(const QUrl &url, const QString &domain)
{
    m_domain = domain;
    m_closing = false;
    qCDebug(KITSI_XMPP) << "Opening" << url.toString();

    QNetworkRequest request(url);
    // Prosody rejects the upgrade with 501 unless the Origin looks like the
    // deployment's own web client.
    QUrl origin;
    origin.setScheme(QStringLiteral("https"));
    origin.setHost(url.host());
    request.setRawHeader(QByteArrayLiteral("Origin"), origin.toString().toUtf8());

    // RFC 7395 requires the xmpp subprotocol, and Prosody will not upgrade without it.
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({ QStringLiteral("xmpp") });

    m_socket->open(request, options);
}

void XmppSocket::close()
{
    m_closing = true;
    if (m_socket->state() == QAbstractSocket::ConnectedState) {
        sendFrame(QStringLiteral("<close xmlns='%1'/>").arg(QLatin1String(FramingNamespace)));
    }
    m_socket->close();
}

bool XmppSocket::isOpen() const { return m_socket->state() == QAbstractSocket::ConnectedState; }

void XmppSocket::sendStreamOpen()
{
    sendFrame(
        QStringLiteral("<open xmlns='%1' to='%2' version='1.0'/>").arg(QLatin1String(FramingNamespace), m_domain));
}

void XmppSocket::sendFrame(const QString &xml)
{
    Q_EMIT frameLogged(true, xml);
    m_socket->sendTextMessage(xml);
}

void XmppSocket::handleTextMessage(const QString &message)
{
    Q_EMIT frameLogged(false, message);

    QDomDocument document;
    const auto result = document.setContent(message, QDomDocument::ParseOption::UseNamespaceProcessing);
    if (!result) {
        qCWarning(KITSI_XMPP) << "Received a frame that is not valid XML:" << result.errorMessage;
        Q_EMIT errorOccurred(tr("The conference server sent something Kitsi could not read."));
        return;
    }

    const QDomElement element = document.documentElement();
    if (element.namespaceURI() == QLatin1String(FramingNamespace)) {
        if (element.tagName() == QLatin1String("open")) {
            Q_EMIT streamOpened();
        } else if (element.tagName() == QLatin1String("close")) {
            Q_EMIT closed();
        }
        return;
    }

    Q_EMIT elementReceived(element);
}
