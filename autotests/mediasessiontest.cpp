// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QDomDocument>
#include <QFile>
#include <QSignalSpy>
#include <QTest>

#include <gst/gst.h>

#include "media/mediasession.h"
#include "sdp/jinglesdp.h"

/*
 * Drives webrtcbin with the offer a real deployment sent, with no network needed.
 * This is the join path end to end short of actually connecting: translate the
 * offer, answer it, and turn the answer back into a session-accept.
 */
class MediaSessionTest : public QObject
{
    Q_OBJECT

private:
    static JingleSdp::Offer capturedOffer()
    {
        QFile file(QFINDTESTDATA("data/session-initiate-opensuse.xml"));
        if (!file.open(QIODevice::ReadOnly)) {
            return JingleSdp::Offer();
        }

        QDomDocument document;
        if (!document.setContent(&file, QDomDocument::ParseOption::UseNamespaceProcessing)) {
            return JingleSdp::Offer();
        }
        return JingleSdp::offerFromJingle(document.documentElement());
    }

    /** Stand in sources, so the test needs neither a microphone nor a camera. */
    static MediaSession::LocalStreams capturedStreams(const JingleSdp::Offer &offer)
    {
        MediaSession::LocalStreams streams;

        streams.audioSource = gst_element_factory_make("audiotestsrc", nullptr);
        streams.opusPayloadType = JingleSdp::payloadTypeFor(offer, QStringLiteral("opus"));
        streams.videoSource = gst_element_factory_make("videotestsrc", nullptr);
        streams.vp8PayloadType = JingleSdp::payloadTypeFor(offer, QStringLiteral("VP8"));

        if (streams.audioSource) {
            g_object_set(streams.audioSource, "is-live", TRUE, nullptr);
        }
        if (streams.videoSource) {
            g_object_set(streams.videoSource, "is-live", TRUE, nullptr);
        }

        return streams;
    }

private Q_SLOTS:
    void initTestCase()
    {
        gst_init(nullptr, nullptr);

        // Without these the session cannot be built at all, so say so plainly
        // rather than failing later with something cryptic.
        for (const char *name : { "webrtcbin", "opusenc", "rtpopuspay", "audiotestsrc", "vp8enc", "rtpvp8pay",
                 "videotestsrc", "valve", "tee" }) {
            GstElement *element = gst_element_factory_make(name, nullptr);
            QVERIFY2(element, qPrintable(QStringLiteral("missing GStreamer element %1").arg(QLatin1String(name))));
            gst_object_unref(element);
        }
    }

    void answersTheCapturedOffer()
    {
        const JingleSdp::Offer offer = capturedOffer();
        QVERIFY(offer.isValid());

        MediaSession session;
        QSignalSpy answers(&session, &MediaSession::answerReady);
        QSignalSpy failures(&session, &MediaSession::errorOccurred);

        session.start(offer.sdp, capturedStreams(offer));
        QVERIFY2(answers.wait(15000),
            failures.isEmpty() ? "webrtcbin never produced an answer"
                               : qPrintable(failures.constFirst().constFirst().toString()));

        const QString answer = answers.constFirst().constFirst().toString();

        // The answer has to mirror the offer's bundled shape or the bridge will
        // reject it.
        QVERIFY(answer.contains(QStringLiteral("m=audio")));
        QVERIFY(answer.contains(QStringLiteral("a=mid:audio")));
        QVERIFY(answer.contains(QStringLiteral("a=mid:video")));
        QVERIFY(answer.contains(QStringLiteral("a=group:BUNDLE")));
        QVERIFY(answer.contains(QStringLiteral("a=rtcp-mux")));
        QVERIFY(answer.contains(QStringLiteral("a=ice-ufrag:")));
        QVERIFY(answer.contains(QStringLiteral("a=fingerprint:")));
        // Opus has to keep the payload number the focus asked for. GStreamer spells
        // the name in upper case, which SDP allows.
        QVERIFY(answer.contains(QStringLiteral("a=rtpmap:111 OPUS/48000/2")));
        QVERIFY(answer.contains(QStringLiteral("a=rtpmap:100 VP8/90000")));
        // Both directions have to be offered, or the bridge has nothing to forward.
        QVERIFY(answer.contains(QStringLiteral("a=sendrecv")));
        // We answer, so we are the DTLS client and must never say actpass.
        QVERIFY(answer.contains(QStringLiteral("a=setup:active")));
        QVERIFY(!answer.contains(QStringLiteral("a=setup:actpass")));

        session.stop();
    }

    void swapsTheMicrophoneDuringTheCall()
    {
        const JingleSdp::Offer offer = capturedOffer();
        QVERIFY(offer.isValid());

        MediaSession session;
        QSignalSpy answers(&session, &MediaSession::answerReady);
        MediaSession::LocalStreams streams = capturedStreams(offer);
        GstElement *previous = GST_ELEMENT(gst_object_ref(streams.audioSource));
        session.start(offer.sdp, streams);
        QVERIFY(answers.wait(15000));

        GstElement *microphone = gst_element_factory_make("audiotestsrc", nullptr);
        QVERIFY(microphone);
        gst_object_ref(microphone);
        session.replaceAudioSource(microphone);

        QVERIFY(!GST_OBJECT_PARENT(previous));
        QVERIFY(GST_OBJECT_PARENT(microphone));
        GstPad *pad = gst_element_get_static_pad(microphone, "src");
        QVERIFY(gst_pad_is_linked(pad));
        gst_object_unref(pad);

        session.stop();
        gst_object_unref(microphone);
        gst_object_unref(previous);
    }

    void turnsTheAnswerIntoASessionAccept()
    {
        const JingleSdp::Offer offer = capturedOffer();
        QVERIFY(offer.isValid());

        MediaSession session;
        QSignalSpy answers(&session, &MediaSession::answerReady);

        session.start(offer.sdp, capturedStreams(offer));
        QVERIFY(answers.wait(15000));

        const QList<QVariant> reported = answers.constFirst();
        const QString answer = reported.at(0).toString();
        // The SSRCs travel with the answer, since reading them back afterwards
        // would be a race across the media thread.
        const quint32 reportedAudioSsrc = reported.at(1).value<quint32>();
        const quint32 reportedVideoSsrc = reported.at(2).value<quint32>();

        // What we tell the focus we are sending has to be what webrtcbin actually
        // put in the answer, so it is read back out rather than made up here.
        JingleSdp::LocalSource audio = JingleSdp::localSourceFromAnswer(answer, QStringLiteral("audio"));
        audio.ssrc = reportedAudioSsrc;
        audio.name = QStringLiteral("kitsi001-a0");
        QVERIFY(audio.ssrc != 0);

        JingleSdp::LocalSource video = JingleSdp::localSourceFromAnswer(answer, QStringLiteral("video"));
        video.ssrc = reportedVideoSsrc;
        video.name = QStringLiteral("kitsi001-v0");
        QVERIFY(video.ssrc != 0);

        QString error;
        const QString accept = JingleSdp::acceptFromSdp(answer, offer, { audio, video }, &error);
        QVERIFY2(!accept.isEmpty(), qPrintable(error));

        QDomDocument document;
        const auto parsed = document.setContent(accept, QDomDocument::ParseOption::UseNamespaceProcessing);
        QVERIFY2(parsed, qPrintable(parsed.errorMessage));

        QCOMPARE(document.documentElement().attribute(QStringLiteral("action")), QStringLiteral("session-accept"));
        QVERIFY(accept.contains(QStringLiteral("setup='active'")));
        QVERIFY(accept.contains(QStringLiteral("name='kitsi001-a0'")));
        QVERIFY(accept.contains(QStringLiteral("name='kitsi001-v0'")));
        QVERIFY(accept.contains(QStringLiteral("ssrc='%1'").arg(audio.ssrc)));
        QVERIFY(accept.contains(QStringLiteral("ssrc='%1'").arg(video.ssrc)));
        // The codec name must go back in the offer's own spelling.
        QVERIFY(accept.contains(QStringLiteral("name='opus'")));
        QVERIFY(!accept.contains(QStringLiteral("name='OPUS'")));

        session.stop();
    }

    void reportsWhenTheOfferIsUnreadable()
    {
        MediaSession session;
        QSignalSpy failures(&session, &MediaSession::startFailed);

        session.start(QStringLiteral("this is not sdp"), MediaSession::LocalStreams());
        QCOMPARE(failures.count(), 1);
    }

    /*
     * A camera another program is already using must cost this person their own
     * picture and nothing else. It used to cost them the whole call: the pipeline
     * failed to start, and with it went everybody else's camera and the sound too.
     */
    void aCameraSomethingElseIsUsingDoesNotCostTheCall()
    {
        const JingleSdp::Offer offer = capturedOffer();
        QVERIFY(offer.isValid());

        MediaSession::LocalStreams streams = capturedStreams(offer);
        gst_object_unref(streams.videoSource);

        // Stands in for a camera that is already taken: the element builds and links
        // like any other, and only refuses when it is asked to start.
        streams.videoSource = gst_element_factory_make("filesrc", nullptr);
        QVERIFY(streams.videoSource);
        g_object_set(streams.videoSource, "location", "/nonexistent/camera", nullptr);

        MediaSession session;
        QSignalSpy answers(&session, &MediaSession::answerReady);
        QSignalSpy refusals(&session, &MediaSession::startFailed);
        QSignalSpy cameraFailures(&session, &MediaSession::cameraFailed);

        session.start(offer.sdp, streams);

        QVERIFY2(answers.wait(15000), "the call did not go ahead without the camera");
        QCOMPARE(refusals.count(), 0);
        QCOMPARE(cameraFailures.count(), 1);
    }

    /*
     * A tile joins a call that is already running, and the camera behind it may be
     * muted or simply slow to send its first frame. A sink waiting for that picture
     * must not hold the call still: this is the freeze where the sound carried on
     * and every camera in the room stopped, so it is worth pinning down.
     */
    void aSinkWithNothingToShowLetsTheCallCarryOn()
    {
        GstElement *pipeline = gst_pipeline_new("test");
        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        GstElement *sink = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(pipeline && source && sink);

        g_object_set(source, "is-live", TRUE, nullptr);
        gst_bin_add_many(GST_BIN(pipeline), source, sink, nullptr);
        QVERIFY(gst_element_link(source, sink));
        QCOMPARE(gst_element_set_state(pipeline, GST_STATE_PLAYING), GST_STATE_CHANGE_ASYNC);
        QCOMPARE(gst_element_get_state(pipeline, nullptr, nullptr, 5 * GST_SECOND), GST_STATE_CHANGE_SUCCESS);

        // A tile for a camera that is not sending: nothing will ever reach it.
        GstElement *late = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(late);
        MediaSession::settleLateSink(late);
        gst_bin_add(GST_BIN(pipeline), late);
        QVERIFY(gst_element_sync_state_with_parent(late));

        GstState state = GST_STATE_VOID_PENDING;
        QCOMPARE(gst_element_get_state(pipeline, &state, nullptr, GST_SECOND), GST_STATE_CHANGE_SUCCESS);
        QCOMPARE(state, GST_STATE_PLAYING);

        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }

    /*
     * Somebody joining a call sends a stream that needs a decoder, and working out
     * what the stream is takes a moment. A decoder that announces that moment on
     * behalf of the whole pipeline takes the call out of playing while it settles,
     * which is everybody's picture and sound stopping because one person arrived.
     */
    void aDecoderJoiningLateLetsTheCallCarryOn()
    {
        GstElement *pipeline = gst_pipeline_new("test");
        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        GstElement *sink = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(pipeline && source && sink);

        g_object_set(source, "is-live", TRUE, nullptr);
        gst_bin_add_many(GST_BIN(pipeline), source, sink, nullptr);
        QVERIFY(gst_element_link(source, sink));
        gst_element_set_state(pipeline, GST_STATE_PLAYING);
        QCOMPARE(gst_element_get_state(pipeline, nullptr, nullptr, 5 * GST_SECOND), GST_STATE_CHANGE_SUCCESS);

        // A decoder for a stream that has not started arriving yet.
        GstElement *late = gst_element_factory_make("decodebin", nullptr);
        QVERIFY(late);
        g_object_set(late, "async-handling", TRUE, nullptr);
        gst_bin_add(GST_BIN(pipeline), late);
        gst_element_sync_state_with_parent(late);

        GstState state = GST_STATE_VOID_PENDING;
        QCOMPARE(gst_element_get_state(pipeline, &state, nullptr, GST_SECOND), GST_STATE_CHANGE_SUCCESS);
        QCOMPARE(state, GST_STATE_PLAYING);

        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }

    /* The same decoder left as it comes takes the call with it, which is the bug. */
    void aDecoderLeftAsItComesHoldsTheCall()
    {
        GstElement *pipeline = gst_pipeline_new("test");
        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        GstElement *sink = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(pipeline && source && sink);

        g_object_set(source, "is-live", TRUE, nullptr);
        gst_bin_add_many(GST_BIN(pipeline), source, sink, nullptr);
        QVERIFY(gst_element_link(source, sink));
        gst_element_set_state(pipeline, GST_STATE_PLAYING);
        QCOMPARE(gst_element_get_state(pipeline, nullptr, nullptr, 5 * GST_SECOND), GST_STATE_CHANGE_SUCCESS);

        GstElement *late = gst_element_factory_make("decodebin", nullptr);
        QVERIFY(late);
        gst_bin_add(GST_BIN(pipeline), late);
        gst_element_sync_state_with_parent(late);

        GstState state = GST_STATE_VOID_PENDING;
        QCOMPARE(gst_element_get_state(pipeline, &state, nullptr, GST_SECOND), GST_STATE_CHANGE_ASYNC);
        QCOMPARE(state, GST_STATE_PAUSED);

        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }

    /* The same sink left as it comes holds the whole pipeline, which is the bug. */
    void aSinkLeftAsItComesHoldsTheCall()
    {
        GstElement *pipeline = gst_pipeline_new("test");
        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        GstElement *sink = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(pipeline && source && sink);

        g_object_set(source, "is-live", TRUE, nullptr);
        gst_bin_add_many(GST_BIN(pipeline), source, sink, nullptr);
        QVERIFY(gst_element_link(source, sink));
        gst_element_set_state(pipeline, GST_STATE_PLAYING);
        QCOMPARE(gst_element_get_state(pipeline, nullptr, nullptr, 5 * GST_SECOND), GST_STATE_CHANGE_SUCCESS);

        GstElement *late = gst_element_factory_make("fakesink", nullptr);
        QVERIFY(late);
        gst_bin_add(GST_BIN(pipeline), late);
        gst_element_sync_state_with_parent(late);

        GstState state = GST_STATE_VOID_PENDING;
        QCOMPARE(gst_element_get_state(pipeline, &state, nullptr, GST_SECOND), GST_STATE_CHANGE_ASYNC);
        QCOMPARE(state, GST_STATE_PAUSED);

        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }
};

QTEST_GUILESS_MAIN(MediaSessionTest)
#include "mediasessiontest.moc"
