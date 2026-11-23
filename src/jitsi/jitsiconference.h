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
 * Signaling only. The Jingle session offer is passed on for the media layer to
 * answer, and the accept and candidates it produces are sent back out through here.
 */
class JitsiConference : public QObject
{
    Q_OBJECT

public:
    explicit JitsiConference(QObject *parent = nullptr);

    void join(const ConferenceAddress &address, const QString &nickname);
    void leave();

    /** Sends a message to the room chat, or only to one occupant when one is given. */
    void sendChatMessage(const QString &body, const QString &occupantJid = QString());

    /**
     * Publishes who we are, so other clients can show a picture rather than initials.
     *
     * Jitsi carries both of these in MUC presence. The address is not shown to
     * anybody: it is there so clients that want to can derive a Gravatar from it,
     * which is what the web client does.
     */
    void setIdentity(const QString &email, const QString &avatarUrl);

    /** Changes the name the room shows for us, mid-call if need be. */
    void setNickname(const QString &nickname);
    /**
     * Says whether our outgoing picture is a camera or a shared screen.
     *
     * The room shows the two differently, and it reads this rather than guessing
     * from the picture itself.
     */
    void setVideoType(const QString &videoType);

    /** Sends a Jingle body, such as a session-accept, to the focus. */
    void sendJingle(const QString &jingleBody);

    /**
     * Republishes our presence with the mute state the room should see.
     *
     * Jitsi shows a crossed out microphone from this rather than from the absence of
     * packets, so it has to be kept in step with what the media layer is doing.
     */
    void setMuted(bool audioMuted, bool videoMuted);

    /** Mutes another occupant, which only a moderator is allowed to do. */
    void muteParticipant(const QString &occupantJid, bool audio, bool muted);
    /** Removes another occupant from the room. Moderators only. */
    void kickParticipant(const QString &occupantJid);

    QString endpointId() const;
    /** The display name last seen for an occupant, falling back to its resource. */
    QString nicknameFor(const QString &occupantJid) const;
    /** The full occupant address for a bare endpoint id, or an empty string. */
    QString occupantJidFor(const QString &endpointId) const;
    /** Whether we hold the moderator role in the room. */
    bool isModerator() const;

Q_SIGNALS:
    /** We are an occupant of the room. */
    void joined(const QString &occupantJid);
    /** Another occupant appeared. */
    void participantJoined(const QString &nickname, const QString &occupantJid);
    void participantLeft(const QString &occupantJid);
    /** An occupant told us how to picture them. Either field may be empty. */
    void participantIdentityChanged(const QString &occupantJid, const QString &email, const QString &avatarUrl);
    /**
     * An occupant turned their camera on or off.
     *
     * The stream simply stops when a camera is switched off, which on screen is a
     * frozen picture rather than an absent one, so the room says so in presence and
     * this is how we hear about it.
     */
    void participantVideoMutedChanged(const QString &occupantJid, bool muted);
    /** A chat message, to the room or to us alone. Delayed messages are the room history on join. */
    void chatMessageReceived(
        const QString &occupantJid, const QString &body, const QDateTime &timestamp, bool fromHistory, bool isPrivate);
    /** The focus offered us a session. The media layer takes over from here. */
    void sessionInitiateReceived(const QDomElement &jingle);
    /** The focus trickled a candidate for the session already under way. */
    void transportInfoReceived(const QDomElement &jingle);
    /**
     * Somebody's streams appeared or went away after the session was set up.
     *
     * This is how a participant who turns their camera on later is described, so
     * ignoring it means never seeing them.
     */
    void sourcesChanged(const QDomElement &jingle, bool added);
    /** A moderator asked us to stop sending. There is no declining this. */
    void muteRequested(bool audio, bool muted);
    /** Our own role in the room changed, which is how moderator powers arrive. */
    void moderatorChanged(bool isModerator);
    /** An occupant's role changed, so the participant list can show it. */
    void participantRoleChanged(const QString &occupantJid, bool isModerator);
    void frameLogged(bool outgoing, const QString &xml);
    void statusChanged(const QString &status);
    void errorOccurred(const QString &message);

private:
    void requestConference();
    void handleConferenceReply(const QDomElement &reply);
    void joinRoom();
    void onElement(const QDomElement &element);
    void handlePresence(const QDomElement &element, const QString &from);
    /** Answers the audio and video mute requests a moderator can send us. */
    bool handleMuteRequest(const QDomElement &iq, const QString &from);
    QString presenceStanza() const;

    XmppClient *m_client = nullptr;
    ConferenceAddress m_address;
    QString m_nickname;
    QString m_endpointId;
    QString m_machineUid;
    QString m_focusJid;
    QHash<QString, QString> m_nicknames;
    QString m_sessionId;
    QString m_email;
    QString m_avatarUrl;
    QHash<QString, bool> m_moderators;
    int m_conferenceAttempts = 0;
    bool m_inRoom = false;
    bool m_isModerator = false;
    bool m_audioMuted = false;
    bool m_videoMuted = false;
    QString m_videoType = QStringLiteral("camera");
};
