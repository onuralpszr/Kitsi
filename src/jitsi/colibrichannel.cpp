// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "colibrichannel.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QWebSocket>

#include "kitsi_jitsi_debug.h"

namespace {
constexpr auto ClassKey = "colibriClass";
}

ColibriChannel::ColibriChannel(QObject *parent)
    : QObject(parent)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    connect(m_socket, &QWebSocket::connected, this, [this]() {
        m_open = true;
        qCDebug(KITSI_JITSI) << "Bridge channel open";
        Q_EMIT opened();
    });

    connect(m_socket, &QWebSocket::disconnected, this, [this]() {
        m_open = false;
        Q_EMIT closed();
    });

    connect(m_socket, &QWebSocket::textMessageReceived, this, &ColibriChannel::handleMessage);

    connect(m_socket, &QWebSocket::errorOccurred, this,
        [this](QAbstractSocket::SocketError) { Q_EMIT errorOccurred(m_socket->errorString()); });
}

ColibriChannel::~ColibriChannel() = default;

void ColibriChannel::open(const QUrl &url)
{
    if (!url.isValid()) {
        Q_EMIT errorOccurred(QStringLiteral("The bridge did not give us a channel address"));
        return;
    }
    qCDebug(KITSI_JITSI) << "Opening bridge channel";
    m_socket->open(url);
}

void ColibriChannel::close()
{
    m_socket->close();
    m_open = false;
}

bool ColibriChannel::isOpen() const { return m_open; }

void ColibriChannel::send(const QByteArray &payload)
{
    if (!m_open) {
        return;
    }
    m_socket->sendTextMessage(QString::fromUtf8(payload));
}

QByteArray ColibriChannel::buildReceiverVideoConstraints(
    int lastN, const QHash<QString, int> &perSource, int defaultMaxHeight)
{
    QJsonObject constraints;
    for (auto it = perSource.constBegin(); it != perSource.constEnd(); ++it) {
        constraints.insert(it.key(), QJsonObject { { QStringLiteral("maxHeight"), it.value() } });
    }

    QJsonObject message;
    message.insert(QLatin1String(ClassKey), QStringLiteral("ReceiverVideoConstraints"));
    message.insert(QStringLiteral("lastN"), lastN);
    message.insert(
        QStringLiteral("defaultConstraints"), QJsonObject { { QStringLiteral("maxHeight"), defaultMaxHeight } });
    message.insert(QStringLiteral("constraints"), constraints);
    message.insert(QStringLiteral("onStageSources"), QJsonArray());
    message.insert(QStringLiteral("selectedSources"), QJsonArray());

    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}

QByteArray ColibriChannel::buildAudioSubscription()
{
    QJsonObject message;
    message.insert(QLatin1String(ClassKey), QStringLiteral("ReceiverAudioSubscription"));
    message.insert(QStringLiteral("all"), true);
    message.insert(QStringLiteral("include"), QJsonArray());
    message.insert(QStringLiteral("exclude"), QJsonArray());
    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}

QByteArray ColibriChannel::buildSourceVideoType(const QString &sourceName, const QString &videoType)
{
    QJsonObject message;
    message.insert(QLatin1String(ClassKey), QStringLiteral("SourceVideoTypeMessage"));
    message.insert(QStringLiteral("sourceName"), sourceName);
    message.insert(QStringLiteral("videoType"), videoType);
    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}

void ColibriChannel::setReceiverVideoConstraints(int lastN, const QHash<QString, int> &perSource, int defaultMaxHeight)
{
    send(buildReceiverVideoConstraints(lastN, perSource, defaultMaxHeight));
}

void ColibriChannel::subscribeToAllAudio() { send(buildAudioSubscription()); }

void ColibriChannel::sendSourceVideoType(const QString &sourceName, const QString &videoType)
{
    send(buildSourceVideoType(sourceName, videoType));
}

void ColibriChannel::handleMessage(const QString &message)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(message.toUtf8(), &parseError);
    if (document.isNull() || !document.isObject()) {
        qCWarning(KITSI_JITSI) << "Bridge sent something that is not a JSON object:" << parseError.errorString();
        return;
    }

    const QJsonObject object = document.object();
    const QString messageClass = object.value(QLatin1String(ClassKey)).toString();

    if (messageClass == QLatin1String("DominantSpeakerEndpointChangeEvent")) {
        Q_EMIT dominantSpeakerChanged(object.value(QStringLiteral("dominantSpeakerEndpoint")).toString());
        return;
    }

    if (messageClass == QLatin1String("ForwardedSources")) {
        QStringList sources;
        const QJsonArray array = object.value(QStringLiteral("forwardedSources")).toArray();
        for (const QJsonValue &value : array) {
            sources.append(value.toString());
        }
        Q_EMIT forwardedSourcesChanged(sources);
        return;
    }

    if (messageClass == QLatin1String("EndpointConnectivityStatusChangeEvent")) {
        Q_EMIT endpointConnectivityChanged(
            object.value(QStringLiteral("endpoint")).toString(), object.value(QStringLiteral("active")).toBool());
        return;
    }

    // ServerHello and the endpoint message relay are not acted on yet.
    qCDebug(KITSI_JITSI) << "Unhandled bridge message" << messageClass;
}
