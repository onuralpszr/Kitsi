// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QThread>
#include <QTimer>
#include <QVariantList>

#include <gst/gst.h>

#include "conferencemodels.h"
#include "media/mediasession.h"
#include "sdp/jinglesdp.h"

class JitsiConference;
class VideoPipeline;
class MediaDevices;
class CameraPortal;
class ScreenPortal;
class ColibriChannel;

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
    Q_PROPERTY(QString email READ email WRITE setEmail NOTIFY emailChanged)
    Q_PROPERTY(QString avatarUrl READ avatarUrl NOTIFY emailChanged)
    Q_PROPERTY(QString cameraId READ cameraId WRITE setCameraId NOTIFY cameraIdChanged)
    Q_PROPERTY(QString microphoneId READ microphoneId WRITE setMicrophoneId NOTIFY microphoneIdChanged)
    Q_PROPERTY(bool cameraEnabled READ cameraEnabled WRITE setCameraEnabled NOTIFY cameraEnabledChanged)
    Q_PROPERTY(bool screenSharing READ screenSharing NOTIFY screenSharingChanged)
    Q_PROPERTY(bool screenSharingAvailable READ screenSharingAvailable CONSTANT)
    Q_PROPERTY(bool microphoneEnabled READ microphoneEnabled WRITE setMicrophoneEnabled NOTIFY microphoneEnabledChanged)
    Q_PROPERTY(int frameRate READ frameRate WRITE setFrameRate NOTIFY frameRateChanged)

    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool isModerator READ isModerator NOTIFY isModeratorChanged)
    Q_PROPERTY(int participantCount READ participantCount NOTIFY participantCountChanged)
    Q_PROPERTY(bool mediaConnected READ mediaConnected NOTIFY mediaConnectedChanged)
    /** One row per remote camera, so the interface can build a tile for each. */
    Q_PROPERTY(RemoteVideoModel *remoteVideos READ remoteVideos CONSTANT)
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
    QString email() const;
    void setEmail(const QString &email);
    /** Our own picture, derived from the address, or empty for initials. */
    QString avatarUrl() const;
    QString cameraId() const;
    void setCameraId(const QString &id);
    QString microphoneId() const;
    void setMicrophoneId(const QString &id);
    bool cameraEnabled() const;
    void setCameraEnabled(bool enabled);
    bool microphoneEnabled() const;
    void setMicrophoneEnabled(bool enabled);
    int frameRate() const;
    void setFrameRate(int frameRate);

    State state() const;
    bool isModerator() const;
    /** Everybody in the room, counting you. */
    int participantCount() const;
    bool mediaConnected() const;
    RemoteVideoModel *remoteVideos();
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
    /**
     * Gives up the preview in @p item.
     *
     * The item is named because pages overlap as one replaces another: the incoming
     * page claims the preview before the outgoing page is torn down, and a
     * teardown that assumed there was only ever one item would cancel the claim
     * that had just been made.
     */
    Q_INVOKABLE void stopPreview(QQuickItem *item);

    /** Draws the remote camera @p id into @p item. */
    Q_INVOKABLE void attachRemoteVideo(int id, QQuickItem *item);

    Q_INVOKABLE void join();

    bool screenSharing() const;
    bool screenSharingAvailable() const;
    /**
     * Offers the desktop's own picker, and sends what is chosen.
     *
     * The shared picture goes out in place of the camera rather than alongside it,
     * so the people watching see it appear where the camera was.
     */
    Q_INVOKABLE void startScreenShare();
    /** Stops sharing and puts the camera back. */
    Q_INVOKABLE void stopScreenShare();
    Q_INVOKABLE void leave();
    /** Sends to the room, or privately to one participant when their jid is given. */
    Q_INVOKABLE void sendChatMessage(const QString &body, const QString &jid = QString());

    /** Moderator only: silences another participant. */
    Q_INVOKABLE void muteParticipant(const QString &jid, bool audio);
    /** Moderator only: removes another participant from the room. */
    Q_INVOKABLE void kickParticipant(const QString &jid);

    /** Saves the chosen name and devices so the next launch remembers them. */
    Q_INVOKABLE void saveSettings();

Q_SIGNALS:
    void serverUrlChanged();
    void displayNameChanged();
    void emailChanged();
    void cameraIdChanged();
    void microphoneIdChanged();
    void cameraEnabledChanged();
    void screenSharingChanged();
    void microphoneEnabledChanged();
    void frameRateChanged();
    void stateChanged();
    void isModeratorChanged();
    void participantCountChanged();
    void mediaConnectedChanged();
    void statusMessageChanged();
    void errorMessageChanged();

private:
    void setState(State state);
    void setStatusMessage(const QString &message);
    void setErrorMessage(const QString &message);
    void loadSettings();
    void attemptPreview();
    /** Reports that the media thread could not show the camera, and what to do next. */
    void previewFailed(const QString &reason);
    /** Connects tiles to their streams as soon as each tile can actually draw. */
    void attachPendingTiles();
    /** Takes the preview down on the thread that owns it, and waits for that. */
    void stopPreviewPipeline();
    /** True when the camera has to be reached through the desktop portal. */
    bool needsPortal() const;
    GstElement *createCameraSource();
    GstElement *createMicrophoneSource();
    /** Makes a video sink that draws into @p item, or null when there is no item. */
    static GstElement *createVideoSink(QQuickItem *item);

    /** Reads the session the focus just offered us and frees the camera for it. */
    void startMedia(const QDomElement &jingle);
    /** Builds and starts the call, once the camera is nobody else's. */
    void answerOffer();
    void stopMedia();
    /** Turns webrtcbin's answer into a session-accept and sends it. */
    void sendSessionAccept(const QString &answerSdp, quint32 audioSsrc, quint32 videoSsrc);
    /** The media thread could not build the call, and what to do about it. */
    void mediaStartFailed(const QString &reason);
    /** Trickles one of our candidates out, or holds it until the accept has gone. */
    void sendLocalCandidate(int mLineIndex, const QString &candidate);
    void flushPendingCandidates();
    void applyRemoteCandidates(const QDomElement &jingle);
    /** Folds a source-add or source-remove into the session already running. */
    void applySourceChange(const QDomElement &jingle, bool added);
    /** Opens the bridge channel and tells the bridge what we want from it. */
    void openBridgeChannel();
    /**
     * Names every remote camera we would like to receive.
     *
     * The bridge sends nothing it has not been asked for by name. A blanket default
     * is not an request, so this has to be rebuilt whenever the sources change.
     */
    void updateVideoConstraints();
    /** Keeps the media layer and the room in step with the mute switches. */
    void applyMuteState();
    /** Keeps the call going when our own camera stops, and tries it once more. */
    void handleCameraFailure(const QString &reason);
    /** Puts the shared screen on the call in place of the camera. */
    void sendSharedScreen(int fd, uint nodeId);
    /** Puts the camera back on the call after sharing ends. */
    void sendCameraAgain();
    /** Takes away the cameras of somebody who has left the room. */
    void dropCamerasOf(const QString &occupantJid);

    JitsiConference *m_conference = nullptr;
    VideoPipeline *m_preview = nullptr;
    MediaDevices *m_devices = nullptr;
    CameraPortal *m_portal = nullptr;
    MediaSession *m_media = nullptr;
    /** Owns the pipelines, so no state change ever blocks the interface. */
    QThread *m_mediaThread = nullptr;
    /** Whether the preview is up, tracked here since the pipeline is on another thread. */
    bool m_previewRunning = false;
    /** Whether the call pipeline is up, tracked here since it is on another thread. */
    bool m_mediaRunning = false;
    /** Whether the last attempt handed the call a camera, for the retry to know. */
    bool m_sentCameraToCall = false;
    /** Set when the camera could not be had and the call went ahead regardless. */
    bool m_joiningWithoutCamera = false;
    ColibriChannel *m_bridge = nullptr;
    JingleSdp::Offer m_offer;
    /** The ICE credentials of our own answer, by media section name. */
    QHash<QString, QPair<QString, QString>> m_localIce;
    /** Candidates found before the accept was sent, which has to go out first. */
    QList<QPair<int, QString>> m_pendingCandidates;
    bool m_acceptSent = false;
    /**
     * True from the moment Join is pressed until the call is over.
     *
     * The camera has one owner at a time: the preview pipeline before a call and the
     * call pipeline during one. Opening it twice is what leaves the picture frozen.
     */
    bool m_inCall = false;
    bool m_waitingForPortal = false;
    /** Set once the portal has said no, so the fallback is not undone by a retry. */
    bool m_portalDenied = false;
    ParticipantModel m_participants;
    ChatModel m_chat;

    QQuickItem *m_previewItem = nullptr;
    /** The item the preview is actually running in, so it is not rebuilt needlessly. */
    QQuickItem *m_runningPreviewItem = nullptr;
    /** Whether the preview item's window has drawn a frame, so its context is usable. */
    bool m_previewWindowHasDrawn = false;
    /**
     * Set once the camera has turned down a format request.
     *
     * A device another application is already using keeps the format it was opened
     * with, so from then on we take what it gives rather than asking again.
     */
    bool m_cameraFormatRefused = false;
    QTimer *m_previewRetryTimer = nullptr;
    QTimer *m_tileRetryTimer = nullptr;
    /** Tiles waiting for a window that has drawn, so their sink can take a context. */
    QList<QPair<int, QPointer<QQuickItem>>> m_pendingTiles;
    /** How many times the camera has been asked for again since it last failed. */
    int m_cameraReopenTries = 0;
    /** A camera picked while ours was switched off, to be sent once it is back on. */
    bool m_cameraChangedWhileOff = false;
    ScreenPortal *m_screen = nullptr;
    bool m_screenSharing = false;
    int m_previewAttempts = 0;
    QString m_serverUrl;
    QString m_displayName;
    QString m_email;
    QString m_cameraId;
    QString m_microphoneId;
    bool m_cameraEnabled = true;
    bool m_microphoneEnabled = true;
    int m_frameRate = 30;
    State m_state = Idle;
    bool m_isModerator = false;
    bool m_mediaConnected = false;
    RemoteVideoModel m_remoteVideos;
    QString m_statusMessage;
    QString m_errorMessage;
};
