// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>
#include <QUrl>

class QWebSocket;

/**
 * The Colibri bridge channel, a WebSocket straight to the videobridge.
 *
 * Everything that is about media selection rather than session setup travels here:
 * who is speaking, which streams the bridge is actually forwarding, and how much
 * video this client wants. Jitsi also offers this over an SCTP data channel, but we
 * do not advertise SCTP support, so the bridge gives us the WebSocket instead and
 * we avoid needing an SCTP stack at all.
 */
class ColibriChannel : public QObject
{
    Q_OBJECT

public:
    explicit ColibriChannel(QObject *parent = nullptr);
    ~ColibriChannel() override;

    void open(const QUrl &url);
    void close();
    bool isOpen() const;

    /**
     * Tells the bridge how much video to send.
     *
     * @p lastN caps how many streams arrive at once, -1 meaning no cap.
     * @p perSource maps a source name to the tallest picture wanted for it.
     */
    void setReceiverVideoConstraints(int lastN, const QHash<QString, int> &perSource, int defaultMaxHeight);

    /** Asks for everyone's audio, which is what an ordinary participant wants. */
    void subscribeToAllAudio();

    /** Declares what a local video source actually is, camera or desktop. */
    void sendSourceVideoType(const QString &sourceName, const QString &videoType);

    // Exposed for testing, since these are the payloads the bridge reacts to.
    static QByteArray buildReceiverVideoConstraints(
        int lastN, const QHash<QString, int> &perSource, int defaultMaxHeight);
    static QByteArray buildAudioSubscription();
    static QByteArray buildSourceVideoType(const QString &sourceName, const QString &videoType);

Q_SIGNALS:
    void opened();
    void closed();
    void errorOccurred(const QString &message);
    /** The bridge decided who the room is listening to. Empty means nobody. */
    void dominantSpeakerChanged(const QString &endpointId);
    /** The set of sources the bridge is currently sending us. */
    void forwardedSourcesChanged(const QStringList &sources);
    /** A participant's connection went good or bad. */
    void endpointConnectivityChanged(const QString &endpointId, bool active);

private Q_SLOTS:
    /** Slot so tests can feed it recorded bridge messages directly. */
    void handleMessage(const QString &message);

private:
    void send(const QByteArray &payload);

    QWebSocket *m_socket = nullptr;
    bool m_open = false;
};
