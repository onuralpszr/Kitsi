// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "jitsiconference.h"

#include <QTimer>
#include <QUrlQuery>
#include <QUuid>

#include "kitsi_jitsi_debug.h"
#include "xmpp/xmppclient.h"

namespace {
constexpr auto FocusNamespace = "http://jitsi.org/protocol/focus";
constexpr auto MucNamespace = "http://jabber.org/protocol/muc";
constexpr auto MucUserNamespace = "http://jabber.org/protocol/muc#user";
constexpr auto JingleNamespace = "urn:xmpp:jingle:1";
constexpr auto CapsNamespace = "http://jabber.org/protocol/caps";
constexpr int MaxConferenceBackoffSeconds = 120;
}

QString ConferenceAddress::roomJid() const { return room + QLatin1Char('@') + mucDomain; }

bool ConferenceAddress::isValid() const { return !domain.isEmpty() && !room.isEmpty(); }

ConferenceAddress ConferenceAddress::fromUrl(const QUrl &url)
{
    ConferenceAddress address;
    if (url.host().isEmpty()) {
        return address;
    }

    address.domain = url.host();
    address.room = url.path().mid(1);
    if (address.room.endsWith(QLatin1Char('/'))) {
        address.room.chop(1);
    }
    // Jitsi room names are lower cased by the web client before use.
    address.room = address.room.toLower();

    if (address.room.isEmpty()) {
        return ConferenceAddress();
    }

    address.mucDomain = QStringLiteral("conference.") + address.domain;
    address.focusComponent = QStringLiteral("focus.") + address.domain;

    QUrl websocket;
    websocket.setScheme(QStringLiteral("wss"));
    websocket.setHost(address.domain);
    websocket.setPath(QStringLiteral("/xmpp-websocket"));
    // Only sharded deployments use this, but it is harmless everywhere else.
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("room"), address.room);
    websocket.setQuery(query);
    address.websocketUrl = websocket;

    return address;
}

JitsiConference::JitsiConference(QObject *parent)
    : QObject(parent)
    , m_client(new XmppClient(this))
{
    m_endpointId = XmppClient::randomId(4);
    m_machineUid = QUuid::createUuid().toString(QUuid::WithoutBraces).left(16);

    connect(m_client, &XmppClient::frameLogged, this, &JitsiConference::frameLogged);
    connect(m_client, &XmppClient::errorOccurred, this, &JitsiConference::errorOccurred);
    connect(m_client, &XmppClient::elementReceived, this, &JitsiConference::onElement);
    connect(m_client, &XmppClient::connected, this, [this](const QString &jid) {
        Q_EMIT statusChanged(QStringLiteral("Authenticated as %1").arg(jid));
        requestConference();
    });
}

QString JitsiConference::endpointId() const { return m_endpointId; }

QString JitsiConference::nicknameFor(const QString &occupantJid) const
{
    const QString nickname = m_nicknames.value(occupantJid);
    if (!nickname.isEmpty()) {
        return nickname;
    }
    return occupantJid.section(QLatin1Char('/'), 1);
}

void JitsiConference::sendChatMessage(const QString &body)
{
    if (!m_inRoom || body.isEmpty()) {
        return;
    }

    m_client->sendFrame(QStringLiteral("<message xmlns='jabber:client' to='%1' type='groupchat' id='%2'>"
                                       "<body>%3</body></message>")
            .arg(XmppClient::escape(m_address.roomJid()), XmppClient::randomId(), XmppClient::escape(body)));
}

void JitsiConference::join(const ConferenceAddress &address, const QString &nickname)
{
    if (!address.isValid()) {
        Q_EMIT errorOccurred(QStringLiteral("That does not look like a conference address"));
        return;
    }

    m_address = address;
    m_nickname = nickname;
    m_conferenceAttempts = 0;
    m_inRoom = false;

    Q_EMIT statusChanged(QStringLiteral("Connecting to %1").arg(address.websocketUrl.toString()));
    m_client->connectToRoom(address.websocketUrl, address.domain);
}

void JitsiConference::leave()
{
    if (m_inRoom) {
        m_client->sendFrame(QStringLiteral("<presence xmlns='jabber:client' to='%1/%2' type='unavailable'/>")
                .arg(XmppClient::escape(m_address.roomJid()), XmppClient::escape(m_endpointId)));
        m_inRoom = false;
    }
    m_client->disconnectFromServer();
}

void JitsiConference::requestConference()
{
    Q_EMIT statusChanged(QStringLiteral("Asking the focus for the conference"));

    QString payload = QStringLiteral("<conference xmlns='%1' room='%2' machine-uid='%3'")
                          .arg(QLatin1String(FocusNamespace), XmppClient::escape(m_address.roomJid()),
                              XmppClient::escape(m_machineUid));
    if (!m_sessionId.isEmpty()) {
        payload += QStringLiteral(" session-id='%1'").arg(XmppClient::escape(m_sessionId));
    }
    payload += QStringLiteral(">"
                              "<property name='rtcstatsEnabled' value='false'/>"
                              "<property name='visitors-version' value='1'/>"
                              "<property name='visitor' value='false'/>"
                              "</conference>");

    m_client->sendIq(m_address.focusComponent, QStringLiteral("set"), payload,
        [this](const QDomElement &reply) { handleConferenceReply(reply); });
}

void JitsiConference::handleConferenceReply(const QDomElement &reply)
{
    if (reply.attribute(QStringLiteral("type")) == QLatin1String("error")) {
        const QDomElement error = reply.firstChildElement(QStringLiteral("error"));
        Q_EMIT errorOccurred(
            QStringLiteral("The focus refused the conference: %1").arg(error.firstChildElement().tagName()));
        return;
    }

    const QDomElement conference = reply.firstChildElement(QStringLiteral("conference"));

    const QString sessionId = conference.attribute(QStringLiteral("session-id"));
    if (!sessionId.isEmpty()) {
        m_sessionId = sessionId;
    }

    const QString focusJid = conference.attribute(QStringLiteral("focusjid"));
    if (!focusJid.isEmpty()) {
        m_focusJid = focusJid;
    }

    if (conference.attribute(QStringLiteral("ready")) != QLatin1String("true")) {
        // The focus is still allocating a bridge. It tells us to come back later.
        const int delay = qMin(1 << m_conferenceAttempts, MaxConferenceBackoffSeconds);
        ++m_conferenceAttempts;
        Q_EMIT statusChanged(QStringLiteral("Conference is not ready, retrying in %1 seconds").arg(delay));
        QTimer::singleShot(delay * 1000, this, &JitsiConference::requestConference);
        return;
    }

    joinRoom();
}

void JitsiConference::joinRoom()
{
    Q_EMIT statusChanged(QStringLiteral("Joining %1").arg(m_address.roomJid()));

    // Source names are how current Jitsi identifies streams. The audio source is
    // always <endpoint>-a0 and the camera is <endpoint>-v0.
    const QString sourceInfo = QStringLiteral("{\"%1-a0\":{\"muted\":false},"
                                              "\"%1-v0\":{\"muted\":false,\"videoType\":\"camera\"}}")
                                   .arg(m_endpointId);

    const QString presence
        = QStringLiteral("<presence xmlns='jabber:client' to='%1/%2'>"
                         "<x xmlns='%3'/>"
                         "<c xmlns='%4' hash='sha-1' node='%5' ver='%6'/>"
                         "<nick xmlns='http://jabber.org/protocol/nick'>%7</nick>"
                         "<stats-id>Kitsi</stats-id>"
                         "<jitsi_participant_codecType>vp8</jitsi_participant_codecType>"
                         "<jitsi_participant_codecList>vp8,vp9</jitsi_participant_codecList>"
                         "<audiomuted>false</audiomuted>"
                         "<videomuted>false</videomuted>"
                         "<SourceInfo>%8</SourceInfo>"
                         "</presence>")
              .arg(XmppClient::escape(m_address.roomJid()), XmppClient::escape(m_endpointId),
                  QLatin1String(MucNamespace), QLatin1String(CapsNamespace), XmppClient::escape(XmppClient::capsNode()),
                  XmppClient::escape(XmppClient::capsHash()), XmppClient::escape(m_nickname),
                  XmppClient::escape(sourceInfo));

    m_client->sendFrame(presence);
}

void JitsiConference::onElement(const QDomElement &element)
{
    const QString tag = element.tagName();
    const QString from = element.attribute(QStringLiteral("from"));

    if (tag == QLatin1String("presence")) {
        const QString roomPrefix = m_address.roomJid() + QLatin1Char('/');
        if (!from.startsWith(roomPrefix)) {
            return;
        }

        const QString occupant = from.mid(roomPrefix.length());
        const QString type = element.attribute(QStringLiteral("type"));

        if (type == QLatin1String("unavailable")) {
            m_nicknames.remove(from);
            Q_EMIT participantLeft(from);
            return;
        }

        if (type == QLatin1String("error")) {
            const QDomElement error = element.firstChildElement(QStringLiteral("error"));
            Q_EMIT errorOccurred(
                QStringLiteral("The room refused the join: %1").arg(error.firstChildElement().tagName()));
            return;
        }

        if (occupant == m_endpointId) {
            if (!m_inRoom) {
                m_inRoom = true;
                Q_EMIT joined(from);
            }
            return;
        }

        const QString nick = element.firstChildElement(QStringLiteral("nick")).text();
        m_nicknames.insert(from, nick.isEmpty() ? occupant : nick);
        Q_EMIT participantJoined(nick.isEmpty() ? occupant : nick, from);
        return;
    }

    if (tag == QLatin1String("message")) {
        if (element.attribute(QStringLiteral("type")) != QLatin1String("groupchat")) {
            return;
        }

        const QString body = element.firstChildElement(QStringLiteral("body")).text();
        if (body.isEmpty()) {
            // Subject changes and typing notices arrive as bodyless messages.
            return;
        }

        // A delay element means the room is replaying history to us on join.
        QDateTime timestamp = QDateTime::currentDateTime();
        bool fromHistory = false;
        for (QDomElement child = element.firstChildElement(QStringLiteral("delay")); !child.isNull();
            child = child.nextSiblingElement(QStringLiteral("delay"))) {
            const QDateTime stamp = QDateTime::fromString(child.attribute(QStringLiteral("stamp")), Qt::ISODate);
            if (stamp.isValid()) {
                timestamp = stamp.toLocalTime();
                fromHistory = true;
            }
        }

        Q_EMIT chatMessageReceived(from, body, timestamp, fromHistory);
        return;
    }

    if (tag == QLatin1String("iq")) {
        const QDomElement jingle = element.firstChildElement(QStringLiteral("jingle"));
        if (jingle.isNull() || jingle.namespaceURI() != QLatin1String(JingleNamespace)) {
            return;
        }

        // Only the focus is allowed to offer us a session.
        const QString expectedFocus = m_address.roomJid() + QStringLiteral("/focus");
        if (from != expectedFocus) {
            qCWarning(KITSI_JITSI) << "Ignoring a Jingle stanza from" << from << "which is not the focus";
            return;
        }

        // Acknowledge first, then let the media layer look at it.
        m_client->sendFrame(QStringLiteral("<iq xmlns='jabber:client' type='result' id='%1' to='%2'/>")
                .arg(XmppClient::escape(element.attribute(QStringLiteral("id"))), XmppClient::escape(from)));

        if (jingle.attribute(QStringLiteral("action")) == QLatin1String("session-initiate")) {
            Q_EMIT sessionInitiateReceived(jingle);
        }
    }
}
