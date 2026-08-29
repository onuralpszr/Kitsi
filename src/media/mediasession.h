// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>

#include <gst/gst.h>

class QTimer;

Q_DECLARE_METATYPE(GstPad *)

/**
 * The WebRTC half of a call, built around webrtcbin.
 *
 * Kitsi is always the answerer: the focus offers a session and this takes that
 * offer, produces an answer, and reports the candidates as they are found. The
 * offer arrives as SDP because JingleSdp has already translated it.
 *
 * Audio only for now. The video path attaches to the same session later.
 */
class MediaSession : public QObject
{
    Q_OBJECT

public:
    explicit MediaSession(QObject *parent = nullptr);
    ~MediaSession() override;

    /**
     * Answers @p remoteOfferSdp.
     *
     * Takes ownership of @p audioSource, which may be null to join without a
     * microphone. @p opusPayloadType must match what the offer asked for.
     */
    bool start(const QString &remoteOfferSdp, GstElement *audioSource, int opusPayloadType);

    void stop();
    bool isRunning() const;

    /** Feeds in a candidate that arrived by Jingle transport-info. */
    void addRemoteCandidate(int mLineIndex, const QString &candidate);

    /** The SSRC webrtcbin chose for our outgoing audio, or 0 before the answer. */
    quint32 audioSsrc() const;

Q_SIGNALS:
    /** The answer is ready to be turned back into a session-accept. */
    void answerReady(const QString &sdp);
    /** A local candidate to trickle out as transport-info. */
    void localCandidate(int mLineIndex, const QString &candidate);
    /** ICE finished connecting, or failed. */
    void connectedChanged(bool connected);
    void errorOccurred(const QString &message);

private:
    Q_INVOKABLE void deliverAnswer(const QString &sdp);
    Q_INVOKABLE void deliverCandidate(int mLineIndex, const QString &candidate);
    Q_INVOKABLE void deliverError(const QString &message);
    Q_INVOKABLE void attachReceiver(GstPad *pad);

    bool buildSendBranch(GstElement *audioSource, int opusPayloadType);
    /**
     * Builds the playback chain up front.
     *
     * Remote participants are mixed into one output, and the echo probe sits just
     * before the speakers so the noise suppressor on the sending side can subtract
     * what we are playing. The probe has to exist before the sending branch is
     * built, which is why this is not deferred until audio actually arrives.
     */
    bool buildPlaybackChain();
    void drainBus();

    GstElement *m_pipeline = nullptr;
    GstElement *m_webrtc = nullptr;
    GstElement *m_mixer = nullptr;
    bool m_echoProbeReady = false;
    QTimer *m_busTimer = nullptr;
    quint32 m_audioSsrc = 0;
};
