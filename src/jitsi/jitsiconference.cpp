// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "jitsiconference.h"

#include <KLocalizedString>

#include <QJsonDocument>
#include <QJsonObject>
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
constexpr auto MucAdminNamespace = "http://jabber.org/protocol/muc#admin";
constexpr auto AudioMuteNamespace = "http://jitsi.org/jitmeet/audio";
constexpr auto VideoMuteNamespace = "http://jitsi.org/jitmeet/video";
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
        qCDebug(KITSI_JITSI) << "Authenticated as" << jid;
        Q_EMIT statusChanged(i18n("Signed in."));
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

    // What is left is the occupant's resource, which is a random identifier and
    // means nothing to anybody. This happens for messages the room replays from
    // before we arrived, sent by somebody who has since left. Jitsi's own clients
    // call that person a Fellow Jitster, and so do we.
    return i18n("Fellow Jitster");
}

QString JitsiConference::occupantJidFor(const QString &endpointId) const
{
    if (endpointId.isEmpty()) {
        return QString();
    }
    return m_address.roomJid() + QLatin1Char('/') + endpointId;
}

void JitsiConference::sendChatMessage(const QString &body, const QString &occupantJid)
{
    if (!m_inRoom || body.isEmpty()) {
        return;
    }

    const bool isPrivate = !occupantJid.isEmpty();
    m_client->sendFrame(QStringLiteral("<message xmlns='jabber:client' to='%1' type='%2' id='%3'>"
                                       "<body>%4</body></message>")
            .arg(XmppClient::escape(isPrivate ? occupantJid : m_address.roomJid()),
                isPrivate ? QStringLiteral("chat") : QStringLiteral("groupchat"), XmppClient::randomId(),
                XmppClient::escape(body)));
}

bool JitsiConference::isModerator() const { return m_isModerator; }

void JitsiConference::sendJingle(const QString &jingleBody)
{
    if (!m_inRoom || jingleBody.isEmpty()) {
        return;
    }

    // Everything Jingle goes to the focus occupant rather than to the focus
    // component that allocated the conference.
    const QString focus = m_address.roomJid() + QStringLiteral("/focus");
    m_client->sendIq(focus, QStringLiteral("set"), jingleBody, [](const QDomElement &reply) {
        if (reply.attribute(QStringLiteral("type")) == QLatin1String("error")) {
            qCWarning(KITSI_JITSI) << "The focus rejected a Jingle stanza:"
                                   << reply.firstChildElement(QStringLiteral("error")).firstChildElement().tagName();
        }
    });
}

void JitsiConference::setMuted(bool audioMuted, bool videoMuted)
{
    if (m_audioMuted == audioMuted && m_videoMuted == videoMuted) {
        return;
    }

    m_audioMuted = audioMuted;
    m_videoMuted = videoMuted;

    if (m_inRoom) {
        m_client->sendFrame(presenceStanza());
    }
}

void JitsiConference::muteParticipant(const QString &occupantJid, bool audio, bool muted)
{
    if (!m_inRoom || !m_isModerator) {
        return;
    }

    // The focus does the muting, so a moderator only asks for it. Telling the
    // occupant directly would be advice rather than an instruction.
    const QString focus = m_address.roomJid() + QStringLiteral("/focus");
    const QString payload
        = QStringLiteral("<%1 xmlns='%2' jid='%3'>%4</%1>")
              .arg(audio ? QStringLiteral("mute") : QStringLiteral("videomute"),
                  QLatin1String(audio ? AudioMuteNamespace : VideoMuteNamespace), XmppClient::escape(occupantJid),
                  muted ? QStringLiteral("true") : QStringLiteral("false"));

    m_client->sendIq(focus, QStringLiteral("set"), payload, [this](const QDomElement &reply) {
        if (reply.attribute(QStringLiteral("type")) == QLatin1String("error")) {
            Q_EMIT errorOccurred(i18n("The conference would not mute that participant."));
        }
    });
}

void JitsiConference::kickParticipant(const QString &occupantJid)
{
    if (!m_inRoom || !m_isModerator) {
        return;
    }

    // Removing an occupant is plain MUC administration, so it goes to the room.
    const QString nick = occupantJid.section(QLatin1Char('/'), 1);
    const QString payload = QStringLiteral("<query xmlns='%1'><item nick='%2' role='none'/></query>")
                                .arg(QLatin1String(MucAdminNamespace), XmppClient::escape(nick));

    m_client->sendIq(m_address.roomJid(), QStringLiteral("set"), payload, [this](const QDomElement &reply) {
        if (reply.attribute(QStringLiteral("type")) == QLatin1String("error")) {
            Q_EMIT errorOccurred(i18n("The room would not remove that participant."));
        }
    });
}

void JitsiConference::setNickname(const QString &nickname)
{
    if (m_nickname == nickname || nickname.trimmed().isEmpty()) {
        return;
    }

    m_nickname = nickname;

    // Presence is how the room learns anything about us, including our name, so
    // republishing it is the whole of renaming.
    if (m_inRoom) {
        m_client->sendFrame(presenceStanza());
    }
}

void JitsiConference::setVideoType(const QString &videoType)
{
    if (m_videoType == videoType) {
        return;
    }

    m_videoType = videoType;
    if (m_inRoom) {
        m_client->sendFrame(presenceStanza());
    }
}

void JitsiConference::setIdentity(const QString &email, const QString &avatarUrl)
{
    if (m_email == email && m_avatarUrl == avatarUrl) {
        return;
    }

    m_email = email;
    m_avatarUrl = avatarUrl;

    if (m_inRoom) {
        m_client->sendFrame(presenceStanza());
    }
}

void JitsiConference::join(const ConferenceAddress &address, const QString &nickname)
{
    if (!address.isValid()) {
        Q_EMIT errorOccurred(i18n("That does not look like a conference address."));
        return;
    }

    m_address = address;
    m_nickname = nickname;
    m_conferenceAttempts = 0;
    m_inRoom = false;
    m_isModerator = false;
    m_moderators.clear();
    m_nicknames.clear();

    Q_EMIT statusChanged(i18n("Connecting."));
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
    Q_EMIT statusChanged(i18n("Setting up the conference."));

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
            i18n("The conference could not be set up. The server said: %1", error.firstChildElement().tagName()));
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
        Q_EMIT statusChanged(i18np("The conference is still starting up. Trying again in %1 second.",
            "The conference is still starting up. Trying again in %1 seconds.", delay));
        QTimer::singleShot(delay * 1000, this, &JitsiConference::requestConference);
        return;
    }

    joinRoom();
}

QString JitsiConference::presenceStanza() const
{
    const QLatin1String audioMuted(m_audioMuted ? "true" : "false");
    const QLatin1String videoMuted(m_videoMuted ? "true" : "false");

    // Source names are how current Jitsi identifies streams. The audio source is
    // always <endpoint>-a0 and the camera is <endpoint>-v0.
    const QString sourceInfo = QStringLiteral("{\"%1-a0\":{\"muted\":%2},"
                                              "\"%1-v0\":{\"muted\":%3,\"videoType\":\"%4\"}}")
                                   .arg(m_endpointId, audioMuted, videoMuted, m_videoType);

    // Jitsi calls these commands, but on the wire they are simply presence
    // children, and the web client reads them straight back out of it.
    //
    // The codec list is a promise, not a wish. Everybody else drops any codec that
    // is missing from somebody's list and encodes what is left, so naming VP9 here
    // has the others send VP9. We cannot promise that: webrtcbin decides an answer
    // from the caps already flowing through the pad that sends our camera, so once
    // the first frame is encoded the answer offers VP8 and nothing else, and every
    // VP9 camera in the room is then dropped by the bridge before it reaches us.
    // Asking for VP8 alone is the honest list and it is the same list every time.
    QString identity;
    if (!m_email.isEmpty()) {
        identity += QStringLiteral("<email>%1</email>").arg(XmppClient::escape(m_email));
    }
    if (!m_avatarUrl.isEmpty()) {
        identity += QStringLiteral("<avatar-url>%1</avatar-url>").arg(XmppClient::escape(m_avatarUrl));
    }

    return QStringLiteral("<presence xmlns='jabber:client' to='%1/%2'>"
                          "<x xmlns='%3'/>"
                          "<c xmlns='%4' hash='sha-1' node='%5' ver='%6'/>"
                          "<nick xmlns='http://jabber.org/protocol/nick'>%7</nick>"
                          "<stats-id>Kitsi</stats-id>"
                          "<jitsi_participant_codecType>vp8</jitsi_participant_codecType>"
                          "<jitsi_participant_codecList>vp8</jitsi_participant_codecList>"
                          "<audiomuted>%8</audiomuted>"
                          "<videomuted>%9</videomuted>"
                          "<SourceInfo>%10</SourceInfo>"
                          "%11"
                          "</presence>")
        .arg(XmppClient::escape(m_address.roomJid()), XmppClient::escape(m_endpointId), QLatin1String(MucNamespace),
            QLatin1String(CapsNamespace), XmppClient::escape(XmppClient::capsNode()),
            XmppClient::escape(XmppClient::capsHash()), XmppClient::escape(m_nickname), audioMuted, videoMuted,
            XmppClient::escape(sourceInfo), identity);
}

void JitsiConference::joinRoom()
{
    Q_EMIT statusChanged(i18n("Joining the room."));
    m_client->sendFrame(presenceStanza());
}

void JitsiConference::onElement(const QDomElement &element)
{
    const QString tag = element.tagName();
    const QString from = element.attribute(QStringLiteral("from"));

    if (tag == QLatin1String("presence")) {
        handlePresence(element, from);
        return;
    }

    if (tag == QLatin1String("message")) {
        // A private message is a plain chat message sent to us through the room.
        const QString type = element.attribute(QStringLiteral("type"));
        const bool isPrivate = type == QLatin1String("chat") && from.startsWith(m_address.roomJid() + QLatin1Char('/'));
        if (type != QLatin1String("groupchat") && !isPrivate) {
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

        Q_EMIT chatMessageReceived(from, body, timestamp, fromHistory, isPrivate);
        return;
    }

    if (tag != QLatin1String("iq")) {
        return;
    }

    if (handleMuteRequest(element, from)) {
        return;
    }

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

    const QString action = jingle.attribute(QStringLiteral("action"));
    if (action == QLatin1String("session-initiate")) {
        Q_EMIT sessionInitiateReceived(jingle);
    } else if (action == QLatin1String("transport-info")) {
        Q_EMIT transportInfoReceived(jingle);
    } else if (action == QLatin1String("source-add")) {
        Q_EMIT sourcesChanged(jingle, true);
    } else if (action == QLatin1String("source-remove")) {
        Q_EMIT sourcesChanged(jingle, false);
    }
}

void JitsiConference::handlePresence(const QDomElement &element, const QString &from)
{
    const QString roomPrefix = m_address.roomJid() + QLatin1Char('/');
    if (!from.startsWith(roomPrefix)) {
        return;
    }

    const QString occupant = from.mid(roomPrefix.length());
    const QString type = element.attribute(QStringLiteral("type"));

    if (type == QLatin1String("unavailable")) {
        // The name is kept. They are gone from the room, but their messages are
        // still in the chat and should still be signed.
        m_moderators.remove(from);
        Q_EMIT participantLeft(from);
        return;
    }

    if (type == QLatin1String("error")) {
        const QDomElement error = element.firstChildElement(QStringLiteral("error"));
        Q_EMIT errorOccurred(
            i18n("The room would not let you in. The server said: %1", error.firstChildElement().tagName()));
        return;
    }

    // The room reports everyone's role in the muc#user payload, including ours, and
    // it can change at any time as people arrive and leave.
    bool moderator = false;
    for (QDomElement x = element.firstChildElement(QStringLiteral("x")); !x.isNull();
        x = x.nextSiblingElement(QStringLiteral("x"))) {
        if (x.namespaceURI() != QLatin1String(MucUserNamespace)) {
            continue;
        }
        const QDomElement item = x.firstChildElement(QStringLiteral("item"));
        if (!item.isNull()) {
            moderator = item.attribute(QStringLiteral("role")) == QLatin1String("moderator");
        }
    }

    if (occupant == m_endpointId) {
        if (m_isModerator != moderator) {
            m_isModerator = moderator;
            Q_EMIT moderatorChanged(m_isModerator);
        }
        if (!m_inRoom) {
            m_inRoom = true;
            Q_EMIT joined(from);
        }
        return;
    }

    // The focus is the conference's own machinery. It occupies the room like a
    // participant, but nobody thinks of it as one and Jitsi's own client hides it.
    if (occupant == QLatin1String("focus")) {
        return;
    }

    const QString nick = element.firstChildElement(QStringLiteral("nick")).text();
    const QString label = nick.isEmpty() ? occupant : nick;
    const bool known = m_nicknames.contains(from);
    m_nicknames.insert(from, label);

    if (!known) {
        Q_EMIT participantJoined(label, from);
    }

    if (m_moderators.value(from, false) != moderator) {
        m_moderators.insert(from, moderator);
        Q_EMIT participantRoleChanged(from, moderator);
    }

    // SourceInfo describes each of their streams, including whether it is muted.
    // The camera is always named after the endpoint with a v0 on the end.
    const QString sourceInfo = element.firstChildElement(QStringLiteral("SourceInfo")).text();
    if (!sourceInfo.isEmpty()) {
        const QJsonObject sources = QJsonDocument::fromJson(sourceInfo.toUtf8()).object();
        const QString cameraName = occupant + QStringLiteral("-v0");
        if (sources.contains(cameraName)) {
            Q_EMIT participantVideoMutedChanged(
                from, sources.value(cameraName).toObject().value(QStringLiteral("muted")).toBool());
        }
    }

    const QString email = element.firstChildElement(QStringLiteral("email")).text().trimmed();
    const QString avatarUrl = element.firstChildElement(QStringLiteral("avatar-url")).text().trimmed();
    if (!email.isEmpty() || !avatarUrl.isEmpty()) {
        Q_EMIT participantIdentityChanged(from, email, avatarUrl);
    }
}

bool JitsiConference::handleMuteRequest(const QDomElement &iq, const QString &from)
{
    const QDomElement audio = iq.firstChildElement(QStringLiteral("mute"));
    const QDomElement video = iq.firstChildElement(QStringLiteral("videomute"));

    const bool isAudio = !audio.isNull() && audio.namespaceURI() == QLatin1String(AudioMuteNamespace);
    const bool isVideo = !video.isNull() && video.namespaceURI() == QLatin1String(VideoMuteNamespace);
    if (!isAudio && !isVideo) {
        return false;
    }

    // A moderator asks the focus and the focus asks us, so this is the only sender
    // whose word counts. Taken from anyone in the room, it would let any occupant
    // switch off anyone else's microphone.
    if (from != m_address.roomJid() + QStringLiteral("/focus")) {
        qCWarning(KITSI_JITSI) << "Ignoring a mute request from" << from << "which is not the focus";
        return true;
    }

    m_client->sendFrame(QStringLiteral("<iq xmlns='jabber:client' type='result' id='%1' to='%2'/>")
            .arg(XmppClient::escape(iq.attribute(QStringLiteral("id"))), XmppClient::escape(from)));

    const QDomElement request = isAudio ? audio : video;
    const bool muted = request.text().trimmed() == QLatin1String("true");

    // Only a mute has to be obeyed. A moderator can ask us to unmute, but that is an
    // invitation to speak rather than permission to switch someone's microphone on
    // for them, so it is passed up and the user decides.
    Q_EMIT muteRequested(isAudio, muted);
    return true;
}
