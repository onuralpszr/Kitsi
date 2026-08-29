// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "conferencecontroller.h"

#include <KConfigGroup>
#include <KSharedConfig>

#include <QQuickItem>

#include "jitsi/jitsiconference.h"
#include "media/videopipeline.h"
#include "mediadevices.h"
#include "portal/cameraportal.h"

ConferenceController::ConferenceController(QObject *parent)
    : QObject(parent)
    , m_conference(new JitsiConference(this))
    , m_preview(new VideoPipeline(this))
    , m_devices(new MediaDevices(this))
    , m_portal(new CameraPortal(this))
    , m_previewRetryTimer(new QTimer(this))
{
    loadSettings();

    m_previewRetryTimer->setInterval(300);
    connect(m_previewRetryTimer, &QTimer::timeout, this, &ConferenceController::attemptPreview);

    connect(m_portal, &CameraPortal::accessGranted, this, [this]() {
        m_waitingForPortal = false;
        attemptPreview();
    });

    connect(m_portal, &CameraPortal::accessDenied, this, [this](const QString &reason) {
        m_waitingForPortal = false;
        m_previewRetryTimer->stop();
        setErrorMessage(reason);
    });

    connect(m_preview, &VideoPipeline::errorOccurred, this, &ConferenceController::setErrorMessage);

    connect(m_conference, &JitsiConference::statusChanged, this, &ConferenceController::setStatusMessage);

    connect(m_conference, &JitsiConference::errorOccurred, this, [this](const QString &message) {
        setErrorMessage(message);
        setState(Failed);
    });

    connect(m_conference, &JitsiConference::joined, this, [this](const QString &) {
        setState(Joined);
        setStatusMessage(QString());
    });

    connect(m_conference, &JitsiConference::participantJoined, &m_participants, &ParticipantModel::add);

    connect(m_conference, &JitsiConference::participantLeft, &m_participants, &ParticipantModel::remove);

    connect(m_conference, &JitsiConference::chatMessageReceived, this,
        [this](const QString &occupantJid, const QString &body, const QDateTime &timestamp, bool) {
            const QString own = m_conference->endpointId();
            const bool isOwn = occupantJid.section(QLatin1Char('/'), 1) == own;
            m_chat.append(m_conference->nicknameFor(occupantJid), body, timestamp, isOwn);
        });
}

ConferenceController::~ConferenceController() { m_preview->stop(); }

QString ConferenceController::serverUrl() const { return m_serverUrl; }

void ConferenceController::setServerUrl(const QString &url)
{
    if (m_serverUrl == url) {
        return;
    }
    m_serverUrl = url;
    Q_EMIT serverUrlChanged();
}

QString ConferenceController::displayName() const { return m_displayName; }

void ConferenceController::setDisplayName(const QString &name)
{
    if (m_displayName == name) {
        return;
    }
    m_displayName = name;
    Q_EMIT displayNameChanged();
}

QString ConferenceController::cameraId() const { return m_cameraId; }

void ConferenceController::setCameraId(const QString &id)
{
    if (m_cameraId == id) {
        return;
    }
    m_cameraId = id;
    Q_EMIT cameraIdChanged();

    // Switching camera while the preview is up should show the new one at once.
    if (m_preview->isRunning() && m_previewItem) {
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
}

bool ConferenceController::cameraEnabled() const { return m_cameraEnabled; }

void ConferenceController::setCameraEnabled(bool enabled)
{
    if (m_cameraEnabled == enabled) {
        return;
    }
    m_cameraEnabled = enabled;
    Q_EMIT cameraEnabledChanged();

    if (!enabled) {
        m_preview->stop();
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
}

ConferenceController::State ConferenceController::state() const { return m_state; }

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

    if (!m_cameraEnabled) {
        m_previewRetryTimer->stop();
        m_preview->stop();
        return;
    }

    if (m_waitingForPortal) {
        // The portal is showing a permission prompt, so nothing to do until it answers.
        m_previewRetryTimer->stop();
        return;
    }

    if (needsPortal() && m_portal->pipeWireFd() < 0) {
        m_previewRetryTimer->stop();
        m_waitingForPortal = true;
        setStatusMessage(tr("Waiting for camera permission."));
        m_portal->requestAccess();
        return;
    }

    GstElement *source = createCameraSource();
    if (!source) {
        m_previewRetryTimer->stop();
        setErrorMessage(tr("No camera was found."));
        return;
    }

    if (m_preview->startCapture(m_previewItem, source)) {
        m_previewRetryTimer->stop();
        setErrorMessage(QString());
        return;
    }

    // The usual reason to land here is that the item has no scene graph yet, so
    // give it a few moments before treating this as a real failure.
    if (++m_previewAttempts < 10) {
        setErrorMessage(QString());
        m_previewRetryTimer->start();
        return;
    }

    m_previewRetryTimer->stop();
    setErrorMessage(tr("The camera preview could not be started."));
}

void ConferenceController::stopPreview()
{
    m_previewRetryTimer->stop();
    m_previewItem = nullptr;
    m_preview->stop();
}

void ConferenceController::join()
{
    const ConferenceAddress address = ConferenceAddress::fromUrl(QUrl(m_serverUrl));
    if (!address.isValid()) {
        setErrorMessage(tr("That is not a conference address."));
        setState(Failed);
        return;
    }

    if (m_displayName.trimmed().isEmpty()) {
        setErrorMessage(tr("Please choose a name to join with."));
        setState(Failed);
        return;
    }

    saveSettings();

    m_participants.clear();
    m_chat.clear();
    setErrorMessage(QString());
    setState(Connecting);

    m_conference->join(address, m_displayName.trimmed());
}

void ConferenceController::leave()
{
    m_conference->leave();
    m_participants.clear();
    setState(Idle);
    setStatusMessage(QString());
}

void ConferenceController::sendChatMessage(const QString &body)
{
    const QString trimmed = body.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    m_conference->sendChatMessage(trimmed);
}

bool ConferenceController::needsPortal() const
{
    // In a sandbox the portal is the only route to a camera. Outside one we prefer
    // direct access, and fall back to the portal when nothing is visible that way.
    return CameraPortal::isSandboxed() || m_devices->cameras().isEmpty();
}

GstElement *ConferenceController::createCameraSource()
{
    if (needsPortal()) {
        const int fd = m_portal->pipeWireFd();
        if (fd < 0) {
            return nullptr;
        }

        GstElement *source = gst_element_factory_make("pipewiresrc", nullptr);
        if (!source) {
            return nullptr;
        }
        g_object_set(source, "fd", fd, nullptr);
        return source;
    }

    if (GstElement *source = m_devices->createSource(m_cameraId)) {
        return source;
    }

    // The chosen camera is gone, or none has been chosen yet, so take the first.
    const QVariantList cameras = m_devices->cameras();
    if (cameras.isEmpty()) {
        return nullptr;
    }

    const QString first = cameras.constFirst().toMap().value(QStringLiteral("id")).toString();
    GstElement *source = m_devices->createSource(first);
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
    m_cameraId = group.readEntry("CameraId", QString());
    m_microphoneId = group.readEntry("MicrophoneId", QString());
    m_cameraEnabled = group.readEntry("CameraEnabled", true);
    m_microphoneEnabled = group.readEntry("MicrophoneEnabled", true);
}

void ConferenceController::saveSettings()
{
    KConfigGroup group(KSharedConfig::openConfig(), QStringLiteral("Conference"));
    group.writeEntry("ServerUrl", m_serverUrl);
    group.writeEntry("DisplayName", m_displayName);
    group.writeEntry("CameraId", m_cameraId);
    group.writeEntry("MicrophoneId", m_microphoneId);
    group.writeEntry("CameraEnabled", m_cameraEnabled);
    group.writeEntry("MicrophoneEnabled", m_microphoneEnabled);
    group.sync();
}
