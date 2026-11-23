// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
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
 */
class MediaSession : public QObject
{
    Q_OBJECT

public:
    /**
     * Settles a sink that will be added to a call already in progress.
     *
     * A sink normally holds up the state of the whole pipeline until it has been
     * given its first picture. That is right for a file, where nothing should start
     * before everything can, and wrong for a call: a camera that is muted, or whose
     * first frame is still on its way, would hold every other stream still. Such a
     * sink is told to start on its own instead, so it draws when something arrives
     * for it and never speaks for the rest of the call.
     */
    static void settleLateSink(GstElement *sink);

    /**
     * What we intend to send, and under which payload numbers.
     *
     * Either source may be null to join without that kind of media. The payload
     * numbers have to be the ones the offer asked for, or the bridge drops the
     * packets without complaining.
     */
    struct LocalStreams
    {
        GstElement *audioSource = nullptr;
        int opusPayloadType = -1;
        GstElement *videoSource = nullptr;
        /** What we encode with. VP8 is the one codec we can produce today. */
        int vp8PayloadType = -1;
        /**
         * Every video codec the conference offered, by name and payload number.
         *
         * What we send and what we can be sent are not the same question. Other
         * participants choose their own codec, and a conference where somebody uses
         * VP9 is one where a VP8-only answer receives nothing at all: the packets
         * arrive, match no payload type, and are dropped before anything sees them.
         */
        QList<QPair<QString, int>> receivableVideoCodecs;
        /** Which media section carries video, counting from the top of the offer. */
        int videoMediaIndex = -1;
    };

    explicit MediaSession(QObject *parent = nullptr);
    ~MediaSession() override;

public Q_SLOTS:
    /**
     * Answers @p remoteOfferSdp. Takes ownership of both sources in @p streams.
     *
     * Reports by signal rather than by return value, because it is called across a
     * thread boundary: pipelines live on the media thread so that a state change
     * can never block the thread drawing the interface.
     */
    void start(const QString &remoteOfferSdp, const MediaSession::LocalStreams &streams);

    void stop();

    /**
     * Forgets the camera sending under @p ssrc, taking its decoder and its tile with it.
     *
     * A participant who leaves otherwise keeps a decoder and its threads running for
     * the rest of the call, and enough of those will bring the call down.
     */
    void removeRemoteVideo(quint32 ssrc);

    /**
     * Replaces the remote description so cameras started after we joined reach us.
     *
     * webrtcbin builds its receive side from the description, so a stream it has
     * not been told about never arrives. Applying a new one rebuilds that side:
     * the pads feeding the current tiles are replaced by new ones, so the tiles are
     * dropped first and rebuilt as the replacements appear. Anything on screen
     * blinks; anything not yet on screen turns up at all, which is the trade.
     */
    void updateRemoteDescription(const QString &remoteOfferSdp);

    /** Feeds in a candidate that arrived by Jingle transport-info. */
    void addRemoteCandidate(int mLineIndex, const QString &candidate);

    /**
     * Stops sending, and gives the camera back while it lasts.
     *
     * Audio mutes by closing a valve, which keeps the SSRC alive so unmuting needs
     * no renegotiation. Video does the same but also releases the device, because a
     * camera held open is a camera nothing else can use, and its light stays on.
     */
    void setAudioMuted(bool muted);
    void setVideoMuted(bool muted);
    /** How many pictures a second go out, whatever the source produces. Applies at once during a call. */
    void setSendFramerate(int framerate);
    /**
     * Sends @p source in place of whatever is being sent now, and takes ownership.
     *
     * The call is not renegotiated: the picture behind the stream changes and the
     * stream itself carries on, so the other side sees the new one appear where the
     * old one was rather than a camera going and another arriving. A null source
     * puts the previous one back on.
     */
    void replaceVideoSource(GstElement *source);
    /** Sends @p source in place of the microphone, without renegotiating. Takes ownership. */
    void replaceAudioSource(GstElement *source);

    /**
     * Shows our own camera in @p sink, which is taken over whatever state the
     * session is in. Passing null detaches whatever was there.
     *
     * The camera is opened once and split, so the picture on screen is the picture
     * being sent rather than a second look at the same device.
     */
    void setLocalVideoSink(GstElement *sink);

    /**
     * Shows the remote camera @p id in @p sink. Ownership passes to the session.
     *
     * Streams are held blocked from the moment they arrive until somewhere to draw
     * them turns up, so nothing is lost while the interface builds a tile for it.
     */
    void setRemoteVideoSink(int id, GstElement *sink);

Q_SIGNALS:
    /**
     * The answer is ready to be turned back into a session-accept.
     *
     * The SSRCs come with it because they are chosen here rather than left to
     * webrtcbin, and reading them back afterwards would be a race.
     */
    void answerReady(const QString &sdp, quint32 audioSsrc, quint32 videoSsrc);
    /** The call could not be built at all. */
    void startFailed(const QString &reason);
    /**
     * Our own camera stopped, and the call is carrying on without it.
     *
     * Worth its own signal rather than the general error: nothing is broken for
     * anybody else, and the only thing to do about it is to show the camera as off.
     */
    void cameraFailed(const QString &reason);
    /** The call is up, whether or not anything has arrived down it yet. */
    void started();
    /** A local candidate to trickle out as transport-info. */
    void localCandidate(int mLineIndex, const QString &candidate);
    /** ICE finished connecting, or failed. */
    void connectedChanged(bool connected);
    /**
     * A remote camera arrived and is waiting for somewhere to be drawn.
     *
     * The SSRC comes with it, because that is what says whose camera it is.
     */
    void remoteVideoAdded(int id, quint32 ssrc);
    /** A remote camera went away and its tile should go with it. */
    void remoteVideoRemoved(int id);
    void errorOccurred(const QString &message);

private:
    Q_INVOKABLE void deliverAnswer(const QString &sdp);
    Q_INVOKABLE void deliverCandidate(int mLineIndex, const QString &candidate);
    Q_INVOKABLE void deliverError(const QString &message);
    Q_INVOKABLE void attachReceiver(GstPad *pad);
    Q_INVOKABLE void attachDecodedStream(GstPad *pad, quint32 ssrc);

    bool buildAudioSendBranch(GstElement *audioSource, int opusPayloadType);
    /**
     * Builds the outgoing camera branch, ending in a tee so the same frames can be
     * shown locally without opening the camera a second time.
     */
    bool buildVideoSendBranch(
        GstElement *videoSource, int vp8PayloadType, const QList<QPair<QString, int>> &receivable);
    /** Tells webrtcbin which video codecs we will accept, not merely which we send. */
    void offerEveryVideoCodec();
    /**
     * Builds the playback chain up front.
     *
     * Remote participants are mixed into one output, and the echo probe sits just
     * before the speakers so the noise suppressor on the sending side can subtract
     * what we are playing. The probe has to exist before the sending branch is
     * built, which is why this is not deferred until audio actually arrives.
     */
    bool buildPlaybackChain();
    /** Links a sink that was handed over before the pipeline had anything to feed it. */
    void connectPendingSinks();
    void attachLocalVideoSink();
    void applySendFramerate();
    void attachRemoteVideoSink(int id);
    /** Forgets every remote camera, releasing whatever each was holding. */
    void dropRemoteVideos();
    /** Consumes and throws away a stream nothing here can make sense of. */
    void discardStream(GstPad *pad);
    void drainBus();
    /** Logs which path the call settled on and how much has crossed it. */
    void reportConnection();
    /** Whether @p object is part of the branch that sends our camera. */
    bool belongsToOurCamera(GstObject *object) const;
    /** Puts our camera down and gets the call moving again without it. */
    void dropOurCamera(const QString &reason);

    GstElement *m_pipeline = nullptr;
    GstElement *m_webrtc = nullptr;
    GstElement *m_mixer = nullptr;
    GstElement *m_audioValve = nullptr;
    GstElement *m_audioSource = nullptr;
    GstElement *m_audioEntry = nullptr;
    GstElement *m_videoValve = nullptr;
    GstElement *m_videoEncoder = nullptr;
    GstElement *m_videoTee = nullptr;
    GstElement *m_videoPace = nullptr;
    /** The camera, kept so it can be released while the camera is switched off. */
    GstElement *m_videoSource = nullptr;
    GstElement *m_localVideoSink = nullptr;
    /**
     * One remote camera.
     *
     * Until the interface has a tile for it, the stream runs into a sink that throws
     * the frames away. It cannot simply be left unread: every remote stream shares
     * one transport, and one that stops being consumed stalls all of them.
     */
    struct RemoteVideo
    {
        GstPad *pad = nullptr;
        quint32 ssrc = 0;
        /** The decoder that produced this stream, kept so it can be taken away. */
        GstElement *decoder = nullptr;
        GstElement *parking = nullptr;
        /**
         * Splits the decoded stream so the screen is never the only thing reading it.
         *
         * It is set to carry on when a branch cannot take data, which is what keeps a
         * sink that fails to start from stopping the call for everybody.
         */
        GstElement *tee = nullptr;
        /** The tee pad the screen is drawn from, handed back when it goes. */
        GstPad *displayPad = nullptr;
        /** Everything that draws this stream, in one bin so it leaves in one piece. */
        GstElement *display = nullptr;
        GstElement *sink = nullptr;
        bool attached = false;
    };

    QHash<int, RemoteVideo> m_remoteVideos;
    int m_nextRemoteVideoId = 1;
    bool m_localVideoAttached = false;
    /** Whether our camera has already been put down after failing. */
    bool m_cameraStopped = false;
    /** What the outgoing picture is read into, so its source can be exchanged. */
    GstElement *m_videoEntry = nullptr;
    bool m_echoProbeReady = false;
    bool m_audioMuted = false;
    bool m_videoMuted = false;
    int m_sendFramerate = 30;
    /** What we will accept for video, applied once the transceivers know their kind. */
    QList<QPair<QString, int>> m_receivableVideoCodecs;
    int m_videoMediaIndex = -1;
    quint32 m_audioSsrc = 0;
    quint32 m_videoSsrc = 0;
    QTimer *m_busTimer = nullptr;
    QTimer *m_statsTimer = nullptr;
};
