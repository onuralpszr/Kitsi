// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mediasession.h"

#include <QTimer>

#include <gst/sdp/sdp.h>

#include <gst/webrtc/webrtc.h>

#include "kitsi_media_debug.h"

namespace {

/** Reads the SSRC out of an a=ssrc line for the given media section. */
quint32 firstSsrcFor(GstSDPMessage *message, const char *media)
{
    for (guint i = 0; i < gst_sdp_message_medias_len(message); ++i) {
        const GstSDPMedia *section = gst_sdp_message_get_media(message, i);
        if (g_strcmp0(gst_sdp_media_get_media(section), media) != 0) {
            continue;
        }
        for (guint a = 0; a < gst_sdp_media_attributes_len(section); ++a) {
            const GstSDPAttribute *attribute = gst_sdp_media_get_attribute(section, a);
            if (g_strcmp0(attribute->key, "ssrc") != 0 || !attribute->value) {
                continue;
            }
            return static_cast<quint32>(g_ascii_strtoull(attribute->value, nullptr, 10));
        }
    }
    return 0;
}

}

MediaSession::MediaSession(QObject *parent)
    : QObject(parent)
    , m_busTimer(new QTimer(this))
{
    // Pads arrive on GStreamer threads and are handed over by queued connection.
    qRegisterMetaType<GstPad *>();

    m_busTimer->setInterval(200);
    connect(m_busTimer, &QTimer::timeout, this, &MediaSession::drainBus);
}

MediaSession::~MediaSession() { stop(); }

bool MediaSession::isRunning() const { return m_pipeline != nullptr; }

quint32 MediaSession::audioSsrc() const { return m_audioSsrc; }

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

    gst_bin_add_many(GST_BIN(m_pipeline), m_mixer, convert, resample, sink, nullptr);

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

bool MediaSession::buildSendBranch(GstElement *audioSource, int opusPayloadType)
{
    GstElement *queue = gst_element_factory_make("queue", nullptr);
    GstElement *convert = gst_element_factory_make("audioconvert", nullptr);
    GstElement *resample = gst_element_factory_make("audioresample", nullptr);
    // The noise suppressor only works paired with the echo probe in the playback
    // chain, and refuses to start without it, so skip it if that is not there.
    GstElement *dsp = m_echoProbeReady ? gst_element_factory_make("webrtcdsp", nullptr) : nullptr;
    GstElement *encoder = gst_element_factory_make("opusenc", nullptr);
    GstElement *payloader = gst_element_factory_make("rtpopuspay", nullptr);
    GstElement *caps = gst_element_factory_make("capsfilter", nullptr);

    if (!queue || !convert || !resample || !encoder || !payloader || !caps) {
        qCWarning(KITSI_MEDIA) << "An audio element needed to send is missing";
        return false;
    }

    // Opus in Jitsi is always 48 kHz stereo capable, and the payload type has to
    // match the number the focus offered or the bridge drops the packets.
    g_object_set(encoder, "inband-fec", TRUE, "audio-type", 2051, nullptr);
    g_object_set(payloader, "pt", opusPayloadType, nullptr);

    GstCaps *rtpCaps = gst_caps_new_simple("application/x-rtp", "media", G_TYPE_STRING, "audio", "encoding-name",
        G_TYPE_STRING, "OPUS", "clock-rate", G_TYPE_INT, 48000, "payload", G_TYPE_INT, opusPayloadType, nullptr);
    g_object_set(caps, "caps", rtpCaps, nullptr);
    gst_caps_unref(rtpCaps);

    gst_bin_add_many(GST_BIN(m_pipeline), audioSource, queue, convert, resample, encoder, payloader, caps, nullptr);
    if (dsp) {
        gst_bin_add(GST_BIN(m_pipeline), dsp);
    }

    const bool linked = dsp
        ? gst_element_link_many(audioSource, queue, convert, resample, dsp, encoder, payloader, caps, nullptr)
        : gst_element_link_many(audioSource, queue, convert, resample, encoder, payloader, caps, nullptr);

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

    return true;
}

bool MediaSession::start(const QString &remoteOfferSdp, GstElement *audioSource, int opusPayloadType)
{
    stop();

    m_pipeline = gst_pipeline_new("call");
    m_webrtc = gst_element_factory_make("webrtcbin", "webrtc");

    if (!m_pipeline || !m_webrtc) {
        Q_EMIT errorOccurred(tr("Kitsi is missing the GStreamer WebRTC plugin."));
        stop();
        if (audioSource) {
            gst_object_unref(audioSource);
        }
        return false;
    }

    // Jitsi bundles everything onto one transport and always muxes RTCP.
    g_object_set(m_webrtc, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, nullptr);

    gst_bin_add(GST_BIN(m_pipeline), m_webrtc);

    if (!buildPlaybackChain()) {
        Q_EMIT errorOccurred(tr("The speakers could not be connected to the call."));
        stop();
        if (audioSource) {
            gst_object_unref(audioSource);
        }
        return false;
    }

    if (audioSource && !buildSendBranch(audioSource, opusPayloadType)) {
        Q_EMIT errorOccurred(tr("The microphone could not be connected to the call."));
        stop();
        return false;
    }

    g_signal_connect(m_webrtc, "pad-added", G_CALLBACK(+[](GstElement *, GstPad *pad, gpointer data) {
        auto *self = static_cast<MediaSession *>(data);
        // Arrives on a streaming thread, so hop to the Qt thread.
        gst_object_ref(pad);
        QMetaObject::invokeMethod(self, "attachReceiver", Qt::QueuedConnection, Q_ARG(GstPad *, pad));
    }),
        this);

    g_signal_connect(m_webrtc, "on-ice-candidate",
        G_CALLBACK(+[](GstElement *, guint mline, gchar *candidate, gpointer data) {
            auto *self = static_cast<MediaSession *>(data);
            QMetaObject::invokeMethod(self, "deliverCandidate", Qt::QueuedConnection,
                Q_ARG(int, static_cast<int>(mline)), Q_ARG(QString, QString::fromUtf8(candidate)));
        }),
        this);

    if (gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        Q_EMIT errorOccurred(tr("The call pipeline could not be started."));
        stop();
        return false;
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
        Q_EMIT errorOccurred(tr("The conference sent an offer Kitsi could not read."));
        stop();
        return false;
    }

    GstWebRTCSessionDescription *description = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, offer);

    // Asking for the answer only makes sense once the offer has actually been
    // applied, so the request is chained onto that completing.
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
                    session->m_audioSsrc = firstSsrcFor(answer->sdp, "audio");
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
    return true;
}

void MediaSession::addRemoteCandidate(int mLineIndex, const QString &candidate)
{
    if (!m_webrtc) {
        return;
    }
    g_signal_emit_by_name(
        m_webrtc, "add-ice-candidate", static_cast<guint>(mLineIndex), candidate.toUtf8().constData());
}

void MediaSession::attachReceiver(GstPad *pad)
{
    if (!m_pipeline || GST_PAD_DIRECTION(pad) != GST_PAD_SRC) {
        gst_object_unref(pad);
        return;
    }

    // Everything arrives on one bundled transport, so let decodebin work out what
    // each stream is rather than hard coding depayloaders.
    GstElement *decode = gst_element_factory_make("decodebin", nullptr);
    if (!decode) {
        gst_object_unref(pad);
        return;
    }

    g_signal_connect(decode, "pad-added", G_CALLBACK(+[](GstElement *, GstPad *decoded, gpointer data) {
        auto *self = static_cast<MediaSession *>(data);

        GstCaps *caps = gst_pad_get_current_caps(decoded);
        const GstStructure *structure = caps ? gst_caps_get_structure(caps, 0) : nullptr;
        const gchar *name = structure ? gst_structure_get_name(structure) : "";
        const bool isAudio = g_str_has_prefix(name, "audio/");
        if (caps) {
            gst_caps_unref(caps);
        }

        if (!isAudio) {
            // Video arrives once the video path is built.
            return;
        }

        if (!self->m_mixer) {
            return;
        }

        GstElement *convert = gst_element_factory_make("audioconvert", nullptr);
        GstElement *resample = gst_element_factory_make("audioresample", nullptr);
        if (!convert || !resample) {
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

    gst_bin_add(GST_BIN(m_pipeline), decode);
    gst_element_sync_state_with_parent(decode);

    GstPad *sinkPad = gst_element_get_static_pad(decode, "sink");
    gst_pad_link(pad, sinkPad);
    gst_object_unref(sinkPad);
    gst_object_unref(pad);
}

void MediaSession::deliverAnswer(const QString &sdp) { Q_EMIT answerReady(sdp); }

void MediaSession::deliverCandidate(int mLineIndex, const QString &candidate)
{
    Q_EMIT localCandidate(mLineIndex, candidate);
}

void MediaSession::deliverError(const QString &message) { Q_EMIT errorOccurred(message); }

void MediaSession::stop()
{
    if (m_busTimer) {
        m_busTimer->stop();
    }

    if (!m_pipeline) {
        return;
    }

    gst_element_set_state(m_pipeline, GST_STATE_NULL);
    gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
    m_webrtc = nullptr;
    m_audioSsrc = 0;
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
            Q_EMIT errorOccurred(text);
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
