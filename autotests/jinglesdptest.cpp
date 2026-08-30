// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QDomDocument>
#include <QFile>
#include <QTest>

#include "sdp/jinglesdp.h"

/*
 * These run against a session offer captured from a real Jitsi deployment, so a
 * change in the translation that would break a call fails here first.
 */
class JingleSdpTest : public QObject
{
    Q_OBJECT

private:
    static QDomElement loadOffer()
    {
        QFile file(QFINDTESTDATA("data/session-initiate-opensuse.xml"));
        if (!file.open(QIODevice::ReadOnly)) {
            return QDomElement();
        }

        QDomDocument document;
        if (!document.setContent(&file, QDomDocument::ParseOption::UseNamespaceProcessing)) {
            return QDomElement();
        }
        return document.documentElement();
    }

private Q_SLOTS:
    void readsSessionMetadata()
    {
        QString error;
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer(), &error);

        QVERIFY2(offer.isValid(), qPrintable(error));
        QCOMPARE(offer.sid, QStringLiteral("8m7kd2rsu46aq"));
        QCOMPARE(offer.initiator, QStringLiteral("focus@auth.meet.opensuse.org/focus"));
        QCOMPARE(offer.mids, QStringList({ QStringLiteral("audio"), QStringLiteral("video") }));
        QCOMPARE(offer.bridgeSessionId, QStringLiteral("e89143dc-4de1-42ce-8c1f-926eaefc1154"));
    }

    void extractsTheBridgeChannelUrl()
    {
        // Without this the client gets no dominant speaker and cannot ask for video.
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());
        QVERIFY(offer.colibriWebSocketUrl.startsWith(QStringLiteral("wss://meet.opensuse.org")));
        QVERIFY(offer.colibriWebSocketUrl.contains(QStringLiteral("/colibri-ws/")));
    }

    void producesBundledSdpWithBothMedia()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());
        const QString sdp = offer.sdp;

        QVERIFY(sdp.startsWith(QStringLiteral("v=0\r\n")));
        QVERIFY(sdp.contains(QStringLiteral("a=group:BUNDLE audio video")));
        QVERIFY(sdp.contains(QStringLiteral("a=mid:audio")));
        QVERIFY(sdp.contains(QStringLiteral("a=mid:video")));
        QCOMPARE(sdp.count(QStringLiteral("m=audio ")), 1);
        QCOMPARE(sdp.count(QStringLiteral("m=video ")), 1);
        // Every line has to be CRLF terminated or webrtcbin rejects the description.
        QVERIFY(!sdp.contains(QRegularExpression(QStringLiteral("[^\r]\n"))));
    }

    void mapsCodecsAndFeedback()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());
        const QString sdp = offer.sdp;

        QVERIFY(sdp.contains(QStringLiteral("a=rtpmap:111 opus/48000/2")));
        QVERIFY(sdp.contains(QStringLiteral("a=fmtp:111 minptime=10;useinbandfec=1")));
        QVERIFY(sdp.contains(QStringLiteral("a=rtcp-fb:111 transport-cc")));
        QVERIFY(sdp.contains(QStringLiteral("a=rtpmap:100 VP8/90000")));
        QVERIFY(sdp.contains(QStringLiteral("a=rtcp-fb:100 ccm fir")));
        QVERIFY(sdp.contains(QStringLiteral("a=rtcp-fb:100 nack pli")));
    }

    void mapsTransportAndDtls()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());
        const QString sdp = offer.sdp;

        QVERIFY(sdp.contains(QStringLiteral("a=ice-ufrag:f5aon1k17o6hhr")));
        QVERIFY(sdp.contains(QStringLiteral("a=fingerprint:sha-256 ")));
        QVERIFY(sdp.contains(QStringLiteral("a=setup:actpass")));
        QVERIFY(sdp.contains(QStringLiteral("a=rtcp-mux")));
        QVERIFY(sdp.contains(QStringLiteral("a=candidate:")));
        QVERIFY(sdp.contains(QStringLiteral(" typ host")));
    }

    void mapsHeaderExtensions()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());
        // Transport wide congestion control feedback depends on this extension.
        QVERIFY(offer.sdp.contains(QStringLiteral("a=extmap:5 http://www.ietf.org/id/"
                                                  "draft-holmer-rmcat-transport-wide-cc-extensions-01")));
        QVERIFY(offer.sdp.contains(QStringLiteral("a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level")));
        QVERIFY(offer.sdp.contains(QStringLiteral("a=extmap-allow-mixed")));
    }

    void attributesSourcesToTheirOwners()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());

        // A participant camera stream.
        const JingleSdp::SourceOwner camera = offer.sources.value(3534441036u);
        QCOMPARE(camera.endpointId, QStringLiteral("9a461b1c"));
        QCOMPARE(camera.sourceName, QStringLiteral("9a461b1c-v0"));
        QCOMPARE(camera.videoType, QStringLiteral("camera"));

        // A participant audio stream.
        QCOMPARE(offer.sources.value(717458583u).endpointId, QStringLiteral("9a461b1c"));

        // The retransmission pairs have to survive as ssrc-group lines.
        QVERIFY(offer.sdp.contains(QStringLiteral("a=ssrc-group:FID 3534441036 3370750116")));
    }

    void rejectsSomethingThatIsNotJingle()
    {
        QDomDocument document;
        document.setContent(
            QStringLiteral("<hello xmlns='urn:example'/>"), QDomDocument::ParseOption::UseNamespaceProcessing);

        QString error;
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(document.documentElement(), &error);
        QVERIFY(!offer.isValid());
        QVERIFY(!error.isEmpty());
    }

    void buildsAnAcceptThatAnswersAsTheDtlsClient()
    {
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(loadOffer());

        const QString answer = QStringLiteral("v=0\r\no=- 1 2 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
                                              "a=group:BUNDLE audio video\r\n"
                                              "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\n"
                                              "a=mid:audio\r\na=ice-ufrag:abcd\r\na=ice-pwd:secretpassword\r\n"
                                              "a=fingerprint:sha-256 11:22:33\r\na=setup:actpass\r\na=rtcp-mux\r\n"
                                              "a=rtpmap:111 opus/48000/2\r\na=fmtp:111 minptime=10;useinbandfec=1\r\n"
                                              "a=rtcp-fb:111 transport-cc\r\na=extmap:5 http://example/tcc\r\n"
                                              "a=candidate:1 1 UDP 2130706431 192.0.2.1 40000 typ host\r\n"
                                              "m=video 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 0.0.0.0\r\n"
                                              "a=mid:video\r\na=rtcp-mux\r\na=rtpmap:100 VP8/90000\r\n");

        JingleSdp::LocalSource audio;
        audio.ssrc = 111222333;
        audio.name = QStringLiteral("abcd1234-a0");
        audio.mediaType = QStringLiteral("audio");
        audio.cname = QStringLiteral("kitsi-cname");
        audio.msid = QStringLiteral("kitsi-audio kitsi-audio-track");

        JingleSdp::LocalSource video;
        video.ssrc = 444555666;
        video.rtxSsrc = 777888999;
        video.name = QStringLiteral("abcd1234-v0");
        video.mediaType = QStringLiteral("video");

        QString error;
        const QString accept = JingleSdp::acceptFromSdp(answer, offer, { audio, video }, &error);
        QVERIFY2(!accept.isEmpty(), qPrintable(error));

        // It has to be well formed before anything else matters.
        QDomDocument document;
        const auto parsed = document.setContent(accept, QDomDocument::ParseOption::UseNamespaceProcessing);
        QVERIFY2(parsed, qPrintable(parsed.errorMessage));

        const QDomElement root = document.documentElement();
        QCOMPARE(root.tagName(), QStringLiteral("jingle"));
        QCOMPARE(root.attribute(QStringLiteral("action")), QStringLiteral("session-accept"));
        QCOMPARE(root.attribute(QStringLiteral("sid")), offer.sid);

        // Never actpass on the answer, we are always the client.
        QVERIFY(accept.contains(QStringLiteral("setup='active'")));
        QVERIFY(!accept.contains(QStringLiteral("setup='actpass'")));

        QVERIFY(accept.contains(QStringLiteral("semantics='BUNDLE'")));
        QVERIFY(accept.contains(QStringLiteral("<payload-type id='111' name='opus' clockrate='48000' channels='2'>")));
        QVERIFY(accept.contains(QStringLiteral("<parameter name='useinbandfec' value='1'/>")));
        QVERIFY(accept.contains(QStringLiteral("name='abcd1234-a0'")));
        QVERIFY(accept.contains(QStringLiteral("ip='192.0.2.1'")));
        QVERIFY(accept.contains(QStringLiteral("protocol='udp'")));
        // The retransmission stream has to be paired with its main stream.
        QVERIFY(accept.contains(QStringLiteral("semantics='FID'")));
        QVERIFY(accept.contains(QStringLiteral("ssrc='777888999'")));
        // The bridge session id must be echoed back.
        QVERIFY(accept.contains(offer.bridgeSessionId));
    }

    void readsBackTheStreamsWebrtcbinWillSend()
    {
        // An answer as webrtcbin writes it, with the retransmission pairing that
        // tells the two video SSRCs apart.
        const QString answer = QStringLiteral("v=0\r\n"
                                              "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
                                              "a=mid:audio\r\n"
                                              "a=ssrc:1111 cname:kitsicname\r\n"
                                              "a=ssrc:1111 msid:kitsi-audio kitsi-audio-0\r\n"
                                              "m=video 9 UDP/TLS/RTP/SAVPF 100 96\r\n"
                                              "a=mid:video\r\n"
                                              "a=ssrc-group:FID 2222 3333\r\n"
                                              "a=ssrc:2222 cname:kitsicname\r\n"
                                              "a=ssrc:3333 cname:kitsicname\r\n");

        const JingleSdp::LocalSource audio = JingleSdp::localSourceFromAnswer(answer, QStringLiteral("audio"));
        QCOMPARE(audio.ssrc, 1111u);
        QCOMPARE(audio.rtxSsrc, 0u);
        QCOMPARE(audio.cname, QStringLiteral("kitsicname"));
        QCOMPARE(audio.msid, QStringLiteral("kitsi-audio kitsi-audio-0"));

        const JingleSdp::LocalSource video = JingleSdp::localSourceFromAnswer(answer, QStringLiteral("video"));
        // The pairing names the main stream first, and the second SSRC is the
        // retransmission of it rather than a second camera.
        QCOMPARE(video.ssrc, 2222u);
        QCOMPARE(video.rtxSsrc, 3333u);
        QCOMPARE(video.cname, QStringLiteral("kitsicname"));
    }

    void readsTrickledCandidatesBackOutOfATransportInfo()
    {
        const QString stanza
            = QStringLiteral("<jingle xmlns='urn:xmpp:jingle:1' action='transport-info' sid='abc'>"
                             "<content xmlns='urn:xmpp:jingle:1' name='video'>"
                             "<transport xmlns='urn:xmpp:jingle:transports:ice-udp:1' ufrag='u' pwd='p'>"
                             "<candidate foundation='1' component='1' protocol='udp' priority='2130706431' "
                             "ip='192.0.2.9' port='10000' type='host' generation='0'/>"
                             "</transport></content></jingle>");

        QDomDocument document;
        QVERIFY(document.setContent(stanza, QDomDocument::ParseOption::UseNamespaceProcessing));

        const QStringList mids = { QStringLiteral("audio"), QStringLiteral("video") };
        const auto candidates = JingleSdp::candidatesFromTransportInfo(document.documentElement(), mids);

        QCOMPARE(candidates.size(), 1);
        // webrtcbin wants the media section as an index, not as the name Jingle uses.
        QCOMPARE(candidates.constFirst().first, 1);
        // It also wants the attribute value on its own, without the SDP a= prefix.
        QVERIFY(!candidates.constFirst().second.startsWith(QStringLiteral("a=")));
        QVERIFY(candidates.constFirst().second.contains(QStringLiteral("192.0.2.9")));
        QVERIFY(candidates.constFirst().second.contains(QStringLiteral("typ host")));
    }

    void ignoresCandidatesForContentTheOfferNeverMentioned()
    {
        const QString stanza
            = QStringLiteral("<jingle xmlns='urn:xmpp:jingle:1' action='transport-info' sid='abc'>"
                             "<content xmlns='urn:xmpp:jingle:1' name='data'>"
                             "<transport xmlns='urn:xmpp:jingle:transports:ice-udp:1' ufrag='u' pwd='p'>"
                             "<candidate foundation='1' component='1' protocol='udp' priority='1' "
                             "ip='192.0.2.9' port='10000' type='host'/>"
                             "</transport></content></jingle>");

        QDomDocument document;
        QVERIFY(document.setContent(stanza, QDomDocument::ParseOption::UseNamespaceProcessing));

        // There is no index to give webrtcbin for a section it never offered, and
        // guessing one would attach the candidate to the wrong stream.
        QVERIFY(
            JingleSdp::candidatesFromTransportInfo(document.documentElement(), { QStringLiteral("audio") }).isEmpty());
    }

    void foldsALaterStreamIntoTheOfferWeHold()
    {
        // A participant who turns their camera on after we joined is described by a
        // source-add rather than in the session-initiate, which is exactly the case
        // that used to leave their picture negotiated for nobody.
        const QString sdp = QStringLiteral("v=0\r\n"
                                           "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:audio\r\n"
                                           "m=video 9 UDP/TLS/RTP/SAVPF 100\r\na=mid:video\r\n");

        const QString stanza
            = QStringLiteral("<jingle xmlns='urn:xmpp:jingle:1' action='source-add' sid='abc'>"
                             "<content name='video'>"
                             "<description media='video' xmlns='urn:xmpp:jingle:apps:rtp:1'>"
                             "<source name='abcd-v0' ssrc='828787650' xmlns='urn:xmpp:jingle:apps:rtp:ssma:0'>"
                             "<parameter name='msid' value='abcd-video-0 track-0'/></source>"
                             "<source name='abcd-v0' ssrc='3303460116' xmlns='urn:xmpp:jingle:apps:rtp:ssma:0'>"
                             "<parameter name='msid' value='abcd-video-0 track-0'/></source>"
                             "<ssrc-group semantics='FID' xmlns='urn:xmpp:jingle:apps:rtp:ssma:0'>"
                             "<source ssrc='828787650'/><source ssrc='3303460116'/>"
                             "</ssrc-group></description></content></jingle>");

        QDomDocument document;
        QVERIFY(document.setContent(stanza, QDomDocument::ParseOption::UseNamespaceProcessing));

        QString error;
        const QString updated = JingleSdp::withUpdatedSources(sdp, document.documentElement(), true, &error);
        QVERIFY2(!updated.isEmpty(), qPrintable(error));

        QVERIFY(updated.contains(QStringLiteral("a=ssrc:828787650 msid:abcd-video-0 track-0")));
        QVERIFY(updated.contains(QStringLiteral("a=ssrc-group:FID 828787650 3303460116")));

        // The streams belong to the video section, and nothing may land in audio.
        const QList<JingleSdp::MediaSection> sections = JingleSdp::parseSdp(updated);
        QCOMPARE(sections.size(), 2);
        for (const JingleSdp::MediaSection &section : sections) {
            const bool mentionsTheStream = section.attributes.filter(QStringLiteral("828787650")).size() > 0;
            QCOMPARE(mentionsTheStream, section.mid == QLatin1String("video"));
        }
    }

    void takesAStreamBackOutAgain()
    {
        const QString sdp = QStringLiteral("v=0\r\n"
                                           "m=video 9 UDP/TLS/RTP/SAVPF 100\r\na=mid:video\r\n"
                                           "a=ssrc-group:FID 111 222\r\n"
                                           "a=ssrc:111 msid:gone track\r\n"
                                           "a=ssrc:222 msid:gone track\r\n"
                                           "a=ssrc:333 msid:staying track\r\n");

        const QString stanza = QStringLiteral("<jingle xmlns='urn:xmpp:jingle:1' action='source-remove' sid='abc'>"
                                              "<content name='video'>"
                                              "<description media='video' xmlns='urn:xmpp:jingle:apps:rtp:1'>"
                                              "<source ssrc='111' xmlns='urn:xmpp:jingle:apps:rtp:ssma:0'/>"
                                              "<source ssrc='222' xmlns='urn:xmpp:jingle:apps:rtp:ssma:0'/>"
                                              "</description></content></jingle>");

        QDomDocument document;
        QVERIFY(document.setContent(stanza, QDomDocument::ParseOption::UseNamespaceProcessing));

        const QString updated = JingleSdp::withUpdatedSources(sdp, document.documentElement(), false);
        QVERIFY(!updated.isEmpty());

        // The departing streams go, including the pairing that named them, and
        // everyone still in the call stays.
        QVERIFY(!updated.contains(QStringLiteral("a=ssrc:111 ")));
        QVERIFY(!updated.contains(QStringLiteral("a=ssrc:222 ")));
        QVERIFY(!updated.contains(QStringLiteral("a=ssrc-group:FID")));
        QVERIFY(updated.contains(QStringLiteral("a=ssrc:333 msid:staying track")));
    }

    void inheritsSessionLevelIceCredentials()
    {
        // Some answers put ice-ufrag once at session level instead of per section.
        const QString sdp = QStringLiteral("v=0\r\na=ice-ufrag:shared\r\na=ice-pwd:sharedpass\r\n"
                                           "a=fingerprint:sha-256 aa:bb\r\n"
                                           "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:audio\r\n");
        const QList<JingleSdp::MediaSection> sections = JingleSdp::parseSdp(sdp);
        QCOMPARE(sections.size(), 1);
        QCOMPARE(sections.constFirst().ufrag, QStringLiteral("shared"));
        QCOMPARE(sections.constFirst().pwd, QStringLiteral("sharedpass"));
        QCOMPARE(sections.constFirst().fingerprintHash, QStringLiteral("sha-256"));
    }
};

QTEST_GUILESS_MAIN(JingleSdpTest)
#include "jinglesdptest.moc"
