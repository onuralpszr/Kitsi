// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDomElement>
#include <QHash>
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
 * Builds the session-accept body from webrtcbin's answer.
 *
 * We are always the responder, so the DTLS role is forced to active regardless of
 * what the local description happens to say.
 */
QString acceptFromSdp(
    const QString &answerSdp, const Offer &offer, const QList<LocalSource> &localSources, QString *error = nullptr);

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
