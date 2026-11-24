// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "conferencecontroller.h"

#include <KLocalizedString>

#include <KConfigGroup>
#include <KSharedConfig>

#include <QQuickItem>
#include <QQuickWindow>
#include <QThread>

#include <unistd.h>

#include "gravatar.h"
#include "jitsi/colibrichannel.h"
#include "jitsi/jitsiconference.h"
#include "kitsi_media_debug.h"
#include "kitsi_xmpp_debug.h"
#include "media/camerasource.h"
#include "media/videopipeline.h"
#include "mediadevices.h"
#include "portal/cameraportal.h"
#include "portal/screenportal.h"

namespace {
/** The tallest picture worth sending, and worth asking for when there is one to show. */
constexpr int PreferredVideoHeight = 720;

/**
 * How tall a picture to ask for from each camera, given how many there are.
 *
 * The bridge sends exactly what it is asked for and nothing negotiates this down:
 * Kitsi sends no congestion feedback, so asking five people for 720p each means
 * asking for the better part of ten megabits and getting it. That saturates an
 * ordinary connection, packets start dropping, and the first casualty is the ICE
 * consent exchange, which takes the whole call with it when it fails.
 *
 * A tile in a grid of five is a few hundred pixels tall, so the sizes below are
 * what is actually being looked at rather than a request nobody can carry.
 */
int heightForTileCount(int cameras)
{
    if (cameras <= 1) {
        return 720;
    }
    if (cameras <= 4) {
        return 360;
    }
    return 180;
}

/** How long to let PipeWire finish releasing the camera, in milliseconds. */
constexpr int CameraHandoverDelay = 400;
/** How long to leave the camera alone before asking for it again. */
constexpr int CameraReopenDelay = 1200;
/**
 * How many times to ask for the camera again before leaving it off.
 *
 * A browser handing a camera back does not do it the moment it is asked, so the
 * device can stay busy for a few seconds after it looks free. Asking a handful of
 * times over that window is the difference between switching between two programs
 * working and appearing not to.
 */
constexpr int CameraReopenTries = 4;
/**
 * How often a still screen repeats its last frame, in milliseconds.
 *
 * Enough that a screen nobody is touching still arrives, and slow enough that
 * showing a still picture costs almost nothing to send.
 */
constexpr int ScreenRepeatInterval = 200;
}

ConferenceController::ConferenceController(QObject *parent)
    : QObject(parent)
    , m_conference(new JitsiConference(this))
    , m_preview(new VideoPipeline(this))
    , m_devices(MediaDevices::instance())
    , m_portal(new CameraPortal(this))
    , m_media(new MediaSession(this))
    , m_mediaThread(new QThread(this))
    , m_bridge(new ColibriChannel(this))
    , m_previewRetryTimer(new QTimer(this))
    , m_tileRetryTimer(new QTimer(this))
    , m_screen(new ScreenPortal(this))
{
    // The pipeline is driven across a thread boundary, so both of these have to be
    // something Qt knows how to carry in a queued call.
    qRegisterMetaType<QQuickItem *>();
    qRegisterMetaType<GstElement *>();
    qRegisterMetaType<quint32>("quint32");

    loadSettings();

    // Pipelines live here, not on the thread drawing the interface. A state change
    // blocks until every element agrees, and a video sink cannot agree until Qt's
    // render thread has handed it a context, which that thread will not do while
    // the interface thread is blocked waiting for it. Kept on one thread, that is
    // a deadlock; kept apart, both sides can get on with their work.
    m_mediaThread->setObjectName(QStringLiteral("kitsi-media"));
    m_preview->setParent(nullptr);
    m_preview->moveToThread(m_mediaThread);
    m_media->setParent(nullptr);
    m_media->moveToThread(m_mediaThread);
    m_mediaThread->start();

    m_previewRetryTimer->setInterval(300);
    connect(m_previewRetryTimer, &QTimer::timeout, this, &ConferenceController::attemptPreview);

    m_tileRetryTimer->setInterval(200);
    connect(m_tileRetryTimer, &QTimer::timeout, this, &ConferenceController::attachPendingTiles);

    connect(m_screen, &ScreenPortal::shareReady, this, &ConferenceController::sendSharedScreen);
    connect(m_screen, &ScreenPortal::shareFailed, this, [this](const QString &reason) {
        setErrorMessage(reason);
        if (m_screenSharing) {
            m_screenSharing = false;
            Q_EMIT screenSharingChanged();
        }
    });
    // Stopping from the desktop's own indicator has to reach the call as well, or
    // the sharing goes on being advertised after the picture behind it has gone.
    connect(m_screen, &ScreenPortal::shareStopped, this, &ConferenceController::stopScreenShare);

    connect(m_portal, &CameraPortal::accessGranted, this, [this]() {
        m_waitingForPortal = false;
        if (CameraPortal::isSandboxed()) {
            m_devices->addPortalCameras(m_portal->openRemote());
        }
        attemptPreview();
    });

    connect(m_portal, &CameraPortal::accessDenied, this, [this](const QString &reason) {
        m_waitingForPortal = false;
        m_portalDenied = true;
        m_previewRetryTimer->stop();

        // Being refused the portal is not the end of it outside a sandbox, where the
        // devices may still be reachable directly.
        if (!m_devices->cameras().isEmpty() && !CameraPortal::isSandboxed()) {
            qCWarning(KITSI_MEDIA) << "Camera portal refused:" << reason << "- falling back to the device directly";
            attemptPreview();
            return;
        }

        setErrorMessage(reason);
    });

    connect(m_preview, &VideoPipeline::errorOccurred, this, &ConferenceController::setErrorMessage);

    connect(m_preview, &VideoPipeline::started, this, [this]() {
        m_previewRunning = true;
        m_previewAttempts = 0;
        // One transient refusal, at startup or while the device changed hands,
        // should not condemn the rest of the session to the fallback path.
        m_cameraFormatRefused = false;
        m_previewRetryTimer->stop();
        m_runningPreviewItem = m_previewItem;
        setStatusMessage(QString());
        setErrorMessage(QString());
    });

    connect(m_preview, &VideoPipeline::failed, this, &ConferenceController::previewFailed);

    connect(m_conference, &JitsiConference::statusChanged, this, &ConferenceController::setStatusMessage);

    // Every stanza, under org.kde.kitsi.xmpp. Without this a conference that goes
    // wrong is a silent one, and the interesting part is always what was on the
    // wire just before it stopped.
    connect(m_conference, &JitsiConference::frameLogged, this,
        [](bool outgoing, const QString &xml) { qCDebug(KITSI_XMPP) << (outgoing ? "-->" : "<--") << xml; });

    connect(m_conference, &JitsiConference::errorOccurred, this, [this](const QString &message) {
        setErrorMessage(message);
        setState(Failed);
        // The call is not happening, so give the camera back to the preview.
        m_inCall = false;
        stopMedia();
        attemptPreview();
    });

    connect(m_conference, &JitsiConference::joined, this, [this](const QString &) {
        setState(Joined);
        setStatusMessage(QString());
    });

    connect(m_conference, &JitsiConference::participantJoined, &m_participants, &ParticipantModel::add);

    // Somebody arriving or leaving changes what is worth receiving, and the bridge
    // only sends what it has been asked for. Nobody should have to rejoin a call to
    // be seen, so the request is rebuilt whenever the room changes.
    connect(m_conference, &JitsiConference::participantJoined, this,
        [this](const QString &, const QString &) { updateVideoConstraints(); });

    connect(
        m_conference, &JitsiConference::participantLeft, this, [this](const QString &) { updateVideoConstraints(); });

    connect(&m_participants, &ParticipantModel::countChanged, this, &ConferenceController::participantCountChanged);

    connect(m_conference, &JitsiConference::participantLeft, &m_participants, &ParticipantModel::remove);
    connect(m_conference, &JitsiConference::participantLeft, this, &ConferenceController::dropCamerasOf);

    connect(m_conference, &JitsiConference::chatMessageReceived, this,
        [this](const QString &occupantJid, const QString &body, const QDateTime &timestamp, bool, bool isPrivate) {
            const QString own = m_conference->endpointId();
            const bool isOwn = occupantJid.section(QLatin1Char('/'), 1) == own;
            const QString author = m_conference->nicknameFor(occupantJid);
            m_chat.append(
                author, body, timestamp, isOwn, isPrivate ? occupantJid : QString(), isPrivate ? author : QString());
        });

    connect(m_conference, &JitsiConference::sessionInitiateReceived, this, &ConferenceController::startMedia);

    connect(m_conference, &JitsiConference::transportInfoReceived, this, &ConferenceController::applyRemoteCandidates);

    connect(m_conference, &JitsiConference::sourcesChanged, this, &ConferenceController::applySourceChange);

    connect(m_conference, &JitsiConference::moderatorChanged, this, [this](bool moderator) {
        m_isModerator = moderator;
        Q_EMIT isModeratorChanged();
    });

    connect(m_conference, &JitsiConference::participantRoleChanged, &m_participants, &ParticipantModel::setModerator);

    connect(m_conference, &JitsiConference::participantVideoMutedChanged, this,
        [this](const QString &jid, bool muted) { m_remoteVideos.setMuted(jid.section(QLatin1Char('/'), 1), muted); });

    connect(m_conference, &JitsiConference::participantIdentityChanged, this,
        [this](const QString &jid, const QString &email, const QString &avatarUrl) {
            m_participants.setAvatarUrl(jid, Gravatar::pictureFor(email, avatarUrl));
        });

    connect(m_conference, &JitsiConference::muteRequested, this, [this](bool audio, bool muted) {
        if (!muted) {
            // Being asked to unmute is a request, not an instruction. Switching
            // somebody's microphone on for them is not ours to do.
            setStatusMessage(audio ? i18n("A moderator would like you to unmute.")
                                   : i18n("A moderator would like you to turn your camera on."));
            return;
        }

        setStatusMessage(audio ? i18n("A moderator muted you.") : i18n("A moderator turned your camera off."));
        if (audio) {
            setMicrophoneEnabled(false);
        } else {
            setCameraEnabled(false);
        }
    });

    connect(m_media, &MediaSession::answerReady, this, &ConferenceController::sendSessionAccept);

    connect(m_media, &MediaSession::started, this, [this]() {
        m_mediaRunning = true;
        m_cameraFormatRefused = false;
    });

    connect(m_media, &MediaSession::startFailed, this, &ConferenceController::mediaStartFailed);

    connect(m_media, &MediaSession::localCandidate, this, &ConferenceController::sendLocalCandidate);

    connect(m_media, &MediaSession::errorOccurred, this, &ConferenceController::setErrorMessage);
    connect(m_media, &MediaSession::cameraFailed, this, &ConferenceController::handleCameraFailure);

    connect(m_media, &MediaSession::connectedChanged, this, [this](bool connected) {
        if (m_mediaConnected == connected) {
            return;
        }
        m_mediaConnected = connected;
        Q_EMIT mediaConnectedChanged();
        setStatusMessage(connected ? QString() : i18n("Reconnecting the call."));
    });

    connect(m_media, &MediaSession::remoteVideoAdded, this, [this](int id, quint32 ssrc) {
        // Work out whose camera this is, so the tile can carry their name and
        // picture rather than being an anonymous black rectangle.
        QString name;
        QString avatarUrl;

        const JingleSdp::SourceOwner owner = m_offer.sources.value(ssrc);
        if (!owner.endpointId.isEmpty()) {
            const QString jid = m_conference->occupantJidFor(owner.endpointId);
            name = m_conference->nicknameFor(jid);
            avatarUrl = m_participants.avatarUrlFor(jid);
        }

        m_remoteVideos.add(id, owner.endpointId, name, avatarUrl);
    });

    connect(m_media, &MediaSession::remoteVideoRemoved, this, [this](int id) {
        m_remoteVideos.remove(id);
        m_pendingTiles.removeIf([id](const auto &tile) { return tile.first == id; });
    });

    connect(m_bridge, &ColibriChannel::opened, this, [this]() {
        m_bridge->subscribeToAllAudio();
        updateVideoConstraints();
        m_bridge->sendSourceVideoType(m_conference->endpointId() + QStringLiteral("-v0"), QStringLiteral("camera"));
    });

    connect(m_bridge, &ColibriChannel::dominantSpeakerChanged, &m_participants, &ParticipantModel::setSpeaking);

    // What the bridge says it is forwarding is the ground truth about whether our
    // request was understood, so it is worth having in the log.
    connect(m_bridge, &ColibriChannel::forwardedSourcesChanged, this,
        [](const QStringList &sources) { qCDebug(KITSI_MEDIA) << "The bridge is forwarding" << sources; });
}

ConferenceController::~ConferenceController()
{
    // Said plainly, because a log that simply stops leaves no way to tell somebody
    // closing the window from the program falling over, and those want opposite
    // answers from whoever reads it afterwards.
    qCDebug(KITSI_MEDIA) << "Kitsi is closing";

    // On the way out, and only here, it is right to wait: the pipelines have to be
    // taken down on the thread that owns them, and that thread has to outlive it.
    QMetaObject::invokeMethod(m_media, &MediaSession::stop, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_preview, &VideoPipeline::stop, Qt::BlockingQueuedConnection);
    m_previewRunning = false;
    m_runningPreviewItem = nullptr;
    m_mediaThread->quit();
    m_mediaThread->wait();
    delete m_preview;
    delete m_media;
}

void ConferenceController::stopPreviewPipeline()
{
    m_previewRunning = false;
    m_runningPreviewItem = nullptr;

    // Queued, never blocking. Waiting here would undo the whole point of putting
    // the pipelines on their own thread: opening a camera another application is
    // holding can take seconds, and an interface that waits for that is an
    // interface that has frozen, whatever the reason turns out to be.
    QMetaObject::invokeMethod(m_preview, &VideoPipeline::stop, Qt::QueuedConnection);
}

QString ConferenceController::serverUrl() const { return m_serverUrl; }

void ConferenceController::setServerUrl(const QString &url)
{
    if (m_serverUrl == url) {
        return;
    }
    m_serverUrl = url;
    Q_EMIT serverUrlChanged();
    saveSettings();
}

QString ConferenceController::displayName() const { return m_displayName; }

void ConferenceController::setDisplayName(const QString &name)
{
    if (m_displayName == name) {
        return;
    }
    m_displayName = name;
    Q_EMIT displayNameChanged();
    saveSettings();
    m_conference->setNickname(name.trimmed());
}

QString ConferenceController::email() const { return m_email; }

void ConferenceController::setEmail(const QString &email)
{
    if (m_email == email) {
        return;
    }
    m_email = email;
    Q_EMIT emailChanged();
    saveSettings();
    m_conference->setIdentity(m_email, QString());
}

QString ConferenceController::avatarUrl() const { return Gravatar::urlForEmail(m_email); }

QString ConferenceController::cameraId() const { return m_cameraId; }

void ConferenceController::setCameraId(const QString &id)
{
    if (m_cameraId == id) {
        return;
    }
    m_cameraId = id;
    Q_EMIT cameraIdChanged();
    saveSettings();

    if (m_mediaRunning) {
        // A shared screen is still sent; the new camera follows once sharing stops.
        if (!m_cameraEnabled) {
            m_cameraChangedWhileOff = true;
        } else if (!m_screenSharing) {
            sendCameraAgain();
        }
        return;
    }

    // Switching camera while the preview is up should show the new one at once.
    if (m_previewRunning && m_previewItem) {
        stopPreviewPipeline();
        m_runningPreviewItem = nullptr;
        startPreview(m_previewItem);
    }
}

QString ConferenceController::microphoneId() const { return m_microphoneId; }

void ConferenceController::setMicrophoneId(const QString &id)
{
    if (m_microphoneId == id) {
        return;
    }
    m_microphoneId = id;
    Q_EMIT microphoneIdChanged();
    saveSettings();

    if (m_mediaRunning) {
        GstElement *microphone = createMicrophoneSource();
        QMetaObject::invokeMethod(m_media, "replaceAudioSource", Qt::QueuedConnection, Q_ARG(GstElement *, microphone));
    }
}

int ConferenceController::frameRate() const { return m_frameRate; }

void ConferenceController::setFrameRate(int frameRate)
{
    if (m_frameRate == frameRate || frameRate <= 0) {
        return;
    }
    m_frameRate = frameRate;
    Q_EMIT frameRateChanged();
    saveSettings();
    QMetaObject::invokeMethod(m_media, "setSendFramerate", Qt::QueuedConnection, Q_ARG(int, m_frameRate));
}

bool ConferenceController::cameraEnabled() const { return m_cameraEnabled; }

void ConferenceController::setCameraEnabled(bool enabled)
{
    if (m_cameraEnabled == enabled) {
        return;
    }
    m_cameraEnabled = enabled;
    m_cameraReopenTries = 0;
    Q_EMIT cameraEnabledChanged();
    saveSettings();

    if (m_mediaRunning && enabled && m_cameraChangedWhileOff && !m_screenSharing) {
        m_cameraChangedWhileOff = false;
        sendCameraAgain();
    }
    applyMuteState();

    if (m_mediaRunning) {
        // In a call the session handles the camera, including giving the device
        // back while it is switched off.
        return;
    }

    if (!enabled) {
        stopPreviewPipeline();
        m_runningPreviewItem = nullptr;
    } else if (m_previewItem) {
        startPreview(m_previewItem);
    }
}

bool ConferenceController::microphoneEnabled() const { return m_microphoneEnabled; }

void ConferenceController::setMicrophoneEnabled(bool enabled)
{
    if (m_microphoneEnabled == enabled) {
        return;
    }
    m_microphoneEnabled = enabled;
    Q_EMIT microphoneEnabledChanged();
    saveSettings();
    applyMuteState();
}

ConferenceController::State ConferenceController::state() const { return m_state; }

bool ConferenceController::isModerator() const { return m_isModerator; }

int ConferenceController::participantCount() const
{
    // The model holds the other people in the room. You are in it too, and every
    // other client counts you, so a room with one other person has two people in it.
    return m_state == Joined ? m_participants.rowCount() + 1 : m_participants.rowCount();
}

bool ConferenceController::mediaConnected() const { return m_mediaConnected; }

RemoteVideoModel *ConferenceController::remoteVideos() { return &m_remoteVideos; }

QString ConferenceController::statusMessage() const { return m_statusMessage; }

QString ConferenceController::errorMessage() const { return m_errorMessage; }

QString ConferenceController::roomName() const { return ConferenceAddress::fromUrl(QUrl(m_serverUrl)).room; }

ParticipantModel *ConferenceController::participants() { return &m_participants; }

ChatModel *ConferenceController::chat() { return &m_chat; }

void ConferenceController::startPreview(QQuickItem *item)
{
    if (!item) {
        return;
    }

    if (m_previewItem != item) {
        // A different item means a different window, which has its own context and
        // may not have drawn anything yet.
        m_previewWindowHasDrawn = false;
    }

    m_previewItem = item;
    m_previewAttempts = 0;
    setErrorMessage(QString());
    attemptPreview();
}

void ConferenceController::attemptPreview()
{
    if (!m_previewItem) {
        m_previewRetryTimer->stop();
        return;
    }

    // The video sink draws through Qt's scene graph and takes its OpenGL context
    // from it, so until that exists the sink cannot even reach READY. Building the
    // pipeline anyway produces one that never prerolls, and tearing that down while
    // its sink waits for a preroll that will never come deadlocks the two threads
    // against each other for as long as the application is willing to run. So
    // nothing is built until there is genuinely somewhere for the picture to go.
    QQuickWindow *window = m_previewItem->window();
    if (!window || !window->isSceneGraphInitialized() || m_previewItem->width() <= 0 || m_previewItem->height() <= 0) {
        m_previewRetryTimer->start();
        return;
    }

    if (!m_previewWindowHasDrawn) {
        // An initialised scene graph is necessary but not sufficient: the context
        // the sink borrows is only usable once the window has actually drawn with
        // it. Waiting for a frame to be swapped is how we know that has happened,
        // rather than guessing at a delay that is too short on a slow machine and
        // wasted on a fast one.
        m_previewRetryTimer->stop();
        connect(
            window, &QQuickWindow::frameSwapped, this,
            [this]() {
                m_previewWindowHasDrawn = true;
                attemptPreview();
            },
            Qt::SingleShotConnection);
        return;
    }

    if (!m_cameraEnabled) {
        m_previewRetryTimer->stop();
        stopPreviewPipeline();
        return;
    }

    if (m_waitingForPortal) {
        // The portal is showing a permission prompt, so nothing to do until it answers.
        m_previewRetryTimer->stop();
        return;
    }

    if (m_inCall && m_mediaRunning) {
        // The call holds the camera now, and splitting the frames it is already
        // sending is both cheaper and more honest than opening the device again.
        m_previewRetryTimer->stop();
        stopPreviewPipeline();
        m_media->setLocalVideoSink(createVideoSink(m_previewItem));
        return;
    }

    if (needsPortal() && m_portal->pipeWireFd() < 0) {
        m_previewRetryTimer->stop();
        m_waitingForPortal = true;
        setStatusMessage(i18n("Waiting for camera permission."));
        m_portal->requestAccess();
        return;
    }

    if (m_previewRunning && m_previewItem == m_runningPreviewItem) {
        // Already showing this camera in this item. Tearing that down to build the
        // same thing again is how the picture ends up stuttering, and how two
        // threads end up dismantling one pipeline at once.
        m_previewRetryTimer->stop();
        return;
    }

    GstElement *source = createCameraSource();
    if (!source) {
        m_previewRetryTimer->stop();
        setErrorMessage(i18n("No camera was found."));
        return;
    }

    // The answer comes back by signal, on the interface thread, once the media
    // thread has actually built the thing.
    // The sink is made here, where Qt's OpenGL context can be had; the media thread
    // gets a finished one and only has to build the pipeline around it.
    QMetaObject::invokeMethod(m_preview, "startCapture", Qt::QueuedConnection,
        Q_ARG(GstElement *, createVideoSink(m_previewItem)), Q_ARG(GstElement *, source));
}

void ConferenceController::previewFailed(const QString &reason)
{
    m_previewRunning = false;
    m_runningPreviewItem = nullptr;
    qCWarning(KITSI_MEDIA) << "The preview did not start, attempt" << m_previewAttempts << ":" << reason;

    // The most likely reason to land here is that the camera is already in use by
    // something else, at a format it will not change while that lasts. The next
    // attempt takes whatever it is producing instead of asking for anything.
    if (!m_cameraFormatRefused) {
        qCDebug(KITSI_MEDIA) << "The camera would not take the format it was asked for:" << reason
                             << "- trying it as it is";
        m_cameraFormatRefused = true;
        m_previewRetryTimer->start();
        return;
    }

    if (++m_previewAttempts < 6) {
        // Say what is happening rather than showing a black rectangle in silence.
        setStatusMessage(i18n("Waiting for the camera."));
        m_previewRetryTimer->start();
        return;
    }

    m_previewRetryTimer->stop();
    setStatusMessage(QString());
    setErrorMessage(i18n("Your camera could not be started. Another application may be using it."));
}

void ConferenceController::stopPreview(QQuickItem *item)
{
    if (item && m_previewItem != item) {
        // Somebody else has the preview now. This is an old page on its way out.
        return;
    }

    m_previewRetryTimer->stop();
    m_previewItem = nullptr;
    stopPreviewPipeline();
    if (m_mediaRunning) {
        QMetaObject::invokeMethod(m_media, "setLocalVideoSink", Qt::QueuedConnection, Q_ARG(GstElement *, nullptr));
    }
}

void ConferenceController::attachRemoteVideo(int id, QQuickItem *item)
{
    if (!item) {
        return;
    }

    // A tile that has only just been created has no window yet, and a sink cannot
    // borrow a context from a window that has not drawn. Rather than fail and leave
    // a black rectangle, the request waits until the tile is genuinely ready.
    //
    // The whole list of tiles is rebuilt whenever a camera comes or goes, so a
    // stream can be asked for again with a different item. The newest item is the
    // live one; an older entry for the same stream refers to something already
    // destroyed and has to give way to it rather than turn it down.
    for (auto &pending : m_pendingTiles) {
        if (pending.first == id) {
            pending.second = item;
            attachPendingTiles();
            return;
        }
    }

    m_pendingTiles.append({ id, QPointer<QQuickItem>(item) });
    attachPendingTiles();
}

void ConferenceController::attachPendingTiles()
{
    if (m_pendingTiles.isEmpty()) {
        m_tileRetryTimer->stop();
        return;
    }

    bool waiting = false;

    for (int i = m_pendingTiles.size() - 1; i >= 0; --i) {
        const auto [id, item] = m_pendingTiles.at(i);

        if (!item || !m_mediaRunning) {
            // The tile went away, or there is no call to attach it to.
            if (!item) {
                m_pendingTiles.removeAt(i);
            } else {
                waiting = true;
            }
            continue;
        }

        QQuickWindow *window = item->window();
        if (!window || !window->isSceneGraphInitialized() || item->width() <= 0 || item->height() <= 0) {
            waiting = true;
            continue;
        }

        GstElement *sink = createVideoSink(item);
        if (!sink) {
            // The context was not usable yet after all. Try again shortly.
            waiting = true;
            continue;
        }

        m_pendingTiles.removeAt(i);
        QMetaObject::invokeMethod(
            m_media, "setRemoteVideoSink", Qt::QueuedConnection, Q_ARG(int, id), Q_ARG(GstElement *, sink));
    }

    if (waiting) {
        m_tileRetryTimer->start();
    } else {
        m_tileRetryTimer->stop();
    }
}

GstElement *ConferenceController::createVideoSink(QQuickItem *item)
{
    if (!item) {
        return nullptr;
    }

    GstElement *sink = gst_element_factory_make("qml6glsink", nullptr);
    if (!sink) {
        qCWarning(KITSI_MEDIA) << "The qml6 video sink is missing, so nothing can be drawn";
        return nullptr;
    }

    // A sink joins a call that is already running, and by default a sink holds up
    // the whole pipeline until it has been given its first picture to show. A
    // camera that is muted, or one whose first frame is still on its way, therefore
    // stops every other stream from starting: the sound plays, because that side
    // got going first, and every picture in the call sits still. Saying that this
    // sink will start on its own leaves the rest of the call alone, and the tile
    // draws as soon as something arrives for it.
    g_object_set(sink, "widget", item, nullptr);
    MediaSession::settleLateSink(sink);

    // Taken to READY here, on the thread that owns the scene graph. The sink
    // borrows Qt's OpenGL context to do it, and asking for that from the media
    // thread fails with "could not initialize window system" - which is silent
    // enough that the tile simply stays black. The element is not in a pipeline
    // yet, so this blocks nothing and cannot deadlock.
    if (gst_element_set_state(sink, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE) {
        // Not yet: the window has not drawn with the context this borrows. The
        // caller will come back.
        gst_element_set_state(sink, GST_STATE_NULL);
        gst_object_unref(sink);
        return nullptr;
    }

    return sink;
}

void ConferenceController::join()
{
    const ConferenceAddress address = ConferenceAddress::fromUrl(QUrl(m_serverUrl));
    if (!address.isValid()) {
        setErrorMessage(i18n("That is not a conference address."));
        setState(Failed);
        return;
    }

    if (m_displayName.trimmed().isEmpty()) {
        setErrorMessage(i18n("Please choose a name to join with."));
        setState(Failed);
        return;
    }

    saveSettings();

    m_joiningWithoutCamera = false;

    // Say who we are before joining, so the room has it from our first presence.
    m_conference->setIdentity(m_email, QString());

    stopMedia();
    m_participants.clear();
    m_chat.clear();
    setErrorMessage(QString());
    setState(Connecting);

    // Joining takes a few seconds, and there is no reason to stare at a black
    // rectangle for them, so the preview keeps the camera until the call wants it.
    m_inCall = true;

    m_conference->join(address, m_displayName.trimmed());
}

void ConferenceController::leave()
{
    qCDebug(KITSI_MEDIA) << "Leaving the call";
    m_inCall = false;
    stopMedia();
    m_conference->leave();
    m_participants.clear();
    setState(Idle);
    setStatusMessage(QString());
}

void ConferenceController::startMedia(const QDomElement &jingle)
{
    QString error;
    m_offer = JingleSdp::offerFromJingle(jingle, &error);
    if (!m_offer.isValid()) {
        qCWarning(KITSI_MEDIA) << "Could not read the session offer:" << error;
        setErrorMessage(i18n("The conference offered a session Kitsi could not read."));
        return;
    }

    // The preview has the camera and the call is about to want it. Letting go is not
    // instant: GStreamer returns from the state change straight away, but PipeWire
    // is still handing the device back underneath, and a camera reopened inside that
    // window answers with "device or resource busy". So the preview is told to stop
    // and the rest of the answer waits a moment for it to actually happen.
    const bool handingOverTheCamera = m_previewRunning;
    stopPreviewPipeline();
    m_runningPreviewItem = nullptr;

    if (handingOverTheCamera) {
        QTimer::singleShot(CameraHandoverDelay, this, &ConferenceController::answerOffer);
        return;
    }

    answerOffer();
}

void ConferenceController::answerOffer()
{
    if (!m_offer.isValid()) {
        return;
    }

    m_acceptSent = false;
    m_pendingCandidates.clear();
    m_localIce.clear();

    MediaSession::LocalStreams streams;
    streams.opusPayloadType = JingleSdp::payloadTypeFor(m_offer, QStringLiteral("opus"));
    streams.vp8PayloadType = JingleSdp::payloadTypeFor(m_offer, QStringLiteral("VP8"));

    // Everything the conference offered for video, so somebody else's VP9 or H264
    // reaches us instead of being dropped for matching no payload type.
    for (const QString &codec : { QStringLiteral("VP8"), QStringLiteral("VP9"), QStringLiteral("H264") }) {
        const int payload = JingleSdp::payloadTypeFor(m_offer, codec);
        if (payload >= 0) {
            streams.receivableVideoCodecs.append({ codec, payload });
        }
    }

    streams.videoMediaIndex = static_cast<int>(m_offer.mids.indexOf(QStringLiteral("video")));

    qCDebug(KITSI_MEDIA) << "Answering session" << m_offer.sid << "with" << m_offer.mids << "opus payload"
                         << streams.opusPayloadType << "vp8 payload" << streams.vp8PayloadType << "receiving"
                         << streams.receivableVideoCodecs.size() << "video codecs";

    // The camera is opened for the call whether or not it is muted, so that
    // unmuting later is a valve moving rather than a new session.
    if (streams.opusPayloadType >= 0) {
        streams.audioSource = createMicrophoneSource();
    }
    if (streams.vp8PayloadType >= 0 && !m_joiningWithoutCamera) {
        streams.videoSource = createCameraSource();
    }

    if (!streams.audioSource && !streams.videoSource) {
        setErrorMessage(i18n("Kitsi found neither a microphone nor a camera to join with."));
    }

    qCDebug(KITSI_MEDIA) << "Sending with microphone" << (streams.audioSource != nullptr) << "and camera"
                         << (streams.videoSource != nullptr);

    m_media->setAudioMuted(!m_microphoneEnabled);
    m_media->setVideoMuted(!m_cameraEnabled);
    m_media->setSendFramerate(m_frameRate);

    m_sentCameraToCall = streams.videoSource != nullptr;
    QMetaObject::invokeMethod(m_media, "start", Qt::QueuedConnection, Q_ARG(QString, m_offer.sdp),
        Q_ARG(MediaSession::LocalStreams, streams));

    // Our own view attaches as soon as there is something behind it. Remote tiles
    // are built by the interface as each camera turns up.
    if (m_previewItem) {
        QMetaObject::invokeMethod(
            m_media, "setLocalVideoSink", Qt::QueuedConnection, Q_ARG(GstElement *, createVideoSink(m_previewItem)));
    }

    openBridgeChannel();
}

void ConferenceController::mediaStartFailed(const QString &reason)
{
    m_mediaRunning = false;
    m_cameraChangedWhileOff = false;

    if (m_sentCameraToCall && !m_cameraFormatRefused) {
        // Very likely the camera refused the format because something else has it.
        // Take what it is producing and answer the offer again.
        qCDebug(KITSI_MEDIA) << "The call would not start:" << reason << "- retrying with the camera as it is";
        m_cameraFormatRefused = true;
        QTimer::singleShot(CameraHandoverDelay, this, &ConferenceController::answerOffer);
        return;
    }

    if (m_sentCameraToCall && !m_joiningWithoutCamera) {
        // The camera cannot be had at all. That is a reason to join without one,
        // not a reason to miss the call: everything else still works, and the
        // camera can be turned on later once whatever holds it lets go.
        qCWarning(KITSI_MEDIA) << "Joining without a camera:" << reason;
        m_joiningWithoutCamera = true;
        setErrorMessage(i18n("Your camera is in use by another application, so the call started without it."));
        QTimer::singleShot(CameraHandoverDelay, this, &ConferenceController::answerOffer);
        return;
    }

    setErrorMessage(reason);

    // Nothing is happening, so give the camera back rather than leaving a black
    // rectangle behind.
    m_inCall = false;
    attemptPreview();
}

void ConferenceController::stopMedia()
{
    m_bridge->close();
    m_mediaRunning = false;
    m_cameraChangedWhileOff = false;
    QMetaObject::invokeMethod(m_media, &MediaSession::stop, Qt::QueuedConnection);
    m_remoteVideos.clear();
    m_pendingTiles.clear();
    m_tileRetryTimer->stop();
    m_offer = JingleSdp::Offer();
    m_localIce.clear();
    m_pendingCandidates.clear();
    m_acceptSent = false;

    if (m_mediaConnected) {
        m_mediaConnected = false;
        Q_EMIT mediaConnectedChanged();
    }
}

void ConferenceController::sendSessionAccept(const QString &answerSdp, quint32 audioSsrc, quint32 videoSsrc)
{
    // The accept carries our ICE credentials, and every candidate trickled after it
    // has to repeat the pair belonging to its own media section.
    const QList<JingleSdp::MediaSection> sections = JingleSdp::parseSdp(answerSdp);
    for (const JingleSdp::MediaSection &section : sections) {
        const QString mid = section.mid.isEmpty() ? section.type : section.mid;
        m_localIce.insert(mid, { section.ufrag, section.pwd });
    }

    const QString endpoint = m_conference->endpointId();
    QList<JingleSdp::LocalSource> sources;

    // Jitsi identifies a stream by its source name, and the names are fixed by
    // convention: the microphone is a0 and the first camera is v0.
    const auto describe = [&](quint32 ssrc, const QString &mediaType, const QString &suffix) {
        if (ssrc == 0) {
            return;
        }
        JingleSdp::LocalSource source = JingleSdp::localSourceFromAnswer(answerSdp, mediaType);

        // The retransmission pairing is only worth repeating if the answer agrees
        // with us about which stream it belongs to. Declaring a pair the bridge
        // cannot match would be worse than declaring none.
        if (source.ssrc != ssrc) {
            source.rtxSsrc = 0;
        }

        source.ssrc = ssrc;
        source.mediaType = mediaType;
        source.name = endpoint + QLatin1Char('-') + suffix;
        if (source.cname.isEmpty()) {
            source.cname = endpoint;
        }
        if (source.msid.isEmpty()) {
            source.msid = QStringLiteral("%1-%2 %1-%2-1").arg(endpoint, mediaType);
        }
        sources.append(source);
    };

    describe(audioSsrc, QStringLiteral("audio"), QStringLiteral("a0"));
    describe(videoSsrc, QStringLiteral("video"), QStringLiteral("v0"));

    qCDebug(KITSI_MEDIA) << "Accepting with audio ssrc" << audioSsrc << "and video ssrc" << videoSsrc;

    QString error;
    const QString accept = JingleSdp::acceptFromSdp(answerSdp, m_offer, sources, &error);
    if (accept.isEmpty()) {
        qCWarning(KITSI_MEDIA) << "Could not build the session accept:" << error;
        setErrorMessage(i18n("Kitsi could not accept the conference session."));
        return;
    }

    m_conference->sendJingle(accept);
    m_acceptSent = true;
    qCDebug(KITSI_MEDIA) << "Session accepted";
    flushPendingCandidates();

    // The room only learns we are muted from presence, so say so once we are in.
    applyMuteState();
}

void ConferenceController::sendLocalCandidate(int mLineIndex, const QString &candidate)
{
    // Candidates found before the accept has gone would name a session the focus
    // does not know about yet, so they wait their turn.
    m_pendingCandidates.append({ mLineIndex, candidate });
    if (m_acceptSent) {
        flushPendingCandidates();
    }
}

namespace {
/**
 * Whether a candidate is worth telling the conference about.
 *
 * Link local addresses only reach the same network segment, so a bridge on the
 * internet can never answer one. Offering them costs a connectivity check each and
 * risks the agent settling on a pair that cannot carry anything.
 */
bool worthOffering(const QString &candidate)
{
    const QStringList parts = candidate.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() < 5) {
        return false;
    }

    const QString address = parts.at(4);
    return !address.startsWith(QLatin1String("fe80:"), Qt::CaseInsensitive)
        && !address.startsWith(QLatin1String("169.254."));
}
}

void ConferenceController::flushPendingCandidates()
{
    const QList<QPair<int, QString>> pending = std::move(m_pendingCandidates);
    m_pendingCandidates.clear();

    for (const auto &[mLineIndex, candidate] : pending) {
        if (!worthOffering(candidate)) {
            qCDebug(KITSI_MEDIA) << "Not offering a candidate nothing outside this network could reach";
            continue;
        }

        const QString mid = m_offer.mids.value(mLineIndex);
        if (mid.isEmpty() || !m_localIce.contains(mid)) {
            continue;
        }

        const auto &[ufrag, pwd] = m_localIce.value(mid);
        const QString stanza = JingleSdp::transportInfoFromCandidate(m_offer.sid, mid, ufrag, pwd, candidate);
        if (!stanza.isEmpty()) {
            m_conference->sendJingle(stanza);
        }
    }
}

void ConferenceController::applyRemoteCandidates(const QDomElement &jingle)
{
    const auto candidates = JingleSdp::candidatesFromTransportInfo(jingle, m_offer.mids);
    for (const auto &[mLineIndex, candidate] : candidates) {
        QMetaObject::invokeMethod(
            m_media, "addRemoteCandidate", Qt::QueuedConnection, Q_ARG(int, mLineIndex), Q_ARG(QString, candidate));
    }
}

void ConferenceController::applySourceChange(const QDomElement &jingle, bool added)
{
    if (!m_mediaRunning || !m_offer.isValid()) {
        return;
    }

    QString error;
    const QString updated = JingleSdp::withUpdatedSources(m_offer.sdp, jingle, added, &error);
    if (updated.isEmpty()) {
        qCDebug(KITSI_MEDIA) << "Nothing to apply from a source change:" << error;
        return;
    }

    qCDebug(KITSI_MEDIA) << (added ? "Someone started sending" : "Someone stopped sending");

    // The offer we hold is kept in step so the next change builds on this one, and
    // so the bridge can be told about a camera that has only just appeared.
    //
    // webrtcbin has to be told: it builds its receive side from the description, so
    // a camera switched on after we joined is never negotiated for and never
    // arrives. Doing so replaces the pads feeding the current tiles, which is why
    // the session drops and rebuilds them rather than leaving them on dead pads.
    m_offer.sdp = updated;

    const QHash<quint32, JingleSdp::SourceOwner> changed = JingleSdp::sourcesFromJingle(jingle);
    for (auto it = changed.constBegin(); it != changed.constEnd(); ++it) {
        if (added) {
            m_offer.sources.insert(it.key(), it.value());
            continue;
        }

        m_offer.sources.remove(it.key());

        // Their decoder and their tile go with them. Left in place, every
        // participant who has ever left keeps threads running for the rest of the
        // call.
        QMetaObject::invokeMethod(m_media, "removeRemoteVideo", Qt::QueuedConnection, Q_ARG(quint32, it.key()));
    }
    updateVideoConstraints();

    // Only when somebody appears. A departure needs no renegotiation, and doing one
    // would interrupt everybody else for nothing.
    if (added) {
        QMetaObject::invokeMethod(m_media, "updateRemoteDescription", Qt::QueuedConnection, Q_ARG(QString, updated));
    }
}

void ConferenceController::dropCamerasOf(const QString &occupantJid)
{
    // Somebody walking out of the room does not always come with a source-remove:
    // the focus tells us about a camera being switched off, but a person who simply
    // leaves just stops being in the room. Their tile then keeps the last picture
    // that ever arrived, which reads as their camera having frozen when in truth
    // they are not here any more.
    const QString endpoint = occupantJid.section(QLatin1Char('/'), 1);
    if (endpoint.isEmpty()) {
        return;
    }

    QList<quint32> theirs;
    for (auto it = m_offer.sources.constBegin(); it != m_offer.sources.constEnd(); ++it) {
        if (it.value().endpointId == endpoint) {
            theirs.append(it.key());
        }
    }

    if (theirs.isEmpty()) {
        return;
    }

    qCDebug(KITSI_MEDIA) << "Taking away" << theirs.size() << "stream(s) left behind by" << endpoint;

    for (const quint32 ssrc : std::as_const(theirs)) {
        m_offer.sources.remove(ssrc);
        QMetaObject::invokeMethod(m_media, "removeRemoteVideo", Qt::QueuedConnection, Q_ARG(quint32, ssrc));
    }

    updateVideoConstraints();
}

void ConferenceController::updateVideoConstraints()
{
    if (!m_bridge->isOpen()) {
        return;
    }

    // Every camera in the room except our own, named. The bridge forwards what it
    // is asked for and nothing else, so a default alone gets us silence.
    QHash<QString, int> wanted;
    const QString own = m_conference->endpointId();

    // Everyone's presence is the fuller picture: the offer only lists what existed
    // when we joined, while people turn cameras on and off throughout a call.
    for (auto it = m_offer.sources.constBegin(); it != m_offer.sources.constEnd(); ++it) {
        const JingleSdp::SourceOwner &owner = it.value();
        if (owner.sourceName.isEmpty() || owner.endpointId == own) {
            continue;
        }
        // The bridge's own mixed streams are not somebody's camera.
        if (owner.endpointId == QLatin1String("jvb") || owner.sourceName.startsWith(QLatin1String("jvb-"))) {
            continue;
        }
        if (!owner.sourceName.contains(QLatin1String("-v"))) {
            continue;
        }
        wanted.insert(owner.sourceName, 0);
    }

    // The height depends on how many there are, so it is filled in once the count
    // is known rather than guessed at per source.
    const int height = heightForTileCount(wanted.size());
    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        it.value() = height;
    }

    qCDebug(KITSI_MEDIA) << "Asking the bridge for" << wanted.size() << "cameras at" << height
                         << "lines:" << wanted.keys();

    // The default stays at nothing, exactly as the web client sends it: anything
    // worth receiving is named above.
    m_bridge->setReceiverVideoConstraints(-1, wanted, 0);
}

void ConferenceController::openBridgeChannel()
{
    if (m_offer.colibriWebSocketUrl.isEmpty()) {
        // Without a bridge channel the call still works, but the bridge decides for
        // itself what to forward and never tells us who is speaking.
        qCWarning(KITSI_MEDIA) << "The conference offered no bridge channel";
        return;
    }

    m_bridge->open(QUrl(m_offer.colibriWebSocketUrl));
}

bool ConferenceController::screenSharing() const { return m_screenSharing; }

bool ConferenceController::screenSharingAvailable() const { return ScreenPortal::isAvailable(); }

void ConferenceController::startScreenShare()
{
    if (m_screenSharing || !m_mediaRunning) {
        return;
    }
    m_screen->requestShare();
}

void ConferenceController::stopScreenShare()
{
    if (!m_screenSharing) {
        return;
    }

    m_screen->stopShare();
    m_screenSharing = false;
    Q_EMIT screenSharingChanged();

    m_conference->setVideoType(QStringLiteral("camera"));
    sendCameraAgain();

    // Back to whatever the camera button says, now that the screen has gone.
    applyMuteState();
}

void ConferenceController::sendSharedScreen(int fd, uint nodeId)
{
    GstElement *source = gst_element_factory_make("pipewiresrc", nullptr);
    if (!source) {
        setErrorMessage(i18n("Kitsi is missing the PipeWire support needed to share a screen."));
        return;
    }

    // The portal hands over a connection and the number of the stream on it. Unlike
    // a camera, which is named, a shared screen exists only for this session, so the
    // number is the only way to say which stream is meant.
    g_object_set(source, "fd", fd, "path", QString::number(nodeId).toUtf8().constData(), nullptr);

    // A desktop that is not being touched produces no frames at all, and a stream
    // that stops arriving is a picture that stops updating for everybody watching.
    // The source is asked to repeat its last frame instead, so a still screen keeps
    // being sent and whoever joins part way through has something to see.
    //
    // Each frame is stamped as it is taken, repeats included. A repeated frame
    // otherwise carries the time of the frame it is a copy of, so the picture going
    // out stops advancing in time while still arriving, and the far side holds it
    // back waiting for a moment that has already passed: what the person watching
    // sees is the screen falling further and further behind.
    g_object_set(source, "do-timestamp", TRUE, "keepalive-time", ScreenRepeatInterval, nullptr);

    // A screen is not a camera: it can be any size and it has no format worth
    // choosing, so only the kind of picture is asked for and the branch it joins
    // does the rest.
    GstCaps *wanted = gst_caps_new_empty_simple("video/x-raw");
    GstElement *wrapped = CameraSource::wrap(source, wanted);
    if (!wrapped) {
        setErrorMessage(i18n("The shared picture could not be prepared."));
        return;
    }

    m_screenSharing = true;
    Q_EMIT screenSharingChanged();

    // Told to the room, so the others show it as a shared screen rather than as a
    // camera that has suddenly changed shape.
    m_conference->setVideoType(QStringLiteral("desktop"));

    QMetaObject::invokeMethod(m_media, "replaceVideoSource", Qt::QueuedConnection, Q_ARG(GstElement *, wrapped));

    // Said once the picture is on its way, so the room is told the stream is live
    // at the moment it actually is.
    applyMuteState();
}

void ConferenceController::sendCameraAgain()
{
    if (!m_mediaRunning) {
        return;
    }

    GstElement *camera = m_cameraEnabled ? createCameraSource() : nullptr;
    QMetaObject::invokeMethod(m_media, "replaceVideoSource", Qt::QueuedConnection, Q_ARG(GstElement *, camera));
}

void ConferenceController::handleCameraFailure(const QString &reason)
{
    qCWarning(KITSI_MEDIA) << "The camera stopped during the call:" << reason;

    // Switching a camera off hands the device back, and a device handed back is
    // not always free again by the time it is asked for. That is a moment's wait
    // rather than a fault, so it is worth asking once more before saying anything:
    // the call is unaffected either way, only this one picture is missing.
    if (m_cameraEnabled && m_mediaRunning && m_cameraReopenTries < CameraReopenTries) {
        ++m_cameraReopenTries;
        qCDebug(KITSI_MEDIA) << "Asking for the camera again, attempt" << m_cameraReopenTries;
        QTimer::singleShot(CameraReopenDelay, this, [this]() {
            if (m_cameraEnabled && m_mediaRunning) {
                applyMuteState();
            }
        });
        return;
    }

    setCameraEnabled(false);
    setErrorMessage(i18n("Kitsi could not reach the camera, so it has been switched off. "
                         "Everyone else in the call is unaffected."));
}

void ConferenceController::applyMuteState()
{
    // A shared screen goes out on the same stream the camera would, so the camera
    // being off must not silence it. Someone whose camera is switched off, or whose
    // camera another program is holding, is exactly the person most likely to share
    // a screen instead, and their picture has to reach the room.
    const bool videoMuted = m_screenSharing ? false : !m_cameraEnabled;

    QMetaObject::invokeMethod(m_media, "setAudioMuted", Qt::QueuedConnection, Q_ARG(bool, !m_microphoneEnabled));
    QMetaObject::invokeMethod(m_media, "setVideoMuted", Qt::QueuedConnection, Q_ARG(bool, videoMuted));
    m_conference->setMuted(!m_microphoneEnabled, videoMuted);
}

void ConferenceController::muteParticipant(const QString &jid, bool audio)
{
    m_conference->muteParticipant(jid, audio, true);
}

void ConferenceController::kickParticipant(const QString &jid) { m_conference->kickParticipant(jid); }

void ConferenceController::sendChatMessage(const QString &body, const QString &jid)
{
    const QString trimmed = body.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    m_conference->sendChatMessage(trimmed, jid);
    // The room echoes what everyone hears, but a private message comes back to nobody.
    if (!jid.isEmpty()) {
        m_chat.append(m_displayName, trimmed, QDateTime::currentDateTime(), true, jid, m_conference->nicknameFor(jid));
    }
}

bool ConferenceController::needsPortal() const
{
    if (m_portalDenied) {
        // Asking again after being turned down would only produce the same answer,
        // so what is left is whatever we can reach without the portal.
        return false;
    }

    // In a sandbox the portal is the only route to a camera, so it is the route.
    //
    // Outside one we go to the device directly. That is not a preference for less
    // permission: both routes end up at the same PipeWire node, so a camera opened
    // either way is still shared with whatever else is using it. It is that
    // pipewiresrc cannot currently stream from a connection the camera portal hands
    // out on this stack - every attempt ends in "stream error: target not found",
    // whether the node is named by id or by name, on a shared connection or on one
    // of its own. The device route works, so it is the one used where there is a
    // choice.
    return CameraPortal::isSandboxed() || m_devices->cameras().isEmpty();
}

GstElement *ConferenceController::createMicrophoneSource()
{
    if (GstElement *source = m_devices->createSource(m_microphoneId)) {
        return source;
    }

    // The chosen microphone is gone, or none has been chosen yet, so take the first.
    const QVariantList microphones = m_devices->microphones();
    if (microphones.isEmpty()) {
        return nullptr;
    }

    const QString first = microphones.constFirst().toMap().value(QStringLiteral("id")).toString();
    GstElement *source = m_devices->createSource(first);
    if (source) {
        m_microphoneId = first;
        Q_EMIT microphoneIdChanged();
    }
    return source;
}

GstElement *ConferenceController::createCameraSource()
{
    if (m_cameraFormatRefused) {
        // Asking again for a format the device would not give is just a slower way
        // of getting the same refusal.
        if (GstElement *asIs = m_devices->createCameraAsIs(m_cameraId)) {
            return asIs;
        }
    }

    if (needsPortal()) {
        if (m_portal->pipeWireFd() < 0) {
            return nullptr;
        }

        // A connection of its own, not a copy of one already in use. Two capture
        // elements sharing a descriptor share the socket underneath it, and their
        // PipeWire conversations then talk over each other.
        const int fd = m_portal->openRemote();
        if (fd < 0) {
            return nullptr;
        }

        GstElement *source = gst_element_factory_make("pipewiresrc", nullptr);
        if (!source) {
            ::close(fd);
            return nullptr;
        }

        g_object_set(source, "fd", fd, nullptr);

        // Without these the stream is of no known kind, and the session manager will
        // not pick a camera for it when none is named below.
        GstStructure *props = gst_structure_new("props", "media.type", G_TYPE_STRING, "Video", "media.category",
            G_TYPE_STRING, "Capture", "media.role", G_TYPE_STRING, "Camera", nullptr);
        g_object_set(source, "stream-properties", props, nullptr);
        gst_structure_free(props);

        // The portal hands over a connection rather than a device, so the camera the
        // user picked has to be named. It has to be the node name: pipewiresrc reads
        // target-object as a name or a serial, and a node id put there resolves to
        // nothing. Without one PipeWire picks the default camera, which is the right
        // answer on a machine that only has one.
        const QString node = m_devices->nodeNameFor(m_cameraId);
        if (!node.isEmpty()) {
            g_object_set(source, "target-object", node.toUtf8().constData(), nullptr);
        }

        return CameraSource::wrap(source, m_devices->preferredCapsFor(m_cameraId));
    }

    if (GstElement *source = m_devices->createCamera(m_cameraId)) {
        return source;
    }

    // The chosen camera is gone, or none has been chosen yet, so take the first.
    const QVariantList cameras = m_devices->cameras();
    if (cameras.isEmpty()) {
        return nullptr;
    }

    const QString first = cameras.constFirst().toMap().value(QStringLiteral("id")).toString();
    GstElement *source = m_devices->createCamera(first);
    if (source) {
        m_cameraId = first;
        Q_EMIT cameraIdChanged();
    }
    return source;
}

void ConferenceController::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    Q_EMIT stateChanged();
    Q_EMIT participantCountChanged();
}

void ConferenceController::setStatusMessage(const QString &message)
{
    if (m_statusMessage == message) {
        return;
    }
    m_statusMessage = message;
    Q_EMIT statusMessageChanged();
}

void ConferenceController::setErrorMessage(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    Q_EMIT errorMessageChanged();
}

void ConferenceController::loadSettings()
{
    KConfigGroup group(KSharedConfig::openConfig(), QStringLiteral("Conference"));
    m_serverUrl = group.readEntry("ServerUrl", QStringLiteral("https://meet.opensuse.org/bar2"));
    m_displayName = group.readEntry("DisplayName", QString());
    m_email = group.readEntry("Email", QString());
    m_cameraId = group.readEntry("CameraId", QString());
    m_microphoneId = group.readEntry("MicrophoneId", QString());
    m_cameraEnabled = group.readEntry("CameraEnabled", true);
    m_microphoneEnabled = group.readEntry("MicrophoneEnabled", true);
    m_frameRate = group.readEntry("FrameRate", 30);
}

void ConferenceController::saveSettings()
{
    KConfigGroup group(KSharedConfig::openConfig(), QStringLiteral("Conference"));
    group.writeEntry("ServerUrl", m_serverUrl);
    group.writeEntry("DisplayName", m_displayName);
    group.writeEntry("Email", m_email);
    group.writeEntry("CameraId", m_cameraId);
    group.writeEntry("MicrophoneId", m_microphoneId);
    group.writeEntry("CameraEnabled", m_cameraEnabled);
    group.writeEntry("MicrophoneEnabled", m_microphoneEnabled);
    group.writeEntry("FrameRate", m_frameRate);
    group.sync();
}
