// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mediasession.h"

#include <KLocalizedString>

#include <QRandomGenerator>
#include <QTimer>

#include <gst/sdp/sdp.h>
#include <gst/video/video.h>

#include <gst/webrtc/webrtc.h>

#include "kitsi_media_debug.h"

namespace {

/**
 * What a camera is allowed to cost the network.
 *
 * Jitsi's bridge forwards whatever we send, so restraint has to come from this end.
 */
constexpr int VideoBitrate = 700000;

/**
 * The picture we encode, which is not the picture we capture.
 *
 * There is no hardware VP8 encoder to be had, and encoding 720p thirty times a
 * second in software costs most of a core and still cannot keep up. The far side
 * gets 360p, which is what the web client sends most of the time anyway, and the
 * camera stays at its own resolution for the picture of yourself.
 */
constexpr int EncodedWidth = 640;
constexpr int EncodedHeight = 360;
/** How far apart keyframes may be, in seconds, so somebody joining is not left waiting for a picture. */
constexpr int KeyframeSeconds = 3;

/**
 * How hard the encoder is allowed to think, from 0 to 16.
 *
 * Higher is faster and coarser. In a call a frame that arrives late is worse than a
 * frame that arrives soft, so this sits well towards the fast end.
 */
constexpr int EncoderSpeed = 8;

/**
 * Picks an SSRC for a stream we are about to send.
 *
 * Left alone webrtcbin invents one and keeps it to itself, but Jitsi has to be told
 * in the session-accept which SSRCs belong to us, so we choose them instead.
 */
quint32 newSsrc() { return QRandomGenerator::global()->bounded(1u << 16, ~0u); }

/** Frees an element that was made but never added to a bin. */
void discard(GstElement *element)
{
    if (element) {
        gst_object_unref(element);
    }
}

/**
 * Lets go of a video sink, wherever it currently lives.
 *
 * Adding an element to a bin hands the bin the reference, so a sink that made it
 * into the pipeline has to be removed rather than unreferenced, and one that never
 * got that far is the other way round.
 */
void releaseSink(GstElement *sink, GstElement *pipeline)
{
    if (!sink) {
        return;
    }

    gst_element_set_state(sink, GST_STATE_NULL);
    if (pipeline && GST_OBJECT_PARENT(sink) == GST_OBJECT(pipeline)) {
        gst_bin_remove(GST_BIN(pipeline), sink);
    } else {
        gst_object_unref(sink);
    }
}

/** Whether a pad currently carries video, judged by its caps. */
bool padCarriesVideo(GstPad *pad)
{
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) {
        return false;
    }
    const GstStructure *structure = gst_caps_get_structure(caps, 0);
    const bool video = structure && g_str_has_prefix(gst_structure_get_name(structure), "video/");
    gst_caps_unref(caps);
    return video;
}
}

MediaSession::MediaSession(QObject *parent)
    : QObject(parent)
    , m_busTimer(new QTimer(this))
    , m_statsTimer(new QTimer(this))
{
    // Pads arrive on GStreamer threads and are handed over by queued connection.
    qRegisterMetaType<GstPad *>();

    m_busTimer->setInterval(200);
    connect(m_busTimer, &QTimer::timeout, this, &MediaSession::drainBus);

    m_statsTimer->setInterval(2000);
    connect(m_statsTimer, &QTimer::timeout, this, &MediaSession::reportConnection);
}

MediaSession::~MediaSession() { stop(); }

bool MediaSession::buildPlaybackChain()
{
    // force-live can only be set at construction, and without it the mixer waits
    // for an input that does not exist yet and the pipeline never starts.
    m_mixer = gst_element_factory_make_full("audiomixer", "force-live", TRUE, nullptr);
    GstElement *convert = gst_element_factory_make("audioconvert", nullptr);
    GstElement *resample = gst_element_factory_make("audioresample", nullptr);
    GstElement *probe = gst_element_factory_make("webrtcechoprobe", "webrtcechoprobe0");

    const QByteArray sinkName = qgetenv("KITSI_AUDIO_SINK");
    GstElement *sink = gst_element_factory_make(sinkName.isEmpty() ? "autoaudiosink" : sinkName.constData(), nullptr);

    if (!m_mixer || !convert || !resample || !sink) {
        qCWarning(KITSI_MEDIA) << "Could not build the audio playback chain";
        return false;
    }

    // An aggregator with no inputs has nothing to pace itself against, and spins as
    // fast as the machine will let it: before anyone else has joined, that is a
    // whole core burnt on mixing nothing. A silent live input gives it a clock to
    // follow, and costs nothing once real participants arrive.
    GstElement *silence = gst_element_factory_make("audiotestsrc", nullptr);
    if (silence) {
        g_object_set(silence, "wave", 4 /* silence */, "is-live", TRUE, nullptr);
        gst_bin_add(GST_BIN(m_pipeline), silence);
    }

    gst_bin_add_many(GST_BIN(m_pipeline), m_mixer, convert, resample, sink, nullptr);

    if (silence && !gst_element_link(silence, m_mixer)) {
        qCWarning(KITSI_MEDIA) << "Could not give the mixer something to keep time with";
    }

    bool linked = false;
    if (probe) {
        gst_bin_add(GST_BIN(m_pipeline), probe);
        linked = gst_element_link_many(m_mixer, convert, resample, probe, sink, nullptr);
        m_echoProbeReady = linked;
    }

    if (!linked) {
        // No probe, so no echo cancellation. Better than no audio at all.
        if (probe) {
            gst_bin_remove(GST_BIN(m_pipeline), probe);
        }
        m_echoProbeReady = false;
        linked = gst_element_link_many(m_mixer, convert, resample, sink, nullptr);
    }

    if (!linked) {
        qCWarning(KITSI_MEDIA) << "Could not link the audio playback chain";
        return false;
    }

    return true;
}

bool MediaSession::buildAudioSendBranch(GstElement *audioSource, int opusPayloadType)
{
    // The source goes into the pipeline first, so that a failure further down is
    // cleaned up by tearing the pipeline down rather than needing its own undo.
    gst_bin_add(GST_BIN(m_pipeline), audioSource);

    GstElement *queue = gst_element_factory_make("queue", nullptr);
    GstElement *convert = gst_element_factory_make("audioconvert", nullptr);
    GstElement *resample = gst_element_factory_make("audioresample", nullptr);
    // The noise suppressor only works paired with the echo probe in the playback
    // chain, and refuses to start without it, so skip it if that is not there.
    GstElement *dsp = m_echoProbeReady ? gst_element_factory_make("webrtcdsp", nullptr) : nullptr;
    GstElement *valve = gst_element_factory_make("valve", nullptr);
    GstElement *encoder = gst_element_factory_make("opusenc", nullptr);
    GstElement *payloader = gst_element_factory_make("rtpopuspay", nullptr);
    GstElement *caps = gst_element_factory_make("capsfilter", nullptr);

    if (!queue || !convert || !resample || !valve || !encoder || !payloader || !caps) {
        qCWarning(KITSI_MEDIA) << "An audio element needed to send is missing";
        return false;
    }

    // Opus in Jitsi is always 48 kHz stereo capable, and the payload type has to
    // match the number the focus offered or the bridge drops the packets.
    g_object_set(encoder, "inband-fec", TRUE, "audio-type", 2051, nullptr);
    g_object_set(payloader, "pt", opusPayloadType, nullptr);
    // A closed valve drops buffers rather than passing silence, which is what the
    // bridge wants to see from a muted participant.
    g_object_set(valve, "drop", m_audioMuted ? TRUE : FALSE, nullptr);

    m_audioSsrc = newSsrc();
    GstCaps *rtpCaps = gst_caps_new_simple("application/x-rtp", "media", G_TYPE_STRING, "audio", "encoding-name",
        G_TYPE_STRING, "OPUS", "clock-rate", G_TYPE_INT, 48000, "payload", G_TYPE_INT, opusPayloadType, "ssrc",
        G_TYPE_UINT, m_audioSsrc, nullptr);
    g_object_set(caps, "caps", rtpCaps, nullptr);
    gst_caps_unref(rtpCaps);

    gst_bin_add_many(GST_BIN(m_pipeline), queue, convert, resample, valve, encoder, payloader, caps, nullptr);
    if (dsp) {
        gst_bin_add(GST_BIN(m_pipeline), dsp);
    }

    const bool linked = dsp
        ? gst_element_link_many(audioSource, queue, convert, resample, dsp, valve, encoder, payloader, caps, nullptr)
        : gst_element_link_many(audioSource, queue, convert, resample, valve, encoder, payloader, caps, nullptr);

    if (!linked) {
        qCWarning(KITSI_MEDIA) << "Could not link the outgoing audio branch";
        return false;
    }

    // Linking into sink_0 makes the first transceiver, which matches the audio
    // media section the focus always puts first.
    GstPad *sourcePad = gst_element_get_static_pad(caps, "src");
    GstPad *sinkPad = gst_element_request_pad_simple(m_webrtc, "sink_0");
    const GstPadLinkReturn result = gst_pad_link(sourcePad, sinkPad);
    gst_object_unref(sourcePad);
    gst_object_unref(sinkPad);

    if (result != GST_PAD_LINK_OK) {
        qCWarning(KITSI_MEDIA) << "Could not attach outgoing audio to webrtcbin, code" << result;
        return false;
    }

    m_audioValve = valve;
    m_audioSource = audioSource;
    m_audioEntry = queue;
    return true;
}

void MediaSession::offerEveryVideoCodec()
{
    if (m_receivableVideoCodecs.isEmpty()) {
        return;
    }

    // Attaching a VP8 encoder makes webrtcbin answer with VP8 and nothing else,
    // which decides what we can receive as well as what we send. Saying plainly
    // which codecs we will accept is what lets somebody else's VP9 reach us.
    //
    // The transceiver is found by which media section it belongs to. Its kind stays
    // unknown for one built from a sink pad, so matching on that finds nothing and
    // the preference is quietly never applied.
    GArray *transceivers = nullptr;
    g_signal_emit_by_name(m_webrtc, "get-transceivers", &transceivers);
    if (!transceivers) {
        qCWarning(KITSI_MEDIA) << "webrtcbin reported no transceivers to set codecs on";
        return;
    }

    GstCaps *preferences = gst_caps_new_empty();
    for (const auto &[name, payload] : std::as_const(m_receivableVideoCodecs)) {
        gst_caps_append_structure(preferences,
            gst_structure_new("application/x-rtp", "media", G_TYPE_STRING, "video", "encoding-name", G_TYPE_STRING,
                name.toUtf8().constData(), "clock-rate", G_TYPE_INT, 90000, "payload", G_TYPE_INT, payload, nullptr));
    }

    bool applied = false;
    for (guint i = 0; i < transceivers->len; ++i) {
        GstWebRTCRTPTransceiver *transceiver = g_array_index(transceivers, GstWebRTCRTPTransceiver *, i);

        guint mline = 0;
        GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
        g_object_get(transceiver, "mlineindex", &mline, "kind", &kind, nullptr);

        const bool isVideo = kind == GST_WEBRTC_KIND_VIDEO
            || (kind == GST_WEBRTC_KIND_UNKNOWN && m_videoMediaIndex >= 0
                && mline == static_cast<guint>(m_videoMediaIndex));
        if (!isVideo) {
            continue;
        }

        g_object_set(transceiver, "codec-preferences", preferences, nullptr);
        applied = true;
        qCDebug(KITSI_MEDIA) << "Media section" << mline << "will accept" << m_receivableVideoCodecs.size()
                             << "video codecs";
    }

    if (!applied) {
        qCWarning(KITSI_MEDIA) << "Found no video transceiver among" << transceivers->len << "to set codecs on";
    }

    gst_caps_unref(preferences);
    g_array_unref(transceivers);
}

bool MediaSession::buildVideoSendBranch(
    GstElement *videoSource, int vp8PayloadType, const QList<QPair<QString, int>> &receivable)
{
    // Applied later: a transceiver does not know whether it carries audio or video
    // until the remote description has been read, so there is nothing to match on
    // yet. Kept here until then.
    m_receivableVideoCodecs = receivable;

    gst_bin_add(GST_BIN(m_pipeline), videoSource);

    GstElement *queue = gst_element_factory_make("queue", nullptr);
    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    // A camera that drops frames still has to look like a steady stream to the
    // encoder, or the receiver's playout clock drifts.
    GstElement *rate = gst_element_factory_make("videorate", nullptr);
    GstElement *paced = gst_element_factory_make("capsfilter", nullptr);
    GstElement *tee = gst_element_factory_make("tee", nullptr);
    GstElement *sendQueue = gst_element_factory_make("queue", nullptr);
    GstElement *scale = gst_element_factory_make("videoscale", nullptr);
    GstElement *scaled = gst_element_factory_make("capsfilter", nullptr);
    GstElement *valve = gst_element_factory_make("valve", nullptr);
    GstElement *encoder = gst_element_factory_make("vp8enc", nullptr);
    GstElement *payloader = gst_element_factory_make("rtpvp8pay", nullptr);
    GstElement *caps = gst_element_factory_make("capsfilter", nullptr);

    if (!queue || !convert || !rate || !paced || !tee || !sendQueue || !scale || !scaled || !valve || !encoder
        || !payloader || !caps) {
        qCWarning(KITSI_MEDIA) << "A video element needed to send is missing";
        discard(queue);
        discard(convert);
        discard(rate);
        discard(paced);
        discard(tee);
        discard(sendQueue);
        discard(scale);
        discard(scaled);
        discard(valve);
        discard(encoder);
        discard(payloader);
        discard(caps);
        return false;
    }

    // The encoder is the slowest thing in the pipeline, and a tee runs at the speed
    // of its slowest branch. Letting this queue drop frames is what stops a busy
    // encoder from freezing the picture of yourself on screen.
    g_object_set(sendQueue, "leaky", 2, "max-size-buffers", 2, "max-size-bytes", 0, "max-size-time",
        G_GUINT64_CONSTANT(0), nullptr);

    // The same for the queue the pictures first arrive in, which otherwise holds a
    // whole second of them. On a call a second old frame is worth nothing to anyone:
    // the person watching would rather see the present and miss a frame than watch a
    // second behind. Large pictures, a shared screen especially, fill that second
    // quickly and every one of them has to be waited through.
    g_object_set(
        queue, "leaky", 2, "max-size-buffers", 3, "max-size-bytes", 0, "max-size-time", G_GUINT64_CONSTANT(0), nullptr);

    // The rate to send at, said out loud.
    //
    // A camera says how often it produces a picture; a desktop does not, because it
    // produces one only when something changes. Left to work it out for itself, the
    // pacing element holds each picture back until the one after it arrives, to see
    // how long the first should be shown for. On a camera that wait is the next
    // frame and nobody notices. On a screen it is however long until the next thing
    // moves, so what is being shared always arrives one movement late.
    m_videoPace = paced;
    m_videoEncoder = encoder;
    applySendFramerate();

    GstCaps *scaledCaps = gst_caps_new_simple(
        "video/x-raw", "width", G_TYPE_INT, EncodedWidth, "height", G_TYPE_INT, EncodedHeight, nullptr);
    g_object_set(scaled, "caps", scaledCaps, nullptr);
    gst_caps_unref(scaledCaps);

    // deadline 1 is the realtime mode: encode within one frame interval and accept
    // whatever quality that buys. Anything slower shows up as latency in the call.
    g_object_set(encoder, "deadline", G_GINT64_CONSTANT(1), "target-bitrate", VideoBitrate, "end-usage", 1, "cpu-used",
        EncoderSpeed, "threads", 4, "lag-in-frames", 0, "error-resilient", 1, nullptr);

    // Jitsi reads the picture id to tell frames apart when it forwards a stream, so
    // the long form is what the bridge expects to find.
    g_object_set(payloader, "pt", vp8PayloadType, "picture-id-mode", 2, nullptr);
    g_object_set(valve, "drop", m_videoMuted ? TRUE : FALSE, nullptr);

    m_videoSsrc = newSsrc();

    // VP8 first, because VP8 is what the encoder produces and the first entry is
    // what gets negotiated for sending. The rest are here because this pad decides
    // the whole media section, in both directions: a pad that permits only VP8
    // yields an answer offering only VP8, and then a participant sending VP9 is
    // dropped before anything can look at it. Permitting them costs nothing, since
    // nothing here will ever produce one.
    GstCaps *rtpCaps = gst_caps_new_simple("application/x-rtp", "media", G_TYPE_STRING, "video", "encoding-name",
        G_TYPE_STRING, "VP8", "clock-rate", G_TYPE_INT, 90000, "payload", G_TYPE_INT, vp8PayloadType, "ssrc",
        G_TYPE_UINT, m_videoSsrc, nullptr);

    for (const auto &[name, payload] : receivable) {
        if (name == QLatin1String("VP8")) {
            continue;
        }
        gst_caps_append_structure(rtpCaps,
            gst_structure_new("application/x-rtp", "media", G_TYPE_STRING, "video", "encoding-name", G_TYPE_STRING,
                name.toUtf8().constData(), "clock-rate", G_TYPE_INT, 90000, "payload", G_TYPE_INT, payload, nullptr));
    }
    g_object_set(caps, "caps", rtpCaps, nullptr);
    gst_caps_unref(rtpCaps);

    gst_bin_add_many(GST_BIN(m_pipeline), videoSource, queue, convert, rate, paced, tee, sendQueue, valve, encoder,
        payloader, caps, nullptr);

    if (!gst_element_link_many(videoSource, queue, convert, rate, paced, tee, nullptr)
        || !gst_element_link_many(tee, sendQueue, valve, encoder, payloader, caps, nullptr)) {
        qCWarning(KITSI_MEDIA) << "Could not link the outgoing video branch";
        return false;
    }

    // sink_1 is the second transceiver, matching the video section the focus puts
    // after the audio one.
    GstPad *sourcePad = gst_element_get_static_pad(caps, "src");
    GstPad *sinkPad = gst_element_request_pad_simple(m_webrtc, "sink_1");
    const GstPadLinkReturn result = gst_pad_link(sourcePad, sinkPad);
    gst_object_unref(sourcePad);
    if (sinkPad) {
        gst_object_unref(sinkPad);
    }

    if (result != GST_PAD_LINK_OK) {
        qCWarning(KITSI_MEDIA) << "Could not attach outgoing video to webrtcbin, code" << result;
        return false;
    }

    m_videoValve = valve;
    m_videoTee = tee;
    m_videoEntry = queue;
    m_videoSource = videoSource;
    return true;
}

void MediaSession::start(const QString &remoteOfferSdp, const MediaSession::LocalStreams &streams)
{
    stop();

    // Anything that fails before the sources are owned by a bin has to hand them
    // back, since start() takes ownership whatever happens.
    m_videoMediaIndex = streams.videoMediaIndex;

    const auto abandon = [&]() {
        discard(streams.audioSource);
        discard(streams.videoSource);
    };

    m_pipeline = gst_pipeline_new("call");
    m_webrtc = gst_element_factory_make("webrtcbin", "webrtc");

    if (!m_pipeline || !m_webrtc) {
        qCWarning(KITSI_MEDIA) << "Cannot start the call:" << "webrtcbin is missing";
        Q_EMIT startFailed(i18n("Kitsi is missing the GStreamer WebRTC plugin."));
        stop();
        abandon();
        return;
    }

    // Jitsi bundles everything onto one transport and always muxes RTCP.
    g_object_set(m_webrtc, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, nullptr);

    gst_bin_add(GST_BIN(m_pipeline), m_webrtc);

    if (!buildPlaybackChain()) {
        qCWarning(KITSI_MEDIA) << "Cannot start the call:" << "the playback chain could not be built";
        Q_EMIT startFailed(i18n("The speakers could not be connected to the call."));
        stop();
        abandon();
        return;
    }

    if (streams.audioSource && !buildAudioSendBranch(streams.audioSource, streams.opusPayloadType)) {
        qCWarning(KITSI_MEDIA) << "Cannot start the call:" << "the microphone branch could not be built";
        Q_EMIT startFailed(i18n("The microphone could not be connected to the call."));
        // The camera never reached a bin, so it is still ours to let go of.
        discard(streams.videoSource);
        stop();
        return;
    }

    // Asked for on its own, before it is part of anything. A camera another program
    // is already using refuses here, where refusing is free: nothing is linked to it
    // and the call has not been built yet, so it is simply left out and everything
    // that follows is put together without it. Finding out later instead means a
    // pipeline that failed half way through starting, and recovering from that is
    // what has repeatedly cost this person every other camera in the room.
    GstElement *camera = streams.videoSource;
    qCDebug(KITSI_MEDIA) << "Asking the camera whether it can open";
    if (camera && gst_element_set_state(camera, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
        qCWarning(KITSI_MEDIA) << "The camera will not open, so the call is starting with it switched off";
        gst_element_set_state(camera, GST_STATE_NULL);

        // Kept rather than thrown away, and held still. Everything around it is
        // built as usual, so the call carries a camera of ours from the start even
        // though no pictures go down it yet. That is what lets the camera be
        // switched on later, the moment whatever else is using it lets go, without
        // renegotiating the call. Locked, because otherwise starting the pipeline
        // would try to open a device that is not free and fail the whole call.
        gst_element_set_locked_state(camera, TRUE);
        m_cameraStopped = true;
        m_videoMuted = true;

        QMetaObject::invokeMethod(
            this, [this]() { Q_EMIT cameraFailed(i18n("The camera is being used by another program.")); },
            Qt::QueuedConnection);
    } else if (camera) {
        // Put down again now that the question has been answered. Left running, it
        // would be producing pictures while the elements around it are still being
        // set up, and stopping a half built branch then means waiting on a thread
        // that is waiting on the branch: the pipeline is started here instead, once
        // everything is in place.
        gst_element_set_state(camera, GST_STATE_NULL);
    }

    qCDebug(KITSI_MEDIA) << "Building the branch that sends our picture";
    if (camera && !buildVideoSendBranch(camera, streams.vp8PayloadType, streams.receivableVideoCodecs)) {
        qCWarning(KITSI_MEDIA) << "Cannot start the call:" << "the camera branch could not be built";
        Q_EMIT startFailed(i18n("The camera could not be connected to the call."));
        stop();
        return;
    }

    g_signal_connect(m_webrtc, "pad-added", G_CALLBACK(+[](GstElement *, GstPad *pad, gpointer data) {
        // Deferring this would leave the pad unlinked while packets are already
        // being pushed at it, which webrtcbin reports as an internal data stream
        // error and never recovers from. Linking here is what GStreamer expects.
        static_cast<MediaSession *>(data)->attachReceiver(pad);
    }),
        this);

    g_signal_connect(m_webrtc, "on-ice-candidate",
        G_CALLBACK(+[](GstElement *, guint mline, gchar *candidate, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            QMetaObject::invokeMethod(self, "deliverCandidate", Qt::QueuedConnection,
                Q_ARG(int, static_cast<int>(mline)), Q_ARG(QString, QString::fromUtf8(candidate)));
        }),
        this);

    g_signal_connect(m_webrtc, "notify::ice-connection-state",
        G_CALLBACK(+[](GstElement *element, GParamSpec *, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            GstWebRTCICEConnectionState state = GST_WEBRTC_ICE_CONNECTION_STATE_NEW;
            g_object_get(element, "ice-connection-state", &state, nullptr);

            const bool connected = state == GST_WEBRTC_ICE_CONNECTION_STATE_CONNECTED
                || state == GST_WEBRTC_ICE_CONNECTION_STATE_COMPLETED;
            QMetaObject::invokeMethod(
                self, [self, connected]() { Q_EMIT self->connectedChanged(connected); }, Qt::QueuedConnection);
        }),
        this);

    qCDebug(KITSI_MEDIA) << "Starting the call pipeline";
    if (gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        // The bus is holding the only account of what actually went wrong, and
        // tearing the pipeline down would throw it away unread.
        qCWarning(KITSI_MEDIA) << "The call pipeline refused to start";
        drainBus();

        // A camera another program is already using is the ordinary case here, and
        // it is no reason to refuse the call: the person can still be heard, can
        // still see everybody, and can turn their camera on once it is free.
        //
        // It has to be taken out rather than merely stopped. A state change that
        // fails leaves the pipeline half way through one, and simply asking again
        // carries the same broken account forward: the whole thing sits in paused
        // for good, which costs this person every other camera in the room as well
        // as their own. Nothing has been negotiated at this point, so putting it all
        // the way down and building up again without the camera costs nothing.
        if (m_cameraStopped && m_videoSource) {
            // Only the camera is taken out. Putting the whole pipeline down and
            // building it again looks tidier and is worse: it gathers its network
            // candidates afresh, and the call then never connects at all, which
            // costs every camera in the room rather than only ours.
            gst_bin_remove(GST_BIN(m_pipeline), m_videoSource);
            m_videoSource = nullptr;
        }

        if (!m_cameraStopped || gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
            Q_EMIT startFailed(i18n("The call could not be started."));
            stop();
            return;
        }

        qCDebug(KITSI_MEDIA) << "The call is going ahead without our camera";
    }

    connectPendingSinks();

    // Which clock the pipeline settled on decides how every live source paces
    // itself. A camera's clock driving an audio chain is a good way to make the
    // audio side run flat out, so it is worth knowing which one won.
    if (GstClock *clock = gst_element_get_clock(m_pipeline)) {
        gst_object_unref(clock);
    } else {
        qCWarning(KITSI_MEDIA) << "The call pipeline has no clock, so live sources will not pace themselves";
    }

    // Parse the offer and hand it to webrtcbin.
    GstSDPMessage *offer = nullptr;
    gst_sdp_message_new(&offer);
    const QByteArray sdpBytes = remoteOfferSdp.toUtf8();
    const bool parsed = gst_sdp_message_parse_buffer(reinterpret_cast<const guint8 *>(sdpBytes.constData()),
                            static_cast<guint>(sdpBytes.size()), offer)
        == GST_SDP_OK;

    // The parser is lenient enough to accept plain prose, so an offer is only
    // usable if it actually described some media.
    if (!parsed || gst_sdp_message_medias_len(offer) == 0) {
        gst_sdp_message_free(offer);
        qCWarning(KITSI_MEDIA) << "Cannot start the call:" << "the offer could not be parsed";
        Q_EMIT startFailed(i18n("The conference sent an offer Kitsi could not read."));
        stop();
        return;
    }

    GstWebRTCSessionDescription *description = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, offer);

    // Asking for the answer only makes sense once the offer has actually been
    // applied, so the request is chained onto that completing.
    GstPromise *applied = gst_promise_new_with_change_func(
        [](GstPromise *promise, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            gst_promise_unref(promise);

            // The transceivers know what they are now, which is what makes it
            // possible to say which video codecs we will accept. It has to happen
            // before the answer is composed, because the answer is where that is
            // written down.
            self->offerEveryVideoCodec();

            GstPromise *answerPromise = gst_promise_new_with_change_func(
                [](GstPromise *inner, gpointer innerData) {
                    auto *session = static_cast<MediaSession *>(innerData);

                    const GstStructure *reply = gst_promise_get_reply(inner);
                    GstWebRTCSessionDescription *answer = nullptr;
                    if (reply) {
                        gst_structure_get(reply, "answer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &answer, nullptr);
                    }
                    gst_promise_unref(inner);

                    if (!answer) {
                        QMetaObject::invokeMethod(session, "deliverError", Qt::QueuedConnection,
                            Q_ARG(QString, QStringLiteral("Kitsi could not produce an answer.")));
                        return;
                    }

                    GstPromise *localPromise = gst_promise_new();
                    g_signal_emit_by_name(session->m_webrtc, "set-local-description", answer, localPromise);
                    gst_promise_interrupt(localPromise);
                    gst_promise_unref(localPromise);

                    gchar *text = gst_sdp_message_as_text(answer->sdp);
                    const QString sdp = QString::fromUtf8(text);
                    g_free(text);
                    gst_webrtc_session_description_free(answer);

                    QMetaObject::invokeMethod(session, "deliverAnswer", Qt::QueuedConnection, Q_ARG(QString, sdp));
                },
                self, nullptr);

            g_signal_emit_by_name(self->m_webrtc, "create-answer", nullptr, answerPromise);
        },
        this, nullptr);

    g_signal_emit_by_name(m_webrtc, "set-remote-description", description, applied);
    gst_webrtc_session_description_free(description);

    m_busTimer->start();
    m_statsTimer->start();
    qCDebug(KITSI_MEDIA) << "The offer has been handed to webrtcbin, waiting for an answer";
    Q_EMIT started();
}

void MediaSession::updateRemoteDescription(const QString &remoteOfferSdp)
{
    if (!m_webrtc) {
        return;
    }

    GstSDPMessage *offer = nullptr;
    gst_sdp_message_new(&offer);
    const QByteArray bytes = remoteOfferSdp.toUtf8();
    if (gst_sdp_message_parse_buffer(
            reinterpret_cast<const guint8 *>(bytes.constData()), static_cast<guint>(bytes.size()), offer)
        != GST_SDP_OK) {
        gst_sdp_message_free(offer);
        qCWarning(KITSI_MEDIA) << "The updated offer could not be read";
        return;
    }

    // The cameras already playing are left exactly as they are. An updated offer
    // adds the streams that have appeared and leaves the rest alone, so their pads
    // go on carrying pictures throughout.
    //
    // Taking them down here instead is what breaks a call when somebody joins.
    // Every stream shares one transport, and a pad still receiving with nothing
    // linked below it stops that transport for everyone: the picture, the sound and
    // our own camera all go at once, and only rejoining brings them back.
    qCDebug(KITSI_MEDIA) << "Applying an updated offer, keeping" << m_remoteVideos.size() << "cameras playing";

    GstWebRTCSessionDescription *description = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, offer);
    GstPromise *applied = gst_promise_new_with_change_func(
        [](GstPromise *promise, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            gst_promise_unref(promise);

            GstPromise *answerPromise = gst_promise_new_with_change_func(
                [](GstPromise *inner, gpointer innerData) {
                    auto *session = static_cast<MediaSession *>(innerData);
                    const GstStructure *reply = gst_promise_get_reply(inner);
                    GstWebRTCSessionDescription *answer = nullptr;
                    if (reply) {
                        gst_structure_get(reply, "answer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &answer, nullptr);
                    }
                    gst_promise_unref(inner);

                    if (!answer) {
                        return;
                    }

                    GstPromise *local = gst_promise_new();
                    g_signal_emit_by_name(session->m_webrtc, "set-local-description", answer, local);
                    gst_promise_interrupt(local);
                    gst_promise_unref(local);
                    gst_webrtc_session_description_free(answer);
                },
                self, nullptr);

            g_signal_emit_by_name(self->m_webrtc, "create-answer", nullptr, answerPromise);
        },
        this, nullptr);

    g_signal_emit_by_name(m_webrtc, "set-remote-description", description, applied);
    gst_webrtc_session_description_free(description);
}

void MediaSession::addRemoteCandidate(int mLineIndex, const QString &candidate)
{
    if (!m_webrtc) {
        return;
    }
    g_signal_emit_by_name(
        m_webrtc, "add-ice-candidate", static_cast<guint>(mLineIndex), candidate.toUtf8().constData());
}

void MediaSession::setAudioMuted(bool muted)
{
    m_audioMuted = muted;
    if (m_audioValve) {
        g_object_set(m_audioValve, "drop", muted ? TRUE : FALSE, nullptr);
    }
}

void MediaSession::setSendFramerate(int framerate)
{
    if (framerate <= 0 || framerate == m_sendFramerate) {
        return;
    }
    m_sendFramerate = framerate;
    applySendFramerate();
}

void MediaSession::applySendFramerate()
{
    if (!m_videoPace || !m_videoEncoder) {
        return;
    }
    GstCaps *caps = gst_caps_new_simple("video/x-raw", "framerate", GST_TYPE_FRACTION, m_sendFramerate, 1, nullptr);
    g_object_set(m_videoPace, "caps", caps, nullptr);
    gst_caps_unref(caps);
    g_object_set(m_videoEncoder, "keyframe-max-dist", m_sendFramerate * KeyframeSeconds, nullptr);
}

void MediaSession::setVideoMuted(bool muted)
{
    m_videoMuted = muted;
    if (!m_videoValve) {
        return;
    }

    g_object_set(m_videoValve, "drop", muted ? TRUE : FALSE, nullptr);

    // Turning the camera off should turn the camera off: the light goes out and
    // whatever else wants the device can have it. Keeping it open and merely
    // discarding the frames would be a lie told to the person who switched it off.
    if (m_videoSource) {
        if (muted) {
            // Locked, or the camera comes back on by itself: taking the pipeline to
            // playing carries every element that is not locked along with it, and a
            // camera switched off has to stay off until it is asked for again.
            gst_element_set_locked_state(m_videoSource, TRUE);
            gst_element_set_state(m_videoSource, GST_STATE_NULL);
        } else {
            m_cameraStopped = false;
            gst_element_set_locked_state(m_videoSource, FALSE);
            gst_element_sync_state_with_parent(m_videoSource);
        }
    }

    if (!muted && m_videoEncoder) {
        // Whatever the far side has of us is stale, so ask for a fresh keyframe
        // rather than making it wait for the next scheduled one. The request is an
        // upstream event, so it goes to the encoder's source pad: sending it from
        // the valve would carry it away towards the camera instead.
        GstPad *pad = gst_element_get_static_pad(m_videoEncoder, "src");
        if (pad) {
            gst_pad_send_event(pad, gst_video_event_new_upstream_force_key_unit(GST_CLOCK_TIME_NONE, TRUE, 0));
            gst_object_unref(pad);
        }
    }
}

void MediaSession::replaceVideoSource(GstElement *source)
{
    if (!m_pipeline || !m_videoEntry) {
        discard(source);
        return;
    }

    // The old one is stopped before it is unlinked. A source taken out from under
    // a running branch leaves that branch with nothing answering it, and on a call
    // where everything shares one transport that is how a screen being shared stops
    // everybody's picture.
    if (m_videoSource) {
        gst_element_set_locked_state(m_videoSource, TRUE);
        gst_element_set_state(m_videoSource, GST_STATE_NULL);
        gst_element_unlink(m_videoSource, m_videoEntry);
        gst_bin_remove(GST_BIN(m_pipeline), m_videoSource);
        m_videoSource = nullptr;
    }

    if (!source) {
        return;
    }

    gst_bin_add(GST_BIN(m_pipeline), source);
    if (!gst_element_link(source, m_videoEntry)) {
        qCWarning(KITSI_MEDIA) << "The new picture could not be joined to the call";
        gst_element_set_state(source, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(m_pipeline), source);
        return;
    }

    m_videoSource = source;
    m_cameraStopped = false;

    if (!gst_element_sync_state_with_parent(source)) {
        qCWarning(KITSI_MEDIA) << "The new picture would not start";
        dropOurCamera(i18n("The picture could not be started."));
        return;
    }

    // Whatever the far side has is of the old picture, so ask for a fresh keyframe
    // rather than leaving them on a stale one until the next scheduled one.
    if (m_videoEncoder) {
        if (GstPad *pad = gst_element_get_static_pad(m_videoEncoder, "src")) {
            gst_pad_send_event(pad, gst_video_event_new_upstream_force_key_unit(GST_CLOCK_TIME_NONE, TRUE, 0));
            gst_object_unref(pad);
        }
    }

    // What the new picture actually settled on, because a source that negotiates
    // nothing looks exactly like one that is simply quiet.
    if (GstPad *pad = gst_element_get_static_pad(source, "src")) {
        if (GstCaps *negotiated = gst_pad_get_current_caps(pad)) {
            gchar *text = gst_caps_to_string(negotiated);
            qCDebug(KITSI_MEDIA) << "The outgoing picture has been changed over to" << text;
            g_free(text);
            gst_caps_unref(negotiated);
        } else {
            qCDebug(KITSI_MEDIA) << "The outgoing picture has been changed over, format not settled yet";
        }
        gst_object_unref(pad);
    }
}

void MediaSession::replaceAudioSource(GstElement *source)
{
    if (!m_pipeline || !m_audioEntry || !source) {
        discard(source);
        return;
    }

    // A PipeWire microphone usually provides the clock the whole call runs on, and
    // with it gone every live source in the pipeline stalls until a new one is chosen.
    bool clockLeaves = false;

    if (m_audioSource) {
        GstClock *pipelineClock = gst_element_get_clock(m_pipeline);
        GstClock *sourceClock = gst_element_provide_clock(m_audioSource);
        clockLeaves = pipelineClock && pipelineClock == sourceClock;
        if (pipelineClock) {
            gst_object_unref(pipelineClock);
        }
        if (sourceClock) {
            gst_object_unref(sourceClock);
        }

        gst_element_set_locked_state(m_audioSource, TRUE);
        gst_element_set_state(m_audioSource, GST_STATE_NULL);
        gst_element_unlink(m_audioSource, m_audioEntry);
        gst_bin_remove(GST_BIN(m_pipeline), m_audioSource);
        m_audioSource = nullptr;
    }

    gst_bin_add(GST_BIN(m_pipeline), source);
    if (!gst_element_link(source, m_audioEntry)) {
        qCWarning(KITSI_MEDIA) << "The new microphone could not be joined to the call";
        gst_element_set_state(source, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(m_pipeline), source);
    } else {
        m_audioSource = source;
        if (!gst_element_sync_state_with_parent(source)) {
            qCWarning(KITSI_MEDIA) << "The new microphone would not start";
        }
    }

    if (clockLeaves) {
        gst_pipeline_auto_clock(GST_PIPELINE(m_pipeline));
        gst_element_set_state(m_pipeline, GST_STATE_PAUSED);
        gst_element_set_state(m_pipeline, GST_STATE_PLAYING);
    }
}

void MediaSession::setLocalVideoSink(GstElement *sink)
{
    if (m_localVideoAttached || m_localVideoSink == sink) {
        // The tee will happily grow another branch, but the camera is already on
        // screen and there is nowhere else it needs to be.
        discard(sink);
        return;
    }

    releaseSink(m_localVideoSink, m_pipeline);
    m_localVideoSink = sink;
    attachLocalVideoSink();
}

void MediaSession::setRemoteVideoSink(int id, GstElement *sink)
{
    auto it = m_remoteVideos.find(id);
    if (it == m_remoteVideos.end() || it->attached) {
        // Either that camera has gone, or it is already on screen. Moving a running
        // stream to a different item would mean rebuilding the branch under it, and
        // nothing in the interface asks for that.
        discard(sink);
        return;
    }

    releaseSink(it->sink, m_pipeline);
    it->sink = sink;
    attachRemoteVideoSink(id);
}

void MediaSession::connectPendingSinks() { attachLocalVideoSink(); }

namespace {

/**
 * Builds the chain that gets raw video onto the screen and links @p sink onto it.
 *
 * The qml sink has to reach READY before the GL elements ahead of it, so that it
 * can share the display connection Qt is already using rather than making a second
 * one that draws nothing.
 */
GstElement *buildDisplayChain(GstElement *sink)
{
    GstElement *bin = gst_bin_new(nullptr);
    GstElement *queue = gst_element_factory_make("queue", nullptr);
    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    GstElement *upload = gst_element_factory_make("glupload", nullptr);
    GstElement *glconvert = gst_element_factory_make("glcolorconvert", nullptr);

    if (!bin || !queue || !convert || !upload || !glconvert) {
        qCWarning(KITSI_MEDIA) << "A GStreamer element needed to show video is missing";
        discard(bin);
        discard(queue);
        discard(convert);
        discard(upload);
        discard(glconvert);
        return nullptr;
    }

    // Deep enough to ride out a scheduling hiccup without discarding pictures,
    // and still leaky so a sink that stops for good cannot stall anything upstream.
    g_object_set(queue, "leaky", 2, "max-size-buffers", 30, nullptr);

    // Kept to itself for the same reason a decoder is: a tile appearing must not
    // take the call out of playing while it settles.
    g_object_set(bin, "async-handling", TRUE, nullptr);

    gst_bin_add_many(GST_BIN(bin), queue, convert, upload, glconvert, sink, nullptr);

    if (!gst_element_link_many(queue, convert, upload, glconvert, sink, nullptr)) {
        qCWarning(KITSI_MEDIA) << "Could not link the video display chain";
        gst_object_unref(bin);
        return nullptr;
    }

    // Everything the stream needs is inside this bin, so when the participant goes
    // the whole lot goes with them rather than being left running with no input.
    GstPad *queuePad = gst_element_get_static_pad(queue, "sink");
    gst_element_add_pad(bin, gst_ghost_pad_new("sink", queuePad));
    gst_object_unref(queuePad);

    return bin;
}

}

void MediaSession::attachLocalVideoSink()
{
    if (!m_pipeline || !m_localVideoSink || m_localVideoAttached || !m_videoTee) {
        return;
    }

    // Our own picture is shown the moment it is captured. Its timestamps are not on
    // the clock the call runs on, so a synced sink judged every frame late and kept
    // only the first one on screen.
    g_object_set(m_localVideoSink, "sync", FALSE, "qos", FALSE, nullptr);

    // The sink goes inside the display bin, so it must not already belong to the
    // pipeline: an element has one parent.
    GstElement *display = buildDisplayChain(m_localVideoSink);
    if (!display) {
        return;
    }

    gst_bin_add(GST_BIN(m_pipeline), display);
    gst_element_sync_state_with_parent(display);

    GstPad *teePad = gst_element_request_pad_simple(m_videoTee, "src_%u");
    GstPad *displayPad = gst_element_get_static_pad(display, "sink");
    const bool linked = teePad && displayPad && gst_pad_link(teePad, displayPad) == GST_PAD_LINK_OK;
    if (teePad) {
        gst_object_unref(teePad);
    }
    if (displayPad) {
        gst_object_unref(displayPad);
    }

    if (!linked) {
        qCWarning(KITSI_MEDIA) << "Could not show the local camera in the call";
        return;
    }

    m_localVideoAttached = true;
    qCDebug(KITSI_MEDIA) << "Our own camera is on screen";
}

void MediaSession::attachRemoteVideoSink(int id)
{
    auto it = m_remoteVideos.find(id);
    if (!m_pipeline || it == m_remoteVideos.end() || !it->sink || it->attached) {
        return;
    }

    GstElement *display = buildDisplayChain(it->sink);
    if (!display) {
        return;
    }

    if (!it->tee) {
        qCWarning(KITSI_MEDIA) << "Remote camera" << id << "has nothing to draw from";
        discard(display);
        return;
    }

    gst_bin_add(GST_BIN(m_pipeline), display);
    gst_element_sync_state_with_parent(display);

    GstPad *displaySink = gst_element_get_static_pad(display, "sink");
    GstPad *teeSrc = gst_element_request_pad_simple(it->tee, "src_%u");
    const GstPadLinkReturn linked = displaySink && teeSrc ? gst_pad_link(teeSrc, displaySink) : GST_PAD_LINK_REFUSED;
    if (displaySink) {
        gst_object_unref(displaySink);
    }

    if (linked != GST_PAD_LINK_OK) {
        qCWarning(KITSI_MEDIA) << "Could not show remote camera" << id << "code" << linked;
        if (teeSrc) {
            gst_element_release_request_pad(it->tee, teeSrc);
            gst_object_unref(teeSrc);
        }
        gst_element_set_state(display, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(m_pipeline), display);
        return;
    }

    it->displayPad = teeSrc;

    it->display = display;
    it->attached = true;
    qCDebug(KITSI_MEDIA) << "Remote camera" << id << "is on screen";
}

void MediaSession::removeRemoteVideo(quint32 ssrc)
{
    for (auto it = m_remoteVideos.begin(); it != m_remoteVideos.end(); ++it) {
        if (it->ssrc != ssrc) {
            continue;
        }

        const int id = it.key();
        qCDebug(KITSI_MEDIA) << "Remote camera" << id << "has gone";

        // Only what draws the picture is taken away. The decoder behind it stays,
        // still reading the stream into the sink that throws frames away, because
        // webrtcbin may well go on delivering this stream for a while yet: it is
        // told a camera has stopped by the room, not by the transport. Pulling the
        // decoder out from under a pad that is still being fed is what stops the
        // shared transport, and that costs everybody their picture and their sound
        // rather than just this one tile. What is left idles until the call ends,
        // which is when the whole pipeline goes anyway.
        if (it->displayPad) {
            gst_element_release_request_pad(it->tee, it->displayPad);
            gst_object_unref(it->displayPad);
            it->displayPad = nullptr;
        }

        if (it->display) {
            gst_element_set_state(it->display, GST_STATE_NULL);
            gst_bin_remove(GST_BIN(m_pipeline), it->display);
            it->display = nullptr;
        }

        it->sink = nullptr;
        it->attached = false;

        QMetaObject::invokeMethod(this, [this, id]() { Q_EMIT remoteVideoRemoved(id); }, Qt::QueuedConnection);
        return;
    }
}

void MediaSession::attachDecodedStream(GstPad *pad, quint32 ssrc)
{
    if (!m_pipeline) {
        return;
    }

    RemoteVideo video;
    video.pad = GST_PAD(gst_object_ref(pad));
    video.ssrc = ssrc;
    video.decoder = gst_pad_get_parent_element(pad);

    // Something must read this stream at every moment of its life. Every remote
    // stream shares one transport, and one that stops being consumed pushes back
    // through its jitter buffer and stalls the whole call within a fraction of a
    // second: not one camera lost, but everybody's picture and sound at once.
    //
    // So the stream is split, and a sink that throws frames away is kept on one
    // branch for as long as the stream exists. The screen is only ever the second
    // branch. A tile that cannot start, or one taken away when somebody leaves,
    // then costs exactly that one picture, because the stream is still being read
    // either way. The tee is told to carry on when a branch will not take data,
    // which is what stops a failure there from ever reaching the transport.
    video.tee = gst_element_factory_make("tee", nullptr);
    video.parking = gst_element_factory_make("fakesink", nullptr);
    if (video.tee && video.parking) {
        g_object_set(video.tee, "allow-not-linked", TRUE, nullptr);
        g_object_set(video.parking, "sync", FALSE, "async", FALSE, nullptr);

        gst_bin_add_many(GST_BIN(m_pipeline), video.tee, video.parking, nullptr);
        gst_element_sync_state_with_parent(video.tee);
        gst_element_sync_state_with_parent(video.parking);

        GstPad *teeSink = gst_element_get_static_pad(video.tee, "sink");
        gst_pad_link(pad, teeSink);
        gst_object_unref(teeSink);

        GstPad *teeSrc = gst_element_request_pad_simple(video.tee, "src_%u");
        GstPad *parkingPad = gst_element_get_static_pad(video.parking, "sink");
        if (teeSrc && parkingPad) {
            gst_pad_link(teeSrc, parkingPad);
        }
        if (teeSrc) {
            gst_object_unref(teeSrc);
        }
        if (parkingPad) {
            gst_object_unref(parkingPad);
        }
    } else {
        qCWarning(KITSI_MEDIA) << "Could not build the chain that reads an incoming camera";
        discard(video.tee);
        discard(video.parking);
        video.tee = nullptr;
        video.parking = nullptr;
    }

    const int id = m_nextRemoteVideoId++;
    m_remoteVideos.insert(id, video);

    // The signal is for the interface, which lives on the Qt thread.
    QMetaObject::invokeMethod(this, [this, id, ssrc]() { Q_EMIT remoteVideoAdded(id, ssrc); }, Qt::QueuedConnection);
}

void MediaSession::discardStream(GstPad *pad)
{
    GstElement *sink = gst_element_factory_make("fakesink", nullptr);
    if (!sink) {
        return;
    }

    g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add(GST_BIN(m_pipeline), sink);
    gst_element_sync_state_with_parent(sink);

    GstPad *sinkPad = gst_element_get_static_pad(sink, "sink");
    gst_pad_link(pad, sinkPad);
    gst_object_unref(sinkPad);
}

void MediaSession::dropRemoteVideos()
{
    for (auto it = m_remoteVideos.begin(); it != m_remoteVideos.end(); ++it) {
        if (m_pipeline) {
            if (it->displayPad) {
                gst_element_release_request_pad(it->tee, it->displayPad);
                gst_object_unref(it->displayPad);
                it->displayPad = nullptr;
            }

            if (GstPad *peer = gst_pad_get_peer(it->pad)) {
                gst_pad_unlink(it->pad, peer);
                gst_object_unref(peer);
            }

            for (GstElement *element : { it->display, it->parking, it->tee, it->decoder }) {
                if (!element || GST_OBJECT_PARENT(element) != GST_OBJECT(m_pipeline)) {
                    continue;
                }
                gst_element_set_state(element, GST_STATE_NULL);
                gst_bin_remove(GST_BIN(m_pipeline), element);
            }
        }

        if (it->pad) {
            gst_object_unref(it->pad);
        }
        if (it->decoder) {
            gst_object_unref(it->decoder);
        }
    }
    m_remoteVideos.clear();
}

void MediaSession::attachReceiver(GstPad *pad)
{
    if (!m_pipeline || GST_PAD_DIRECTION(pad) != GST_PAD_SRC) {
        return;
    }

    // Everything arrives on one bundled transport, so let decodebin work out what
    // each stream is rather than hard coding depayloaders.
    GstElement *decode = gst_element_factory_make("decodebin", nullptr);
    if (!decode) {
        qCWarning(KITSI_MEDIA) << "Cannot decode an incoming stream without decodebin";
        return;
    }

    // This stream is joining a call that is already running, and working out what a
    // stream is takes a moment. Left to say so in the usual way, that moment is
    // spoken on behalf of the whole pipeline: it drops out of playing and back to
    // paused, and everybody's picture and sound stops until the newcomer is sorted
    // out. It is asked to keep that to itself, so one person arriving costs the
    // people already here nothing.
    g_object_set(decode, "async-handling", TRUE, nullptr);

    GstCaps *incoming = gst_pad_get_current_caps(pad);
    gchar *description = incoming ? gst_caps_to_string(incoming) : g_strdup("(no caps)");
    qCDebug(KITSI_MEDIA) << "The bridge opened a stream to us:" << description;
    g_free(description);
    if (incoming) {
        gst_caps_unref(incoming);
    }

    // The SSRC belongs to the incoming pad, not to anything decodebin produces, so
    // it is read here and carried through.
    guint ssrc = 0;
    if (GstCaps *caps = gst_pad_get_current_caps(pad)) {
        gst_structure_get_uint(gst_caps_get_structure(caps, 0), "ssrc", &ssrc);
        gst_caps_unref(caps);
    }
    g_object_set_data(G_OBJECT(decode), "kitsi-ssrc", GUINT_TO_POINTER(ssrc));

    g_signal_connect(decode, "pad-added", G_CALLBACK(+[](GstElement *element, GstPad *decoded, gpointer data) {
        auto *self = static_cast<MediaSession *>(data);
        const quint32 ssrc = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(element), "kitsi-ssrc"));

        if (padCarriesVideo(decoded)) {
            // Which stream this is decides whose name and picture the tile carries,
            // and the SSRC is the only thing that says so. It travels on the caps of
            // the pad webrtcbin handed us, upstream of the decoder.
            qCDebug(KITSI_MEDIA) << "A remote video stream arrived, ssrc" << ssrc;
            self->attachDecodedStream(decoded, ssrc);
            return;
        }

        qCDebug(KITSI_MEDIA) << "A remote audio stream arrived";

        if (!self->m_mixer) {
            return;
        }

        GstElement *convert = gst_element_factory_make("audioconvert", nullptr);
        GstElement *resample = gst_element_factory_make("audioresample", nullptr);
        if (!convert || !resample) {
            discard(convert);
            discard(resample);
            return;
        }

        gst_bin_add_many(GST_BIN(self->m_pipeline), convert, resample, nullptr);
        gst_element_sync_state_with_parent(convert);
        gst_element_sync_state_with_parent(resample);
        gst_element_link(convert, resample);

        // Every participant gets their own input on the mixer.
        GstPad *mixerPad = gst_element_request_pad_simple(self->m_mixer, "sink_%u");
        GstPad *resamplePad = gst_element_get_static_pad(resample, "src");
        gst_pad_link(resamplePad, mixerPad);
        gst_object_unref(resamplePad);
        gst_object_unref(mixerPad);

        GstPad *sinkPad = gst_element_get_static_pad(convert, "sink");
        gst_pad_link(decoded, sinkPad);
        gst_object_unref(sinkPad);
    }),
        this);

    // Retransmission streams and anything else with no decoder would otherwise sit
    // there unread, and everything shares one transport: a single stream that stops
    // being consumed stops the call.
    g_signal_connect(decode, "unknown-type",
        G_CALLBACK(+[](GstElement *, GstPad *unknown, GstCaps *caps, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            gchar *description = gst_caps_to_string(caps);
            qCWarning(KITSI_MEDIA) << "Nothing can decode an incoming stream, discarding it:" << description;
            g_free(description);
            self->discardStream(unknown);
        }),
        this);

    gst_bin_add(GST_BIN(m_pipeline), decode);
    gst_element_sync_state_with_parent(decode);

    GstPad *sinkPad = gst_element_get_static_pad(decode, "sink");
    const GstPadLinkReturn result = gst_pad_link(pad, sinkPad);
    gst_object_unref(sinkPad);

    if (result != GST_PAD_LINK_OK) {
        qCWarning(KITSI_MEDIA) << "Could not attach an incoming stream, code" << result;
    }
}

void MediaSession::deliverAnswer(const QString &sdp)
{
    // Which codecs the answer offers decides what anybody can send us, so it is
    // worth stating rather than inferring from whether pictures turn up.
    for (const QString &line : sdp.split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("m=video"))) {
            qCDebug(KITSI_MEDIA).noquote() << "Answering with" << line.trimmed();
        }
    }
    Q_EMIT answerReady(sdp, m_audioSsrc, m_videoSsrc);
}

void MediaSession::deliverCandidate(int mLineIndex, const QString &candidate)
{
    Q_EMIT localCandidate(mLineIndex, candidate);
}

void MediaSession::deliverError(const QString &message)
{
    qCWarning(KITSI_MEDIA) << "Call failed:" << message;
    Q_EMIT errorOccurred(message);
}

void MediaSession::stop()
{
    if (m_busTimer) {
        m_busTimer->stop();
    }
    if (m_statsTimer) {
        m_statsTimer->stop();
    }

    dropRemoteVideos();

    if (!m_pipeline) {
        return;
    }

    releaseSink(m_localVideoSink, m_pipeline);

    gst_element_set_state(m_pipeline, GST_STATE_NULL);
    gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
    m_webrtc = nullptr;
    m_mixer = nullptr;
    m_audioValve = nullptr;
    m_audioSource = nullptr;
    m_audioEntry = nullptr;
    m_videoValve = nullptr;
    m_videoEncoder = nullptr;
    m_videoPace = nullptr;
    m_videoTee = nullptr;
    m_videoEntry = nullptr;
    m_videoSource = nullptr;
    // The sinks belonged to the pipeline, so they went down with it.
    m_localVideoSink = nullptr;
    m_localVideoAttached = false;
    m_echoProbeReady = false;
    m_audioSsrc = 0;
    m_videoSsrc = 0;
    m_videoMediaIndex = -1;
    m_receivableVideoCodecs.clear();
}

void MediaSession::settleLateSink(GstElement *sink)
{
    if (sink && g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "async")) {
        g_object_set(sink, "async", FALSE, nullptr);
    }
}

bool MediaSession::belongsToOurCamera(GstObject *object) const
{
    if (!m_videoSource) {
        return false;
    }

    // The element that complains is usually somewhere inside the camera bin rather
    // than the bin itself, so the whole line of parents is walked.
    for (GstObject *at = object; at; at = GST_OBJECT_PARENT(at)) {
        if (at == GST_OBJECT(m_videoSource)) {
            return true;
        }
    }
    return false;
}

void MediaSession::dropOurCamera(const QString &reason)
{
    // One camera going wrong produces a burst of complaints, from the device and
    // from everything downstream of it, and each of them describes the same thing
    // that has already been dealt with.
    if (m_cameraStopped) {
        return;
    }
    m_cameraStopped = true;

    qCWarning(KITSI_MEDIA) << "Carrying on without our camera:" << reason;

    // Shut the branch rather than leave it failing, or the same error arrives again
    // and again for the rest of the call.
    if (m_videoValve) {
        g_object_set(m_videoValve, "drop", TRUE, nullptr);
    }
    if (m_videoSource) {
        // Locked first. The pipeline is about to be asked for playing again, and
        // that would otherwise start this camera back up, straight into the failure
        // it just had: the device is busy, so it fails, so it is put down, so the
        // pipeline is started again, round and round for the rest of the call.
        gst_element_set_locked_state(m_videoSource, TRUE);
        gst_element_set_state(m_videoSource, GST_STATE_NULL);
    }
    m_videoMuted = true;

    // The pipeline is deliberately left alone. Asking it for playing from here is
    // the deadlock this whole class is arranged to avoid: a state change waits for
    // every element to agree, and the sink drawing into the interface cannot agree
    // until Qt's own thread hands it a context, which it will not do while this
    // thread is holding everything up waiting for exactly that. The camera is
    // locked instead, which takes it out of the pipeline's reckoning entirely, so
    // there is nothing left holding the others back.
    Q_EMIT cameraFailed(reason);
}

void MediaSession::reportConnection()
{
    if (!m_webrtc || !m_pipeline) {
        return;
    }

    // A stalled call and a quiet one look identical from the interface, so the state
    // is worth saying out loud: a pipeline that never reached playing holds every
    // stream still while the network side carries on as if nothing were wrong.
    GstState state = GST_STATE_VOID_PENDING;
    GstState pending = GST_STATE_VOID_PENDING;
    gst_element_get_state(m_pipeline, &state, &pending, 0);
    if (state != GST_STATE_PLAYING) {
        // Naming the elements that have not got there is the whole diagnosis: a
        // pipeline waits for the slowest of them, and one sink that can never
        // produce its first picture holds every other stream still behind it.
        QStringList waiting;
        GstIterator *children = gst_bin_iterate_recurse(GST_BIN(m_pipeline));
        GValue item = G_VALUE_INIT;
        while (gst_iterator_next(children, &item) == GST_ITERATOR_OK) {
            auto *child = GST_ELEMENT(g_value_get_object(&item));
            GstState childState = GST_STATE_VOID_PENDING;
            if (child && gst_element_get_state(child, &childState, nullptr, 0) != GST_STATE_CHANGE_FAILURE
                && childState != GST_STATE_PLAYING && waiting.size() < 8) {
                gchar *name = gst_element_get_name(child);
                waiting.append(QStringLiteral("%1 (%2)").arg(
                    QString::fromUtf8(name), QString::fromUtf8(gst_element_state_get_name(childState))));
                g_free(name);
            }
            g_value_reset(&item);
        }
        g_value_unset(&item);
        gst_iterator_free(children);

        qCWarning(KITSI_MEDIA) << "The call pipeline is" << gst_element_state_get_name(state) << "and heading for"
                               << gst_element_state_get_name(pending) << "- still waiting on" << waiting;
    }

    // webrtcbin knows which path it settled on and how much has crossed it. When a
    // call goes quiet, that is the difference between nobody sending and nothing
    // arriving, and there is no other way to tell them apart from out here.
    GstPromise *promise = gst_promise_new_with_change_func(
        [](GstPromise *promise, gpointer) {
            const GstStructure *reply = gst_promise_get_reply(promise);
            if (!reply) {
                gst_promise_unref(promise);
                return;
            }

            gst_structure_foreach(
                reply,
                [](GQuark, const GValue *value, gpointer) -> gboolean {
                    if (!GST_VALUE_HOLDS_STRUCTURE(value)) {
                        return TRUE;
                    }

                    const GstStructure *entry = gst_value_get_structure(value);

                    // The kind of entry is an enum rather than a string, and asking
                    // for it as a string quietly answers nothing at all.
                    GstWebRTCStatsType type = GST_WEBRTC_STATS_CODEC;
                    if (!gst_structure_get(entry, "type", GST_TYPE_WEBRTC_STATS_TYPE, &type, nullptr)) {
                        return TRUE;
                    }

                    if (type == GST_WEBRTC_STATS_INBOUND_RTP) {
                        guint ssrc = 0;
                        guint64 packets = 0;
                        gint64 lost = 0;
                        gst_structure_get_uint(entry, "ssrc", &ssrc);
                        gst_structure_get_uint64(entry, "packets-received", &packets);
                        gst_structure_get_int64(entry, "packets-lost", &lost);
                        qCDebug(KITSI_MEDIA) << "Arriving:" << gst_structure_get_string(entry, "kind") << "ssrc" << ssrc
                                             << "packets" << packets << "lost" << lost;
                        return TRUE;
                    }

                    if (type == GST_WEBRTC_STATS_OUTBOUND_RTP) {
                        guint ssrc = 0;
                        guint64 packets = 0;
                        gst_structure_get_uint(entry, "ssrc", &ssrc);
                        gst_structure_get_uint64(entry, "packets-sent", &packets);
                        qCDebug(KITSI_MEDIA) << "Leaving:" << gst_structure_get_string(entry, "kind") << "ssrc" << ssrc
                                             << "packets" << packets;
                        return TRUE;
                    }

                    if (type == GST_WEBRTC_STATS_CANDIDATE_PAIR) {
                        gboolean nominated = FALSE;
                        gst_structure_get_boolean(entry, "nominated", &nominated);
                        if (!nominated) {
                            return TRUE;
                        }
                    } else if (type != GST_WEBRTC_STATS_TRANSPORT) {
                        return TRUE;
                    }

                    gchar *text = gst_structure_to_string(entry);
                    qCDebug(KITSI_MEDIA) << "Connection:" << text;
                    g_free(text);
                    return TRUE;
                },
                nullptr);

            gst_promise_unref(promise);
        },
        nullptr, nullptr);

    g_signal_emit_by_name(m_webrtc, "get-stats", nullptr, promise);
}

void MediaSession::drainBus()
{
    if (!m_pipeline) {
        return;
    }

    GstBus *bus = gst_element_get_bus(m_pipeline);
    if (!bus) {
        return;
    }

    while (GstMessage *message
        = gst_bus_pop_filtered(bus, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_WARNING))) {
        GError *error = nullptr;
        gchar *debug = nullptr;

        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            gst_message_parse_error(message, &error, &debug);
            const QString text = QString::fromUtf8(error ? error->message : "unknown error");
            qCWarning(KITSI_MEDIA) << "Call pipeline error:" << text << "detail:" << (debug ? debug : "none");

            // A camera is one branch of a call, and the rest of the call does not
            // depend on it. Reported as a failure of the whole pipeline it stops
            // everything, so the person who switched their own camera off and on
            // again freezes everybody else's picture, which is how this came up.
            if (belongsToOurCamera(GST_MESSAGE_SRC(message))) {
                dropOurCamera(text);
            } else {
                Q_EMIT errorOccurred(text);
            }
        } else {
            gst_message_parse_warning(message, &error, &debug);
            qCWarning(KITSI_MEDIA) << "Call pipeline warning:" << (error ? error->message : "unknown warning");
        }

        g_clear_error(&error);
        g_free(debug);
        gst_message_unref(message);
    }

    gst_object_unref(bus);
}
