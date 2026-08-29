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
    };
}

void ChatModel::append(const QString &author, const QString &body, const QDateTime &timestamp, bool own)
{
    Message message;
    message.author = author;
    message.body = body;
    message.timestamp = timestamp.isValid() ? timestamp : QDateTime::currentDateTime();
    message.own = own;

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
