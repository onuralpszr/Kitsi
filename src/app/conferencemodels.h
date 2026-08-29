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
    };

    explicit ParticipantModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void add(const QString &name, const QString &jid);
    void remove(const QString &jid);
    void setSpeaking(const QString &endpointId);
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
    };

    QList<Participant> m_participants;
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
    };

    explicit ChatModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void append(const QString &author, const QString &body, const QDateTime &timestamp, bool own);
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
    };

    QList<Message> m_messages;
};
