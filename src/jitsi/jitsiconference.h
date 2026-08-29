// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDateTime>
#include <QDomElement>
#include <QHash>
#include <QObject>
#include <QUrl>

class XmppClient;

/** Everything derivable from a conference URL such as https://meet.example.org/room. */
struct ConferenceAddress
{
    QString domain;
    QString room;
    QString mucDomain;
    QString focusComponent;
    QUrl websocketUrl;

    QString roomJid() const;
    bool isValid() const;

    /** Derives the address from a conference URL, or returns an invalid address. */
    static ConferenceAddress fromUrl(const QUrl &url);
};

/**
 * Joins a Jitsi conference: allocate through the focus, then join the chat room.
 *
 * This stops short of media. It gets as far as receiving the Jingle session
 * offer, which is what the media layer needs as its input.
 */
class JitsiConference : public QObject
{
    Q_OBJECT

public:
    explicit JitsiConference(QObject *parent = nullptr);

    void join(const ConferenceAddress &address, const QString &nickname);
    void leave();

    /** Sends a message to the room chat. */
    void sendChatMessage(const QString &body);

    QString endpointId() const;
    /** The display name last seen for an occupant, falling back to its resource. */
    QString nicknameFor(const QString &occupantJid) const;

Q_SIGNALS:
    /** We are an occupant of the room. */
    void joined(const QString &occupantJid);
    /** Another occupant appeared. */
    void participantJoined(const QString &nickname, const QString &occupantJid);
    void participantLeft(const QString &occupantJid);
    /** A room chat message. Delayed messages are the room history on join. */
    void chatMessageReceived(
        const QString &occupantJid, const QString &body, const QDateTime &timestamp, bool fromHistory);
    /** The focus offered us a session. The media layer takes over from here. */
    void sessionInitiateReceived(const QDomElement &jingle);
    void frameLogged(bool outgoing, const QString &xml);
    void statusChanged(const QString &status);
    void errorOccurred(const QString &message);

private:
    void requestConference();
    void handleConferenceReply(const QDomElement &reply);
    void joinRoom();
    void onElement(const QDomElement &element);

    XmppClient *m_client = nullptr;
    ConferenceAddress m_address;
    QString m_nickname;
    QString m_endpointId;
    QString m_machineUid;
    QString m_focusJid;
    QHash<QString, QString> m_nicknames;
    QString m_sessionId;
    int m_conferenceAttempts = 0;
    bool m_inRoom = false;
};
