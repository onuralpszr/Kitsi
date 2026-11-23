// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "xmppclient.h"

#include <KLocalizedString>

#include <QTimer>

#include <QCryptographicHash>
#include <QRandomGenerator>

#include "kitsi_xmpp_debug.h"
#include "xmppsocket.h"

namespace {
constexpr auto StreamsNamespace = "http://etherx.jabber.org/streams";
constexpr auto SaslNamespace = "urn:ietf:params:xml:ns:xmpp-sasl";
constexpr auto BindNamespace = "urn:ietf:params:xml:ns:xmpp-bind";
constexpr auto PingNamespace = "urn:xmpp:ping";
/**
 * How often to tell the server we are still here, in milliseconds.
 *
 * A conference can go a long time with nothing to say, and a websocket that says
 * nothing looks abandoned: the server closes it and the call ends for no reason
 * anybody in it can see. Jitsi's own client pings every ten seconds; twice that is
 * still comfortably inside the timeouts and half the traffic.
 */
constexpr int PingInterval = 20000;
constexpr auto DiscoInfoNamespace = "http://jabber.org/protocol/disco#info";
}

XmppClient::XmppClient(QObject *parent)
    : QObject(parent)
    , m_socket(new XmppSocket(this))
    , m_pingTimer(new QTimer(this))
{
    m_pingTimer->setInterval(PingInterval);
    connect(m_pingTimer, &QTimer::timeout, this, &XmppClient::sendPing);

    connect(m_socket, &XmppSocket::streamOpened, this, &XmppClient::onStreamOpened);
    connect(m_socket, &XmppSocket::elementReceived, this, &XmppClient::onElement);
    connect(m_socket, &XmppSocket::frameLogged, this, &XmppClient::frameLogged);
    connect(m_socket, &XmppSocket::errorOccurred, this, &XmppClient::errorOccurred);
    connect(m_socket, &XmppSocket::closed, this, [this]() {
        m_pingTimer->stop();
        m_authenticated = false;
        Q_EMIT disconnected();
    });
}

QStringList XmppClient::advertisedFeatures()
{
    // Withheld on purpose: dtls-sctp (the Colibri WebSocket replaces the data
    // channel), ssrc-rewriting-1, json-encoded-sources, receive-multiple-video-streams
    // and e2ee. Each one the focus would otherwise switch on costs real work.
    return {
        QStringLiteral("http://jabber.org/protocol/disco#info"),
        QStringLiteral("urn:xmpp:jingle:1"),
        QStringLiteral("urn:xmpp:jingle:apps:rtp:1"),
        QStringLiteral("urn:xmpp:jingle:apps:rtp:audio"),
        QStringLiteral("urn:xmpp:jingle:apps:rtp:video"),
        QStringLiteral("urn:xmpp:jingle:transports:ice-udp:1"),
        QStringLiteral("urn:xmpp:jingle:apps:dtls:0"),
        QStringLiteral("urn:ietf:rfc:5761"),
        QStringLiteral("urn:ietf:rfc:5888"),
        QStringLiteral("urn:ietf:rfc:4588"),
        QStringLiteral("http://jitsi.org/tcc"),
        QStringLiteral("http://jitsi.org/source-name"),
    };
}

void XmppClient::connectToRoom(const QUrl &websocketUrl, const QString &domain)
{
    m_domain = domain;
    m_authenticated = false;
    m_jid.clear();
    m_socket->open(websocketUrl, domain);
}

void XmppClient::disconnectFromServer()
{
    m_pingTimer->stop();
    m_socket->close();
}

QString XmppClient::jid() const { return m_jid; }

QString XmppClient::domain() const { return m_domain; }

QString XmppClient::escape(const QString &text)
{
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    out.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
    return out;
}

QString XmppClient::randomId(int bytes)
{
    QString id;
    id.reserve(bytes * 2);
    for (int i = 0; i < bytes; ++i) {
        id += QStringLiteral("%1").arg(QRandomGenerator::global()->bounded(256), 2, 16, QLatin1Char('0'));
    }
    return id;
}

QString XmppClient::capsNode() { return QStringLiteral("https://github.com/onuralpszr/Kitsi"); }

QString XmppClient::capsHash()
{
    // XEP-0115: concatenate the sorted identities then the sorted features, each
    // terminated by '<', then take the base64 of the SHA-1. The focus verifies
    // this, so a made up value would get our real feature list ignored.
    QString input = QStringLiteral("client/pc//Kitsi<");

    QStringList features = advertisedFeatures();
    features.sort();
    for (const QString &feature : std::as_const(features)) {
        input += feature + QLatin1Char('<');
    }

    const QByteArray digest = QCryptographicHash::hash(input.toUtf8(), QCryptographicHash::Sha1);
    return QString::fromLatin1(digest.toBase64());
}

void XmppClient::sendFrame(const QString &xml) { m_socket->sendFrame(xml); }

void XmppClient::sendIq(const QString &to, const QString &type, const QString &payload, IqHandler handler)
{
    const QString id = randomId();
    if (handler) {
        m_pendingIqs.insert(id, std::move(handler));
    }

    QString iq = QStringLiteral("<iq xmlns='jabber:client' id='%1' type='%2'").arg(id, type);
    if (!to.isEmpty()) {
        iq += QStringLiteral(" to='%1'").arg(escape(to));
    }
    iq += QStringLiteral(">%1</iq>").arg(payload);

    sendFrame(iq);
}

void XmppClient::onStreamOpened()
{
    // The server sends its features right after, so there is nothing to do until
    // that arrives.
}

void XmppClient::onElement(const QDomElement &element)
{
    const QString tag = element.tagName();
    const QString ns = element.namespaceURI();

    if (tag == QLatin1String("features") && ns == QLatin1String(StreamsNamespace)) {
        handleFeatures(element);
        return;
    }

    if (ns == QLatin1String(SaslNamespace)) {
        if (tag == QLatin1String("success")) {
            m_authenticated = true;
            // SASL success requires a stream restart before anything else.
            m_socket->sendStreamOpen();
        } else if (tag == QLatin1String("failure")) {
            Q_EMIT errorOccurred(i18n("The conference server refused to let Kitsi in without an account."));
        }
        return;
    }

    if (tag == QLatin1String("iq")) {
        handleIq(element);
    }

    Q_EMIT elementReceived(element);
}

void XmppClient::handleFeatures(const QDomElement &features)
{
    if (!m_authenticated) {
        const QDomElement mechanisms = features.firstChildElement(QStringLiteral("mechanisms"));
        bool anonymousOffered = false;
        for (QDomElement m = mechanisms.firstChildElement(QStringLiteral("mechanism")); !m.isNull();
            m = m.nextSiblingElement(QStringLiteral("mechanism"))) {
            if (m.text() == QLatin1String("ANONYMOUS")) {
                anonymousOffered = true;
                break;
            }
        }

        if (!anonymousOffered) {
            Q_EMIT errorOccurred(i18n("This conference server requires an account, which Kitsi cannot use yet."));
            return;
        }

        sendFrame(QStringLiteral("<auth xmlns='%1' mechanism='ANONYMOUS'/>").arg(QLatin1String(SaslNamespace)));
        return;
    }

    if (!features.firstChildElement(QStringLiteral("bind")).isNull()) {
        bindResource();
    }
}

void XmppClient::sendPing()
{
    if (!m_authenticated || m_jid.isEmpty()) {
        return;
    }

    // Nothing is done with the reply. Sending it is the whole point.
    sendIq(m_domain, QStringLiteral("get"), QStringLiteral("<ping xmlns='%1'/>").arg(QLatin1String(PingNamespace)),
        [](const QDomElement &) { });
}

void XmppClient::bindResource()
{
    // Binding with no resource lets the server pick one, which is what the web
    // client does.
    sendIq(QString(), QStringLiteral("set"), QStringLiteral("<bind xmlns='%1'/>").arg(QLatin1String(BindNamespace)),
        [this](const QDomElement &reply) {
            const QDomElement bind = reply.firstChildElement(QStringLiteral("bind"));
            m_jid = bind.firstChildElement(QStringLiteral("jid")).text();
            if (m_jid.isEmpty()) {
                Q_EMIT errorOccurred(i18n("The conference server did not finish setting up the connection."));
                return;
            }
            qCDebug(KITSI_XMPP) << "Bound as" << m_jid;
            // From here on the connection has to be kept alive deliberately.
            m_pingTimer->start();
            Q_EMIT connected(m_jid);
        });
}

void XmppClient::handleIq(const QDomElement &iq)
{
    const QString type = iq.attribute(QStringLiteral("type"));
    const QString id = iq.attribute(QStringLiteral("id"));

    if (type == QLatin1String("result") || type == QLatin1String("error")) {
        if (auto handler = m_pendingIqs.take(id)) {
            handler(iq);
        }
        return;
    }

    if (type == QLatin1String("get")) {
        const QDomElement query = iq.firstChildElement(QStringLiteral("query"));
        if (query.namespaceURI() == QLatin1String(DiscoInfoNamespace)) {
            replyToDiscoInfo(iq);
        }
    }
}

void XmppClient::replyToDiscoInfo(const QDomElement &iq)
{
    QString features;
    for (const QString &feature : advertisedFeatures()) {
        features += QStringLiteral("<feature var='%1'/>").arg(escape(feature));
    }

    // Echo the node back when one was asked for, as XEP-0115 requires.
    const QString node = iq.firstChildElement(QStringLiteral("query")).attribute(QStringLiteral("node"));
    const QString nodeAttribute = node.isEmpty() ? QString() : QStringLiteral(" node='%1'").arg(escape(node));

    const QString reply
        = QStringLiteral("<iq xmlns='jabber:client' type='result' id='%1' to='%2'>"
                         "<query xmlns='%3'%4><identity category='client' type='pc' name='Kitsi'/>%5</query></iq>")
              .arg(escape(iq.attribute(QStringLiteral("id"))), escape(iq.attribute(QStringLiteral("from"))),
                  QLatin1String(DiscoInfoNamespace), nodeAttribute, features);

    sendFrame(reply);
}
