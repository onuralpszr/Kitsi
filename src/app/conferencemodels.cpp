// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "conferencemodels.h"

ParticipantModel::ParticipantModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int ParticipantModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_participants.size(); }

QVariant ParticipantModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_participants.size()) {
        return QVariant();
    }

    const Participant &participant = m_participants.at(index.row());
    switch (role) {
    case NameRole:
        return participant.name;
    case JidRole:
        return participant.jid;
    case EndpointIdRole:
        return participant.endpointId;
    case SpeakingRole:
        return participant.speaking;
    case ModeratorRole:
        return participant.moderator;
    case AvatarUrlRole:
        return participant.avatarUrl;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> ParticipantModel::roleNames() const
{
    return {
        { NameRole, QByteArrayLiteral("name") },
        { JidRole, QByteArrayLiteral("jid") },
        { EndpointIdRole, QByteArrayLiteral("endpointId") },
        { SpeakingRole, QByteArrayLiteral("speaking") },
        { ModeratorRole, QByteArrayLiteral("moderator") },
        { AvatarUrlRole, QByteArrayLiteral("avatarUrl") },
    };
}

void ParticipantModel::add(const QString &name, const QString &jid)
{
    for (int i = 0; i < m_participants.size(); ++i) {
        if (m_participants.at(i).jid == jid) {
            // A participant sends presence again whenever they mute or rename.
            m_participants[i].name = name;
            Q_EMIT dataChanged(index(i), index(i), { NameRole });
            return;
        }
    }

    Participant participant;
    participant.name = name;
    participant.jid = jid;
    participant.endpointId = jid.section(QLatin1Char('/'), 1);

    beginInsertRows(QModelIndex(), m_participants.size(), m_participants.size());
    m_participants.append(participant);
    endInsertRows();
    Q_EMIT countChanged();
}

void ParticipantModel::remove(const QString &jid)
{
    for (int i = 0; i < m_participants.size(); ++i) {
        if (m_participants.at(i).jid != jid) {
            continue;
        }
        beginRemoveRows(QModelIndex(), i, i);
        m_participants.removeAt(i);
        endRemoveRows();
        Q_EMIT countChanged();
        return;
    }
}

void ParticipantModel::setModerator(const QString &jid, bool moderator)
{
    for (int i = 0; i < m_participants.size(); ++i) {
        if (m_participants.at(i).jid != jid) {
            continue;
        }
        if (m_participants.at(i).moderator != moderator) {
            m_participants[i].moderator = moderator;
            Q_EMIT dataChanged(index(i), index(i), { ModeratorRole });
        }
        return;
    }
}

void ParticipantModel::setAvatarUrl(const QString &jid, const QString &url)
{
    for (int i = 0; i < m_participants.size(); ++i) {
        if (m_participants.at(i).jid != jid) {
            continue;
        }
        if (m_participants.at(i).avatarUrl != url) {
            m_participants[i].avatarUrl = url;
            Q_EMIT dataChanged(index(i), index(i), { AvatarUrlRole });
        }
        return;
    }
}

QString ParticipantModel::avatarUrlFor(const QString &jid) const
{
    for (const Participant &participant : m_participants) {
        if (participant.jid == jid) {
            return participant.avatarUrl;
        }
    }
    return QString();
}

void ParticipantModel::setSpeaking(const QString &endpointId)
{
    for (int i = 0; i < m_participants.size(); ++i) {
        const bool speaking = m_participants.at(i).endpointId == endpointId;
        if (m_participants.at(i).speaking == speaking) {
            continue;
        }
        m_participants[i].speaking = speaking;
        Q_EMIT dataChanged(index(i), index(i), { SpeakingRole });
    }
}

void ParticipantModel::clear()
{
    if (m_participants.isEmpty()) {
        return;
    }
    beginResetModel();
    m_participants.clear();
    endResetModel();
    Q_EMIT countChanged();
}

ChatModel::ChatModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int ChatModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_messages.size(); }

QVariant ChatModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_messages.size()) {
        return QVariant();
    }

    const Message &message = m_messages.at(index.row());
    switch (role) {
    case AuthorRole:
        return message.author;
    case BodyRole:
        return message.body;
    case TimestampRole:
        return message.timestamp;
    case IsOwnRole:
        return message.own;
    case IsPrivateRole:
        return !message.peerJid.isEmpty();
    case PeerJidRole:
        return message.peerJid;
    case PeerNameRole:
        return message.peerName;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> ChatModel::roleNames() const
{
    return {
        { AuthorRole, QByteArrayLiteral("author") },
        { BodyRole, QByteArrayLiteral("body") },
        { TimestampRole, QByteArrayLiteral("timestamp") },
        { IsOwnRole, QByteArrayLiteral("isOwn") },
        { IsPrivateRole, QByteArrayLiteral("isPrivate") },
        { PeerJidRole, QByteArrayLiteral("peerJid") },
        { PeerNameRole, QByteArrayLiteral("peerName") },
    };
}

void ChatModel::append(const QString &author, const QString &body, const QDateTime &timestamp, bool own,
    const QString &peerJid, const QString &peerName)
{
    Message message;
    message.author = author;
    message.body = body;
    message.timestamp = timestamp.isValid() ? timestamp : QDateTime::currentDateTime();
    message.own = own;
    message.peerJid = peerJid;
    message.peerName = peerName;

    beginInsertRows(QModelIndex(), m_messages.size(), m_messages.size());
    m_messages.append(message);
    endInsertRows();
    Q_EMIT countChanged();
}

void ChatModel::clear()
{
    if (m_messages.isEmpty()) {
        return;
    }
    beginResetModel();
    m_messages.clear();
    endResetModel();
    Q_EMIT countChanged();
}

RemoteVideoModel::RemoteVideoModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int RemoteVideoModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_streams.size(); }

QVariant RemoteVideoModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_streams.size()) {
        return QVariant();
    }

    const Stream &stream = m_streams.at(index.row());
    switch (role) {
    case StreamIdRole:
        return stream.streamId;
    case NameRole:
        return stream.name;
    case AvatarUrlRole:
        return stream.avatarUrl;
    case MutedRole:
        return stream.muted;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> RemoteVideoModel::roleNames() const
{
    return {
        { StreamIdRole, QByteArrayLiteral("streamId") },
        { NameRole, QByteArrayLiteral("name") },
        { AvatarUrlRole, QByteArrayLiteral("avatarUrl") },
        { MutedRole, QByteArrayLiteral("muted") },
    };
}

void RemoteVideoModel::setMuted(const QString &endpointId, bool muted)
{
    for (int i = 0; i < m_streams.size(); ++i) {
        if (m_streams.at(i).endpointId != endpointId || m_streams.at(i).muted == muted) {
            continue;
        }
        m_streams[i].muted = muted;
        Q_EMIT dataChanged(index(i), index(i), { MutedRole });
    }
}

void RemoteVideoModel::add(int streamId, const QString &endpointId, const QString &name, const QString &avatarUrl)
{
    for (const Stream &stream : m_streams) {
        if (stream.streamId == streamId) {
            return;
        }
    }

    Stream stream;
    stream.streamId = streamId;
    stream.endpointId = endpointId;
    stream.name = name;
    stream.avatarUrl = avatarUrl;

    beginInsertRows(QModelIndex(), m_streams.size(), m_streams.size());
    m_streams.append(stream);
    endInsertRows();
    Q_EMIT countChanged();
}

void RemoteVideoModel::remove(int streamId)
{
    for (int i = 0; i < m_streams.size(); ++i) {
        if (m_streams.at(i).streamId != streamId) {
            continue;
        }
        beginRemoveRows(QModelIndex(), i, i);
        m_streams.removeAt(i);
        endRemoveRows();
        Q_EMIT countChanged();
        return;
    }
}

void RemoteVideoModel::clear()
{
    if (m_streams.isEmpty()) {
        return;
    }
    beginResetModel();
    m_streams.clear();
    endResetModel();
    Q_EMIT countChanged();
}
