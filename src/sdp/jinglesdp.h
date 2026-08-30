// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDomElement>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

/**
 * Translation between Jitsi's Jingle stanzas and the SDP that webrtcbin speaks.
 *
 * The Jingle RTP extensions map almost one to one onto SDP attributes, so this is
 * mechanical rather than clever. Keeping it in one place, with the real captured
 * offer as a fixture, is what stops it from becoming the usual pile of guesses.
 */
namespace JingleSdp {

/** Who a stream belongs to, learned from the ssrc-info elements in the offer. */
struct SourceOwner
{
    QString endpointId;
    QString sourceName;
    QString videoType;
};

/** The parts of a session-initiate the rest of the client needs. */
struct Offer
{
    QString sid;
    QString initiator;
    QString bridgeSessionId;
    /** The URL of the Colibri bridge channel, carried inside the transport. */
    QString colibriWebSocketUrl;
    QStringList mids;
    /** SDP suitable for handing to webrtcbin as the remote description. */
    QString sdp;
    /** Maps each SSRC to the participant that owns it. */
    QHash<quint32, SourceOwner> sources;
    /**
     * The codec name the offer used for each payload number.
     *
     * GStreamer spells encoding names in upper case while Jitsi uses lower case.
     * SDP treats them as case insensitive, but the accept is safer echoing back
     * exactly what was offered.
     */
    QHash<QString, QString> payloadNames;

    bool isValid() const { return !sdp.isEmpty(); }
};

/** Reads a session-initiate and produces the equivalent SDP offer. */
Offer offerFromJingle(const QDomElement &jingle, QString *error = nullptr);

/** Describes the streams we intend to send, for the session-accept. */
struct LocalSource
{
    quint32 ssrc = 0;
    quint32 rtxSsrc = 0;
    QString name;
    QString mediaType;
    QString msid;
    QString cname;
};

/**
 * Reads back the stream webrtcbin decided to send for @p mediaType.
 *
 * The SSRC, its retransmission partner and the cname are all chosen by webrtcbin
 * while it builds the answer, and Jitsi wants them repeated to it in the accept.
 * The source name is left blank, since only the conference knows the endpoint id
 * it belongs to.
 */
LocalSource localSourceFromAnswer(const QString &answerSdp, const QString &mediaType);

/**
 * Builds the session-accept body from webrtcbin's answer.
 *
 * We are always the responder, so the DTLS role is forced to active regardless of
 * what the local description happens to say.
 */
QString acceptFromSdp(
    const QString &answerSdp, const Offer &offer, const QList<LocalSource> &localSources, QString *error = nullptr);

/**
 * Folds a source-add or source-remove into an offer we already hold.
 *
 * Participants who turn a camera on after we joined are not described in the
 * session-initiate: the focus sends their streams afterwards as a delta. Applying
 * it to the offer and handing that back to webrtcbin is what makes their picture
 * arrive; ignoring it means their video is negotiated for nobody.
 *
 * Returns the updated SDP, or an empty string when there was nothing to change.
 */
QString withUpdatedSources(const QString &sdp, const QDomElement &jingle, bool adding, QString *error = nullptr);

/** The sources a Jingle stanza describes, so the bridge can be told what we want. */
QHash<quint32, SourceOwner> sourcesFromJingle(const QDomElement &jingle);

/**
 * Reads the candidates the focus trickled to us out of a transport-info.
 *
 * Each is paired with the index of the media section it belongs to, which is what
 * webrtcbin wants rather than the content name Jingle uses. @p mids is the offer's
 * content order, so a name can be turned back into an index.
 */
QList<QPair<int, QString>> candidatesFromTransportInfo(const QDomElement &jingle, const QStringList &mids);

/**
 * Builds a transport-info stanza for one trickled candidate.
 *
 * webrtcbin reports candidates as they are found rather than all at once, and the
 * focus expects each one to arrive in its own stanza.
 */
QString transportInfoFromCandidate(
    const QString &sid, const QString &mid, const QString &ufrag, const QString &pwd, const QString &candidate);

/** The payload number the offer used for a codec, or -1 when it is absent. */
int payloadTypeFor(const Offer &offer, const QString &codecName);

/** Parsed form of one SDP media section, exposed for testing. */
struct MediaSection
{
    QString mid;
    QString type;
    QStringList payloadTypes;
    QString ufrag;
    QString pwd;
    QString fingerprintHash;
    QString fingerprint;
    QString setup;
    QStringList attributes;
};

/** Splits an SDP into its media sections. */
QList<MediaSection> parseSdp(const QString &sdp);

}
