// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "jinglesdp.h"

#include <QRegularExpression>
#include <QStringBuilder>

namespace {
constexpr auto JingleNs = "urn:xmpp:jingle:1";
constexpr auto RtpNs = "urn:xmpp:jingle:apps:rtp:1";
constexpr auto RtcpFbNs = "urn:xmpp:jingle:apps:rtp:rtcp-fb:0";
constexpr auto HdrExtNs = "urn:xmpp:jingle:apps:rtp:rtp-hdrext:0";
constexpr auto SsmaNs = "urn:xmpp:jingle:apps:rtp:ssma:0";
constexpr auto IceNs = "urn:xmpp:jingle:transports:ice-udp:1";
constexpr auto DtlsNs = "urn:xmpp:jingle:apps:dtls:0";
constexpr auto GroupingNs = "urn:xmpp:jingle:apps:grouping:0";
constexpr auto ColibriNs = "http://jitsi.org/protocol/colibri";
constexpr auto JitMeetNs = "http://jitsi.org/jitmeet";
constexpr auto FocusNs = "http://jitsi.org/protocol/focus";

QList<QDomElement> childrenNamed(const QDomElement &parent, const char *tag)
{
    QList<QDomElement> result;
    for (QDomElement child = parent.firstChildElement(QLatin1String(tag)); !child.isNull();
        child = child.nextSiblingElement(QLatin1String(tag))) {
        result.append(child);
    }
    return result;
}

/** Turns the Jingle senders attribute into an SDP direction. */
QString directionFor(const QString &senders)
{
    if (senders == QLatin1String("none")) {
        return QStringLiteral("inactive");
    }
    if (senders == QLatin1String("initiator")) {
        return QStringLiteral("sendonly");
    }
    if (senders == QLatin1String("responder")) {
        return QStringLiteral("recvonly");
    }
    return QStringLiteral("sendrecv");
}

QString candidateLine(const QDomElement &candidate)
{
    QString line
        = QStringLiteral("a=candidate:%1 %2 %3 %4 %5 %6 typ %7")
              .arg(candidate.attribute(QStringLiteral("foundation")), candidate.attribute(QStringLiteral("component")),
                  candidate.attribute(QStringLiteral("protocol")), candidate.attribute(QStringLiteral("priority")),
                  candidate.attribute(QStringLiteral("ip")), candidate.attribute(QStringLiteral("port")),
                  candidate.attribute(QStringLiteral("type")));

    const QString relAddr = candidate.attribute(QStringLiteral("rel-addr"));
    const QString relPort = candidate.attribute(QStringLiteral("rel-port"));
    if (!relAddr.isEmpty() && !relPort.isEmpty()) {
        line += QStringLiteral(" raddr %1 rport %2").arg(relAddr, relPort);
    }

    const QString tcpType = candidate.attribute(QStringLiteral("tcptype"));
    if (!tcpType.isEmpty()) {
        line += QStringLiteral(" tcptype ") % tcpType;
    }

    const QString generation = candidate.attribute(QStringLiteral("generation"));
    if (!generation.isEmpty()) {
        line += QStringLiteral(" generation ") % generation;
    }

    return line;
}

/** Collects the fmtp parameters of a payload type into one SDP value. */
QString fmtpFor(const QDomElement &payload)
{
    QStringList parts;
    for (const QDomElement &parameter : childrenNamed(payload, "parameter")) {
        const QString name = parameter.attribute(QStringLiteral("name"));
        const QString value = parameter.attribute(QStringLiteral("value"));
        if (name.isEmpty()) {
            parts.append(value);
        } else {
            parts.append(name % QLatin1Char('=') % value);
        }
    }
    return parts.join(QLatin1Char(';'));
}

}

namespace JingleSdp {

Offer offerFromJingle(const QDomElement &jingle, QString *error)
{
    Offer offer;

    const auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return Offer();
    };

    if (jingle.isNull() || jingle.namespaceURI() != QLatin1String(JingleNs)) {
        return fail(QStringLiteral("This is not a Jingle element"));
    }

    offer.sid = jingle.attribute(QStringLiteral("sid"));
    offer.initiator = jingle.attribute(QStringLiteral("initiator"));

    for (const QDomElement &child : childrenNamed(jingle, "bridge-session")) {
        if (child.namespaceURI() == QLatin1String(FocusNs)) {
            offer.bridgeSessionId = child.attribute(QStringLiteral("id"));
        }
    }

    // The BUNDLE group tells us the media order the far side expects.
    QStringList bundleMids;
    for (const QDomElement &group : childrenNamed(jingle, "group")) {
        if (group.namespaceURI() != QLatin1String(GroupingNs)
            || group.attribute(QStringLiteral("semantics")) != QLatin1String("BUNDLE")) {
            continue;
        }
        for (const QDomElement &content : childrenNamed(group, "content")) {
            bundleMids.append(content.attribute(QStringLiteral("name")));
        }
    }

    const QList<QDomElement> contents = childrenNamed(jingle, "content");
    if (contents.isEmpty()) {
        return fail(QStringLiteral("The offer carries no media"));
    }

    QStringList media;

    for (const QDomElement &content : contents) {
        const QString mid = content.attribute(QStringLiteral("name"));
        const QDomElement description = content.firstChildElement(QStringLiteral("description"));
        const QDomElement transport = content.firstChildElement(QStringLiteral("transport"));

        if (description.isNull() || description.namespaceURI() != QLatin1String(RtpNs)) {
            return fail(QStringLiteral("Content %1 has no RTP description").arg(mid));
        }
        if (transport.isNull() || transport.namespaceURI() != QLatin1String(IceNs)) {
            return fail(QStringLiteral("Content %1 has no ICE transport").arg(mid));
        }

        offer.mids.append(mid);

        const QString mediaType = description.attribute(QStringLiteral("media"));

        const QList<QDomElement> payloads = childrenNamed(description, "payload-type");
        QStringList payloadIds;
        for (const QDomElement &payload : payloads) {
            const QString id = payload.attribute(QStringLiteral("id"));
            payloadIds.append(id);
            offer.payloadNames.insert(id, payload.attribute(QStringLiteral("name")));
        }

        QStringList lines;
        lines << QStringLiteral("m=%1 9 UDP/TLS/RTP/SAVPF %2").arg(mediaType, payloadIds.join(QLatin1Char(' ')));
        lines << QStringLiteral("c=IN IP4 0.0.0.0");
        lines << QStringLiteral("a=rtcp:9 IN IP4 0.0.0.0");
        lines << QStringLiteral("a=mid:") % mid;

        const QString ufrag = transport.attribute(QStringLiteral("ufrag"));
        const QString pwd = transport.attribute(QStringLiteral("pwd"));
        if (!ufrag.isEmpty()) {
            lines << QStringLiteral("a=ice-ufrag:") % ufrag;
        }
        if (!pwd.isEmpty()) {
            lines << QStringLiteral("a=ice-pwd:") % pwd;
        }
        lines << QStringLiteral("a=ice-options:trickle");

        const QDomElement fingerprint = transport.firstChildElement(QStringLiteral("fingerprint"));
        if (!fingerprint.isNull() && fingerprint.namespaceURI() == QLatin1String(DtlsNs)) {
            lines << QStringLiteral("a=fingerprint:%1 %2")
                         .arg(fingerprint.attribute(QStringLiteral("hash")), fingerprint.text().trimmed());
            const QString setup = fingerprint.attribute(QStringLiteral("setup"));
            lines << QStringLiteral("a=setup:") % (setup.isEmpty() ? QStringLiteral("actpass") : setup);
        }

        lines << QStringLiteral("a=") % directionFor(content.attribute(QStringLiteral("senders")));

        if (!description.firstChildElement(QStringLiteral("rtcp-mux")).isNull()
            || !transport.firstChildElement(QStringLiteral("rtcp-mux")).isNull()) {
            lines << QStringLiteral("a=rtcp-mux");
        }

        for (const QDomElement &payload : payloads) {
            const QString id = payload.attribute(QStringLiteral("id"));
            const QString name = payload.attribute(QStringLiteral("name"));
            const QString clockrate = payload.attribute(QStringLiteral("clockrate"));
            const QString channels = payload.attribute(QStringLiteral("channels"));

            QString rtpmap = QStringLiteral("a=rtpmap:%1 %2/%3").arg(id, name, clockrate);
            if (!channels.isEmpty() && channels != QLatin1String("1")) {
                rtpmap += QLatin1Char('/') % channels;
            }
            lines << rtpmap;

            const QString fmtp = fmtpFor(payload);
            if (!fmtp.isEmpty()) {
                lines << QStringLiteral("a=fmtp:%1 %2").arg(id, fmtp);
            }

            for (const QDomElement &feedback : childrenNamed(payload, "rtcp-fb")) {
                if (feedback.namespaceURI() != QLatin1String(RtcpFbNs)) {
                    continue;
                }
                QString line = QStringLiteral("a=rtcp-fb:%1 %2").arg(id, feedback.attribute(QStringLiteral("type")));
                const QString subtype = feedback.attribute(QStringLiteral("subtype"));
                if (!subtype.isEmpty()) {
                    line += QLatin1Char(' ') % subtype;
                }
                lines << line;
            }
        }

        for (const QDomElement &hdrext : childrenNamed(description, "rtp-hdrext")) {
            if (hdrext.namespaceURI() != QLatin1String(HdrExtNs)) {
                continue;
            }
            lines << QStringLiteral("a=extmap:%1 %2")
                         .arg(hdrext.attribute(QStringLiteral("id")), hdrext.attribute(QStringLiteral("uri")));
        }

        if (!description.firstChildElement(QStringLiteral("extmap-allow-mixed")).isNull()) {
            lines << QStringLiteral("a=extmap-allow-mixed");
        }

        // Retransmission pairs have to be declared before the ssrc lines they refer to.
        for (const QDomElement &group : childrenNamed(description, "ssrc-group")) {
            if (group.namespaceURI() != QLatin1String(SsmaNs)) {
                continue;
            }
            QStringList ssrcs;
            for (const QDomElement &source : childrenNamed(group, "source")) {
                ssrcs.append(source.attribute(QStringLiteral("ssrc")));
            }
            if (ssrcs.isEmpty()) {
                continue;
            }
            lines << QStringLiteral("a=ssrc-group:%1 %2")
                         .arg(group.attribute(QStringLiteral("semantics")), ssrcs.join(QLatin1Char(' ')));
        }

        for (const QDomElement &source : childrenNamed(description, "source")) {
            if (source.namespaceURI() != QLatin1String(SsmaNs)) {
                continue;
            }

            bool ok = false;
            const quint32 ssrc = source.attribute(QStringLiteral("ssrc")).toUInt(&ok);
            if (!ok) {
                continue;
            }

            SourceOwner owner;
            owner.sourceName = source.attribute(QStringLiteral("name"));
            owner.videoType = source.attribute(QStringLiteral("videoType"));
            const QDomElement info = source.firstChildElement(QStringLiteral("ssrc-info"));
            if (!info.isNull() && info.namespaceURI() == QLatin1String(JitMeetNs)) {
                owner.endpointId = info.attribute(QStringLiteral("owner"));
            }
            offer.sources.insert(ssrc, owner);

            bool hasCname = false;
            for (const QDomElement &parameter : childrenNamed(source, "parameter")) {
                const QString name = parameter.attribute(QStringLiteral("name"));
                const QString value = parameter.attribute(QStringLiteral("value"));
                if (name.isEmpty()) {
                    continue;
                }
                hasCname = hasCname || name == QLatin1String("cname");
                lines << QStringLiteral("a=ssrc:%1 %2:%3").arg(QString::number(ssrc), name, value);
            }

            // Jitsi describes other people's streams with an msid and nothing else,
            // but the canonical name is what binds an SSRC to a stream everywhere
            // else in WebRTC, and without one webrtcbin accepts the packets and then
            // has nowhere to put them. One derived from the owner is stable and
            // unique, which is all it has to be.
            if (!hasCname) {
                const QString cname = owner.endpointId.isEmpty()
                    ? (owner.sourceName.isEmpty() ? QString::number(ssrc) : owner.sourceName)
                    : owner.endpointId;
                lines << QStringLiteral("a=ssrc:%1 cname:%2").arg(QString::number(ssrc), cname);
            }
        }

        for (const QDomElement &candidate : childrenNamed(transport, "candidate")) {
            lines << candidateLine(candidate);
        }

        // The bridge channel URL rides along in the transport rather than in SDP.
        const QDomElement webSocket = transport.firstChildElement(QStringLiteral("web-socket"));
        if (!webSocket.isNull() && webSocket.namespaceURI() == QLatin1String(ColibriNs)
            && offer.colibriWebSocketUrl.isEmpty()) {
            offer.colibriWebSocketUrl = webSocket.attribute(QStringLiteral("url"));
        }

        media << lines.join(QStringLiteral("\r\n"));
    }

    if (bundleMids.isEmpty()) {
        bundleMids = offer.mids;
    }

    QStringList session;
    session << QStringLiteral("v=0");
    session << QStringLiteral("o=- %1 1 IN IP4 0.0.0.0").arg(offer.sid.isEmpty() ? QStringLiteral("0") : offer.sid);
    session << QStringLiteral("s=-");
    session << QStringLiteral("t=0 0");
    session << QStringLiteral("a=group:BUNDLE ") % bundleMids.join(QLatin1Char(' '));
    session << QStringLiteral("a=msid-semantic: WMS *");

    offer.sdp = session.join(QStringLiteral("\r\n")) % QStringLiteral("\r\n") % media.join(QStringLiteral("\r\n"))
        % QStringLiteral("\r\n");

    return offer;
}

namespace {

QString xmlEscape(const QString &text)
{
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    out.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
    return out;
}

/** Rebuilds one candidate element from an SDP candidate line. */
QString candidateElement(const QString &line)
{
    // a=candidate:<foundation> <component> <protocol> <priority> <ip> <port> typ <type> ...
    // webrtcbin reports these without the leading a=, so accept either spelling.
    QString value = line.trimmed();
    if (value.startsWith(QLatin1String("a="))) {
        value = value.mid(2);
    }
    if (value.startsWith(QLatin1String("candidate:"))) {
        value = value.mid(10);
    }

    const QStringList parts = value.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() < 8) {
        return QString();
    }

    QString element
        = QStringLiteral("<candidate foundation='%1' component='%2' protocol='%3' priority='%4' "
                         "ip='%5' port='%6' type='%7' network='0' generation='0'")
              .arg(xmlEscape(parts.at(0)), xmlEscape(parts.at(1)), xmlEscape(parts.at(2).toLower()),
                  xmlEscape(parts.at(3)), xmlEscape(parts.at(4)), xmlEscape(parts.at(5)), xmlEscape(parts.at(7)));

    for (int i = 8; i + 1 < parts.size(); i += 2) {
        const QString key = parts.at(i);
        const QString value = parts.at(i + 1);
        if (key == QLatin1String("raddr")) {
            element += QStringLiteral(" rel-addr='%1'").arg(xmlEscape(value));
        } else if (key == QLatin1String("rport")) {
            element += QStringLiteral(" rel-port='%1'").arg(xmlEscape(value));
        } else if (key == QLatin1String("tcptype")) {
            element += QStringLiteral(" tcptype='%1'").arg(xmlEscape(value));
        }
    }

    element += QStringLiteral(" id='%1'/>").arg(xmlEscape(parts.at(0) % parts.at(5)));
    return element;
}

}

QString acceptFromSdp(
    const QString &answerSdp, const Offer &offer, const QList<LocalSource> &localSources, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return QString();
    };

    const QList<MediaSection> sections = parseSdp(answerSdp);
    if (sections.isEmpty()) {
        return fail(QStringLiteral("The answer contains no media sections"));
    }

    QStringList contents;
    QStringList bundleMids;

    for (const MediaSection &section : sections) {
        const QString mid = section.mid.isEmpty() ? section.type : section.mid;
        bundleMids.append(mid);

        // Group the per payload type attributes so each payload-type element can be
        // written with its parameters and feedback in one go.
        QHash<QString, QString> rtpmap;
        QHash<QString, QString> fmtp;
        QHash<QString, QStringList> feedback;
        QStringList hdrExts;
        QStringList candidates;
        bool rtcpMux = false;

        for (const QString &attribute : section.attributes) {
            if (attribute.startsWith(QLatin1String("a=rtpmap:"))) {
                const QString value = attribute.mid(9);
                const int space = value.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    rtpmap.insert(value.left(space), value.mid(space + 1));
                }
            } else if (attribute.startsWith(QLatin1String("a=fmtp:"))) {
                const QString value = attribute.mid(7);
                const int space = value.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    fmtp.insert(value.left(space), value.mid(space + 1));
                }
            } else if (attribute.startsWith(QLatin1String("a=rtcp-fb:"))) {
                const QString value = attribute.mid(10);
                const int space = value.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    feedback[value.left(space)].append(value.mid(space + 1));
                }
            } else if (attribute.startsWith(QLatin1String("a=extmap:"))) {
                const QString value = attribute.mid(9);
                const int space = value.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    QString id = value.left(space);
                    // Directional extmap ids look like 3/sendonly.
                    const int slash = id.indexOf(QLatin1Char('/'));
                    if (slash > 0) {
                        id = id.left(slash);
                    }
                    hdrExts.append(QStringLiteral("<rtp-hdrext xmlns='%1' id='%2' uri='%3' senders='both'/>")
                            .arg(QLatin1String(HdrExtNs), xmlEscape(id), xmlEscape(value.mid(space + 1))));
                }
            } else if (attribute.startsWith(QLatin1String("a=candidate:"))) {
                const QString element = candidateElement(attribute);
                if (!element.isEmpty()) {
                    candidates.append(element);
                }
            } else if (attribute == QLatin1String("a=rtcp-mux")) {
                rtcpMux = true;
            }
        }

        QString payloadElements;
        for (const QString &id : std::as_const(section.payloadTypes)) {
            const QString description = rtpmap.value(id);
            if (description.isEmpty()) {
                continue;
            }

            const QStringList descriptionParts = description.split(QLatin1Char('/'));
            // Echo the offer's spelling of the codec name where we know it.
            const QString codecName = offer.payloadNames.value(id, descriptionParts.value(0));
            payloadElements
                += QStringLiteral("<payload-type id='%1' name='%2'").arg(xmlEscape(id), xmlEscape(codecName));
            if (descriptionParts.size() > 1) {
                payloadElements += QStringLiteral(" clockrate='%1'").arg(xmlEscape(descriptionParts.at(1)));
            }
            if (descriptionParts.size() > 2) {
                payloadElements += QStringLiteral(" channels='%1'").arg(xmlEscape(descriptionParts.at(2)));
            }
            payloadElements += QLatin1Char('>');

            const QString parameters = fmtp.value(id);
            if (!parameters.isEmpty()) {
                const QStringList pairs = parameters.split(QLatin1Char(';'), Qt::SkipEmptyParts);
                for (const QString &pair : pairs) {
                    const int equals = pair.indexOf(QLatin1Char('='));
                    if (equals > 0) {
                        payloadElements += QStringLiteral("<parameter name='%1' value='%2'/>")
                                               .arg(xmlEscape(pair.left(equals).trimmed()),
                                                   xmlEscape(pair.mid(equals + 1).trimmed()));
                    }
                }
            }

            for (const QString &entry : feedback.value(id)) {
                const int space = entry.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    payloadElements += QStringLiteral("<rtcp-fb xmlns='%1' type='%2' subtype='%3'/>")
                                           .arg(QLatin1String(RtcpFbNs), xmlEscape(entry.left(space)),
                                               xmlEscape(entry.mid(space + 1)));
                } else {
                    payloadElements += QStringLiteral("<rtcp-fb xmlns='%1' type='%2'/>")
                                           .arg(QLatin1String(RtcpFbNs), xmlEscape(entry));
                }
            }

            payloadElements += QStringLiteral("</payload-type>");
        }

        QString sourceElements;
        for (const LocalSource &source : localSources) {
            if (source.mediaType != section.type || source.ssrc == 0) {
                continue;
            }

            const auto sourceElement = [&](quint32 ssrc) {
                QString element = QStringLiteral("<source xmlns='%1' ssrc='%2' name='%3'>")
                                      .arg(QLatin1String(SsmaNs), QString::number(ssrc), xmlEscape(source.name));
                if (!source.cname.isEmpty()) {
                    element += QStringLiteral("<parameter name='cname' value='%1'/>").arg(xmlEscape(source.cname));
                }
                if (!source.msid.isEmpty()) {
                    element += QStringLiteral("<parameter name='msid' value='%1'/>").arg(xmlEscape(source.msid));
                }
                element += QStringLiteral("</source>");
                return element;
            };

            sourceElements += sourceElement(source.ssrc);
            if (source.rtxSsrc != 0) {
                sourceElements += sourceElement(source.rtxSsrc);
                sourceElements
                    += QStringLiteral("<ssrc-group xmlns='%1' semantics='FID'>"
                                      "<source xmlns='%1' ssrc='%2'/><source xmlns='%1' ssrc='%3'/>"
                                      "</ssrc-group>")
                           .arg(QLatin1String(SsmaNs), QString::number(source.ssrc), QString::number(source.rtxSsrc));
            }
        }

        QString content = QStringLiteral("<content xmlns='%1' creator='initiator' name='%2' senders='both'>")
                              .arg(QLatin1String(JingleNs), xmlEscape(mid));
        content
            += QStringLiteral("<description xmlns='%1' media='%2'>").arg(QLatin1String(RtpNs), xmlEscape(section.type));
        content += payloadElements;
        content += hdrExts.join(QString());
        if (rtcpMux) {
            content += QStringLiteral("<rtcp-mux/>");
        }
        content += sourceElements;
        content += QStringLiteral("</description>");

        content += QStringLiteral("<transport xmlns='%1' ufrag='%2' pwd='%3'>")
                       .arg(QLatin1String(IceNs), xmlEscape(section.ufrag), xmlEscape(section.pwd));
        if (!section.fingerprint.isEmpty()) {
            // We are the responder, so we are always the DTLS client whatever the
            // local description says.
            content
                += QStringLiteral("<fingerprint xmlns='%1' hash='%2' setup='active'>%3</fingerprint>")
                       .arg(QLatin1String(DtlsNs), xmlEscape(section.fingerprintHash), xmlEscape(section.fingerprint));
        }
        if (rtcpMux) {
            content += QStringLiteral("<rtcp-mux/>");
        }
        content += candidates.join(QString());
        content += QStringLiteral("</transport></content>");

        contents.append(content);
    }

    QString group = QStringLiteral("<group xmlns='%1' semantics='BUNDLE'>").arg(QLatin1String(GroupingNs));
    for (const QString &mid : std::as_const(bundleMids)) {
        group += QStringLiteral("<content xmlns='%1' name='%2'/>").arg(QLatin1String(GroupingNs), xmlEscape(mid));
    }
    group += QStringLiteral("</group>");

    QString jingle = QStringLiteral("<jingle xmlns='%1' action='session-accept' sid='%2'")
                         .arg(QLatin1String(JingleNs), xmlEscape(offer.sid));
    if (!offer.initiator.isEmpty()) {
        jingle += QStringLiteral(" initiator='%1'").arg(xmlEscape(offer.initiator));
    }
    jingle += QLatin1Char('>');
    jingle += group;
    jingle += contents.join(QString());
    if (!offer.bridgeSessionId.isEmpty()) {
        jingle += QStringLiteral("<bridge-session xmlns='%1' id='%2'/>")
                      .arg(QLatin1String(FocusNs), xmlEscape(offer.bridgeSessionId));
    }
    jingle += QStringLiteral("</jingle>");

    return jingle;
}

QHash<quint32, SourceOwner> sourcesFromJingle(const QDomElement &jingle)
{
    QHash<quint32, SourceOwner> sources;

    for (const QDomElement &content : childrenNamed(jingle, "content")) {
        const QDomElement description = content.firstChildElement(QStringLiteral("description"));
        if (description.isNull()) {
            continue;
        }

        for (const QDomElement &source : childrenNamed(description, "source")) {
            if (source.namespaceURI() != QLatin1String(SsmaNs)) {
                continue;
            }

            bool ok = false;
            const quint32 ssrc = source.attribute(QStringLiteral("ssrc")).toUInt(&ok);
            if (!ok) {
                continue;
            }

            SourceOwner owner;
            owner.sourceName = source.attribute(QStringLiteral("name"));
            owner.videoType = source.attribute(QStringLiteral("videoType"));
            const QDomElement info = source.firstChildElement(QStringLiteral("ssrc-info"));
            if (!info.isNull() && info.namespaceURI() == QLatin1String(JitMeetNs)) {
                owner.endpointId = info.attribute(QStringLiteral("owner"));
            }
            sources.insert(ssrc, owner);
        }
    }

    return sources;
}

QString withUpdatedSources(const QString &sdp, const QDomElement &jingle, bool adding, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return QString();
    };

    if (jingle.isNull() || jingle.namespaceURI() != QLatin1String(JingleNs)) {
        return fail(QStringLiteral("This is not a Jingle element"));
    }

    // Collect what to add or take away, keyed by the media section it belongs to.
    QHash<QString, QStringList> additions;
    QHash<QString, QList<quint32>> removals;

    for (const QDomElement &content : childrenNamed(jingle, "content")) {
        const QString mid = content.attribute(QStringLiteral("name"));
        const QDomElement description = content.firstChildElement(QStringLiteral("description"));
        if (mid.isEmpty() || description.isNull()) {
            continue;
        }

        QStringList lines;

        // Retransmission pairings are declared before the streams they pair up.
        for (const QDomElement &group : childrenNamed(description, "ssrc-group")) {
            if (group.namespaceURI() != QLatin1String(SsmaNs)) {
                continue;
            }
            QStringList ssrcs;
            for (const QDomElement &source : childrenNamed(group, "source")) {
                ssrcs.append(source.attribute(QStringLiteral("ssrc")));
            }
            if (!ssrcs.isEmpty()) {
                lines << QStringLiteral("a=ssrc-group:%1 %2")
                             .arg(group.attribute(QStringLiteral("semantics")), ssrcs.join(QLatin1Char(' ')));
            }
        }

        for (const QDomElement &source : childrenNamed(description, "source")) {
            if (source.namespaceURI() != QLatin1String(SsmaNs)) {
                continue;
            }

            bool ok = false;
            const quint32 ssrc = source.attribute(QStringLiteral("ssrc")).toUInt(&ok);
            if (!ok) {
                continue;
            }

            if (!adding) {
                removals[mid].append(ssrc);
                continue;
            }

            bool hasCname = false;
            for (const QDomElement &parameter : childrenNamed(source, "parameter")) {
                const QString name = parameter.attribute(QStringLiteral("name"));
                if (name.isEmpty()) {
                    continue;
                }
                hasCname = hasCname || name == QLatin1String("cname");
                lines << QStringLiteral("a=ssrc:%1 %2:%3")
                             .arg(QString::number(ssrc), name, parameter.attribute(QStringLiteral("value")));
            }

            // Same reasoning as the initial offer: a stream with no canonical name
            // is a stream webrtcbin will not build a receiver for.
            if (!hasCname) {
                const QDomElement info = source.firstChildElement(QStringLiteral("ssrc-info"));
                QString cname = info.attribute(QStringLiteral("owner"));
                if (cname.isEmpty()) {
                    cname = source.attribute(QStringLiteral("name"));
                }
                if (cname.isEmpty()) {
                    cname = QString::number(ssrc);
                }
                lines << QStringLiteral("a=ssrc:%1 cname:%2").arg(QString::number(ssrc), cname);
            }
        }

        if (adding && !lines.isEmpty()) {
            additions[mid] += lines;
        }
    }

    if (additions.isEmpty() && removals.isEmpty()) {
        return fail(QStringLiteral("The stanza named no sources"));
    }

    // Walk the SDP a line at a time, tracking which section we are inside.
    const QStringList existing = sdp.split(QRegularExpression(QStringLiteral("\r\n|\n")), Qt::SkipEmptyParts);
    QStringList result;
    QString mid;
    bool changed = false;

    const auto flushInto = [&](const QString &section) {
        const QStringList pending = additions.take(section);
        for (const QString &line : pending) {
            if (!result.contains(line)) {
                result << line;
                changed = true;
            }
        }
    };

    for (const QString &line : existing) {
        if (line.startsWith(QLatin1String("m="))) {
            flushInto(mid);
            mid.clear();
        }

        if (line.startsWith(QLatin1String("a=mid:"))) {
            mid = line.mid(6);
        }

        if (!mid.isEmpty() && removals.contains(mid)) {
            bool drop = false;
            for (const quint32 ssrc : std::as_const(removals[mid])) {
                const QString number = QString::number(ssrc);
                if (line.startsWith(QStringLiteral("a=ssrc:%1 ").arg(number))
                    || (line.startsWith(QLatin1String("a=ssrc-group:"))
                        && line.split(QLatin1Char(' ')).contains(number))) {
                    drop = true;
                    break;
                }
            }
            if (drop) {
                changed = true;
                continue;
            }
        }

        result << line;
    }

    flushInto(mid);

    if (!changed) {
        return fail(QStringLiteral("The stanza changed nothing"));
    }

    return result.join(QStringLiteral("\r\n")) % QStringLiteral("\r\n");
}

QList<QPair<int, QString>> candidatesFromTransportInfo(const QDomElement &jingle, const QStringList &mids)
{
    QList<QPair<int, QString>> result;

    if (jingle.isNull() || jingle.namespaceURI() != QLatin1String(JingleNs)) {
        return result;
    }

    for (const QDomElement &content : childrenNamed(jingle, "content")) {
        const int index = mids.indexOf(content.attribute(QStringLiteral("name")));
        if (index < 0) {
            continue;
        }

        const QDomElement transport = content.firstChildElement(QStringLiteral("transport"));
        if (transport.isNull() || transport.namespaceURI() != QLatin1String(IceNs)) {
            continue;
        }

        for (const QDomElement &candidate : childrenNamed(transport, "candidate")) {
            // webrtcbin wants the attribute without the a= that SDP would carry.
            QString line = candidateLine(candidate);
            if (line.startsWith(QLatin1String("a="))) {
                line = line.mid(2);
            }
            result.append({ index, line });
        }
    }

    return result;
}

QString transportInfoFromCandidate(
    const QString &sid, const QString &mid, const QString &ufrag, const QString &pwd, const QString &candidate)
{
    const QString element = candidateElement(candidate);
    if (element.isEmpty()) {
        return QString();
    }

    return QStringLiteral("<jingle xmlns='%1' action='transport-info' sid='%2'>"
                          "<content xmlns='%1' creator='initiator' name='%3'>"
                          "<transport xmlns='%4' ufrag='%5' pwd='%6'>%7</transport>"
                          "</content></jingle>")
        .arg(QLatin1String(JingleNs), xmlEscape(sid), xmlEscape(mid), QLatin1String(IceNs), xmlEscape(ufrag),
            xmlEscape(pwd), element);
}

int payloadTypeFor(const Offer &offer, const QString &codecName)
{
    for (auto it = offer.payloadNames.constBegin(); it != offer.payloadNames.constEnd(); ++it) {
        if (it.value().compare(codecName, Qt::CaseInsensitive) == 0) {
            bool ok = false;
            const int payload = it.key().toInt(&ok);
            if (ok) {
                return payload;
            }
        }
    }
    return -1;
}

LocalSource localSourceFromAnswer(const QString &answerSdp, const QString &mediaType)
{
    LocalSource source;
    source.mediaType = mediaType;

    const QList<MediaSection> sections = parseSdp(answerSdp);
    for (const MediaSection &section : sections) {
        if (section.type != mediaType) {
            continue;
        }

        for (const QString &attribute : section.attributes) {
            // The retransmission pairing names both SSRCs, primary first, so it is
            // the most reliable way to tell them apart.
            if (attribute.startsWith(QLatin1String("a=ssrc-group:FID "))) {
                const QStringList parts = attribute.mid(17).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (parts.size() >= 2) {
                    source.ssrc = parts.at(0).toUInt();
                    source.rtxSsrc = parts.at(1).toUInt();
                }
                continue;
            }

            if (!attribute.startsWith(QLatin1String("a=ssrc:"))) {
                continue;
            }

            const QString value = attribute.mid(7);
            const int space = value.indexOf(QLatin1Char(' '));
            if (space <= 0) {
                continue;
            }

            const quint32 ssrc = value.left(space).toUInt();
            if (source.ssrc == 0) {
                source.ssrc = ssrc;
            }
            // Attributes of the retransmission stream repeat the same values, so
            // only the primary SSRC's are worth reading.
            if (ssrc != source.ssrc) {
                continue;
            }

            const QString attributeValue = value.mid(space + 1);
            const int colon = attributeValue.indexOf(QLatin1Char(':'));
            if (colon <= 0) {
                continue;
            }

            const QString key = attributeValue.left(colon);
            if (key == QLatin1String("cname")) {
                source.cname = attributeValue.mid(colon + 1);
            } else if (key == QLatin1String("msid")) {
                source.msid = attributeValue.mid(colon + 1);
            }
        }

        break;
    }

    return source;
}

QList<MediaSection> parseSdp(const QString &sdp)
{
    QList<MediaSection> sections;
    MediaSection current;
    bool inMedia = false;

    const QStringList lines = sdp.split(QRegularExpression(QStringLiteral("\r\n|\n")), Qt::SkipEmptyParts);
    QString sessionUfrag;
    QString sessionPwd;
    QString sessionFingerprint;
    QString sessionFingerprintHash;
    QString sessionSetup;

    const auto applyAttribute = [&](const QString &line, MediaSection &target, bool sessionLevel) {
        if (line.startsWith(QLatin1String("a=ice-ufrag:"))) {
            (sessionLevel ? sessionUfrag : target.ufrag) = line.mid(12);
        } else if (line.startsWith(QLatin1String("a=ice-pwd:"))) {
            (sessionLevel ? sessionPwd : target.pwd) = line.mid(10);
        } else if (line.startsWith(QLatin1String("a=fingerprint:"))) {
            const QString value = line.mid(14);
            const int space = value.indexOf(QLatin1Char(' '));
            if (space > 0) {
                (sessionLevel ? sessionFingerprintHash : target.fingerprintHash) = value.left(space);
                (sessionLevel ? sessionFingerprint : target.fingerprint) = value.mid(space + 1);
            }
        } else if (line.startsWith(QLatin1String("a=setup:"))) {
            (sessionLevel ? sessionSetup : target.setup) = line.mid(8);
        } else if (line.startsWith(QLatin1String("a=mid:"))) {
            target.mid = line.mid(6);
        }
    };

    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("m="))) {
            if (inMedia) {
                sections.append(current);
            }
            current = MediaSection();
            inMedia = true;

            const QStringList parts = line.mid(2).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (!parts.isEmpty()) {
                current.type = parts.constFirst();
            }
            for (int i = 3; i < parts.size(); ++i) {
                current.payloadTypes.append(parts.at(i));
            }
            continue;
        }

        if (!inMedia) {
            applyAttribute(line, current, true);
            continue;
        }

        current.attributes.append(line);
        applyAttribute(line, current, false);
    }

    if (inMedia) {
        sections.append(current);
    }

    // Session level ICE and DTLS values apply to every section that lacks its own.
    for (MediaSection &section : sections) {
        if (section.ufrag.isEmpty()) {
            section.ufrag = sessionUfrag;
        }
        if (section.pwd.isEmpty()) {
            section.pwd = sessionPwd;
        }
        if (section.fingerprint.isEmpty()) {
            section.fingerprint = sessionFingerprint;
            section.fingerprintHash = sessionFingerprintHash;
        }
        if (section.setup.isEmpty()) {
            section.setup = sessionSetup;
        }
    }

    return sections;
}

}
