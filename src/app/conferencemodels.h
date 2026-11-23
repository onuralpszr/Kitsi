// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QQmlEngine>

/** The people currently in the room. */
class ParticipantModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Obtained from ConferenceController")

    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        JidRole,
        EndpointIdRole,
        SpeakingRole,
        ModeratorRole,
        AvatarUrlRole,
    };

    explicit ParticipantModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void add(const QString &name, const QString &jid);
    void remove(const QString &jid);
    void setSpeaking(const QString &endpointId);
    /** Records that an occupant holds, or has lost, the moderator role. */
    void setModerator(const QString &jid, bool moderator);
    /** Records where to find an occupant's picture, if they published one. */
    void setAvatarUrl(const QString &jid, const QString &url);
    /** Where to find an occupant's picture, or an empty string if they have none. */
    QString avatarUrlFor(const QString &jid) const;
    void clear();

Q_SIGNALS:
    void countChanged();

private:
    struct Participant
    {
        QString name;
        QString jid;
        QString endpointId;
        bool speaking = false;
        bool moderator = false;
        QString avatarUrl;
    };

    QList<Participant> m_participants;
};

/**
 * The remote cameras currently being received, one row each.
 *
 * A real model rather than a plain list because the interface builds a video sink
 * per row: rebuilding the lot whenever somebody turns a camera on would tear down
 * every tile that was already working and make it fight for an OpenGL context again.
 */
class RemoteVideoModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Obtained from ConferenceController")

    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Roles {
        StreamIdRole = Qt::UserRole + 1,
        NameRole,
        AvatarUrlRole,
        MutedRole,
    };

    explicit RemoteVideoModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void add(int streamId, const QString &endpointId, const QString &name, const QString &avatarUrl);
    void remove(int streamId);
    /** Records that somebody switched their camera off, so their tile can say so. */
    void setMuted(const QString &endpointId, bool muted);
    void clear();

Q_SIGNALS:
    void countChanged();

private:
    struct Stream
    {
        int streamId = 0;
        QString endpointId;
        QString name;
        QString avatarUrl;
        bool muted = false;
    };

    QList<Stream> m_streams;
};

/** The room chat, oldest first. */
class ChatModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Obtained from ConferenceController")

    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Roles {
        AuthorRole = Qt::UserRole + 1,
        BodyRole,
        TimestampRole,
        IsOwnRole,
        IsPrivateRole,
        PeerJidRole,
        PeerNameRole,
    };

    explicit ChatModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /** A private message carries who it is from, or for, so it can be answered. */
    void append(const QString &author, const QString &body, const QDateTime &timestamp, bool own,
        const QString &peerJid = QString(), const QString &peerName = QString());
    void clear();

Q_SIGNALS:
    void countChanged();

private:
    struct Message
    {
        QString author;
        QString body;
        QDateTime timestamp;
        bool own = false;
        QString peerJid;
        QString peerName;
    };

    QList<Message> m_messages;
};
