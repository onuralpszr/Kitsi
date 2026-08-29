// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QQuickItem>
#include <QTimer>

#include <gst/gst.h>

#include "conferencemodels.h"

class JitsiConference;
class VideoPipeline;
class MediaDevices;
class CameraPortal;

/**
 * What the QML layer talks to: the settings chosen before joining, the join itself,
 * the local camera preview, and the room chat and participant list once inside.
 */
class ConferenceController : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY serverUrlChanged)
    Q_PROPERTY(QString displayName READ displayName WRITE setDisplayName NOTIFY displayNameChanged)
    Q_PROPERTY(QString cameraId READ cameraId WRITE setCameraId NOTIFY cameraIdChanged)
    Q_PROPERTY(QString microphoneId READ microphoneId WRITE setMicrophoneId NOTIFY microphoneIdChanged)
    Q_PROPERTY(bool cameraEnabled READ cameraEnabled WRITE setCameraEnabled NOTIFY cameraEnabledChanged)
    Q_PROPERTY(bool microphoneEnabled READ microphoneEnabled WRITE setMicrophoneEnabled NOTIFY microphoneEnabledChanged)

    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString roomName READ roomName NOTIFY serverUrlChanged)

    Q_PROPERTY(ParticipantModel *participants READ participants CONSTANT)
    Q_PROPERTY(ChatModel *chat READ chat CONSTANT)

public:
    enum State {
        Idle,
        Connecting,
        Joined,
        Failed,
    };
    Q_ENUM(State)

    explicit ConferenceController(QObject *parent = nullptr);
    ~ConferenceController() override;

    QString serverUrl() const;
    void setServerUrl(const QString &url);
    QString displayName() const;
    void setDisplayName(const QString &name);
    QString cameraId() const;
    void setCameraId(const QString &id);
    QString microphoneId() const;
    void setMicrophoneId(const QString &id);
    bool cameraEnabled() const;
    void setCameraEnabled(bool enabled);
    bool microphoneEnabled() const;
    void setMicrophoneEnabled(bool enabled);

    State state() const;
    QString statusMessage() const;
    QString errorMessage() const;
    QString roomName() const;

    ParticipantModel *participants();
    ChatModel *chat();

    /**
     * Starts or restarts the local camera preview inside @p item.
     *
     * The video sink needs the item to already have a scene graph, which is not
     * guaranteed the moment a page is created, so this retries for a short while
     * before reporting a failure.
     */
    Q_INVOKABLE void startPreview(QQuickItem *item);
    Q_INVOKABLE void stopPreview();
    Q_INVOKABLE void join();
    Q_INVOKABLE void leave();
    Q_INVOKABLE void sendChatMessage(const QString &body);

    /** Saves the chosen name and devices so the next launch remembers them. */
    Q_INVOKABLE void saveSettings();

Q_SIGNALS:
    void serverUrlChanged();
    void displayNameChanged();
    void cameraIdChanged();
    void microphoneIdChanged();
    void cameraEnabledChanged();
    void microphoneEnabledChanged();
    void stateChanged();
    void statusMessageChanged();
    void errorMessageChanged();

private:
    void setState(State state);
    void setStatusMessage(const QString &message);
    void setErrorMessage(const QString &message);
    void loadSettings();
    void attemptPreview();
    /** True when the camera has to be reached through the desktop portal. */
    bool needsPortal() const;
    GstElement *createCameraSource();

    JitsiConference *m_conference = nullptr;
    VideoPipeline *m_preview = nullptr;
    MediaDevices *m_devices = nullptr;
    CameraPortal *m_portal = nullptr;
    bool m_waitingForPortal = false;
    ParticipantModel m_participants;
    ChatModel m_chat;

    QQuickItem *m_previewItem = nullptr;
    QTimer *m_previewRetryTimer = nullptr;
    int m_previewAttempts = 0;
    QString m_serverUrl;
    QString m_displayName;
    QString m_cameraId;
    QString m_microphoneId;
    bool m_cameraEnabled = true;
    bool m_microphoneEnabled = true;
    State m_state = Idle;
    QString m_statusMessage;
    QString m_errorMessage;
};
