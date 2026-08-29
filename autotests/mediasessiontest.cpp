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

private Q_SLOTS:
    void initTestCase()
    {
        gst_init(nullptr, nullptr);

        // Without these the session cannot be built at all, so say so plainly
        // rather than failing later with something cryptic.
        for (const char *name : { "webrtcbin", "opusenc", "rtpopuspay", "audiotestsrc" }) {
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

        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        QVERIFY(source);
        g_object_set(source, "is-live", TRUE, nullptr);

        QVERIFY(session.start(offer.sdp, source, 111));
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
        // We answer, so we are the DTLS client and must never say actpass.
        QVERIFY(answer.contains(QStringLiteral("a=setup:active")));
        QVERIFY(!answer.contains(QStringLiteral("a=setup:actpass")));

        session.stop();
    }

    void turnsTheAnswerIntoASessionAccept()
    {
        const JingleSdp::Offer offer = capturedOffer();
        QVERIFY(offer.isValid());

        MediaSession session;
        QSignalSpy answers(&session, &MediaSession::answerReady);

        GstElement *source = gst_element_factory_make("audiotestsrc", nullptr);
        g_object_set(source, "is-live", TRUE, nullptr);
        QVERIFY(session.start(offer.sdp, source, 111));
        QVERIFY(answers.wait(15000));

        const QString answer = answers.constFirst().constFirst().toString();

        JingleSdp::LocalSource audio;
        audio.ssrc = session.audioSsrc() != 0 ? session.audioSsrc() : 123456789;
        audio.name = QStringLiteral("kitsi001-a0");
        audio.mediaType = QStringLiteral("audio");
        audio.cname = QStringLiteral("kitsi");

        QString error;
        const QString accept = JingleSdp::acceptFromSdp(answer, offer, { audio }, &error);
        QVERIFY2(!accept.isEmpty(), qPrintable(error));

        QDomDocument document;
        const auto parsed = document.setContent(accept, QDomDocument::ParseOption::UseNamespaceProcessing);
        QVERIFY2(parsed, qPrintable(parsed.errorMessage));

        QCOMPARE(document.documentElement().attribute(QStringLiteral("action")), QStringLiteral("session-accept"));
        QVERIFY(accept.contains(QStringLiteral("setup='active'")));
        QVERIFY(accept.contains(QStringLiteral("name='kitsi001-a0'")));
        // The codec name must go back in the offer's own spelling.
        QVERIFY(accept.contains(QStringLiteral("name='opus'")));
        QVERIFY(!accept.contains(QStringLiteral("name='OPUS'")));

        session.stop();
    }

    void reportsWhenTheOfferIsUnreadable()
    {
        MediaSession session;
        QSignalSpy failures(&session, &MediaSession::errorOccurred);

        QVERIFY(!session.start(QStringLiteral("this is not sdp"), nullptr, 111));
        QCOMPARE(failures.count(), 1);
    }
};

QTEST_GUILESS_MAIN(MediaSessionTest)
#include "mediasessiontest.moc"
