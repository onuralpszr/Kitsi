// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QTimer>

#include <QDomDocument>

#include <QDomDocument>

#include "jitsi/jitsiconference.h"
#include "sdp/jinglesdp.h"

/*
 * A headless client that joins a conference and prints every stanza it exchanges.
 *
 * This exists so the protocol can be read rather than guessed at, and so the
 * session offer the focus sends can be captured as a test fixture for the Jingle
 * translation code.
 */
int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("kitsi-probe"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Join a Jitsi conference and dump the signaling traffic."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("url"), QStringLiteral("Conference URL, for example https://meet.example.org/room"));

    const QCommandLineOption nickOption({ QStringLiteral("n"), QStringLiteral("nick") },
        QStringLiteral("Display name to join with."), QStringLiteral("name"), QStringLiteral("kitsi-probe"));
    const QCommandLineOption timeoutOption({ QStringLiteral("t"), QStringLiteral("timeout") },
        QStringLiteral("Give up after this many seconds."), QStringLiteral("seconds"), QStringLiteral("30"));
    const QCommandLineOption saveOption({ QStringLiteral("s"), QStringLiteral("save-offer") },
        QStringLiteral("Write the Jingle session offer to this file."), QStringLiteral("path"));
    const QCommandLineOption translateOption({ QStringLiteral("T"), QStringLiteral("translate") },
        QStringLiteral("Translate a saved offer to SDP and exit, without connecting."), QStringLiteral("path"));
    parser.addOption(nickOption);
    parser.addOption(timeoutOption);
    parser.addOption(saveOption);
    parser.addOption(translateOption);
    parser.process(app);

    QTextStream out(stdout);
    QTextStream err(stderr);

    if (parser.isSet(translateOption)) {
        QFile file(parser.value(translateOption));
        if (!file.open(QIODevice::ReadOnly)) {
            err << "Could not read " << file.fileName() << "\n";
            return 1;
        }

        QDomDocument document;
        const auto parsed = document.setContent(&file, QDomDocument::ParseOption::UseNamespaceProcessing);
        if (!parsed) {
            err << "That file is not valid XML: " << parsed.errorMessage << "\n";
            return 1;
        }

        QString error;
        const JingleSdp::Offer offer = JingleSdp::offerFromJingle(document.documentElement(), &error);
        if (!offer.isValid()) {
            err << "Could not translate the offer: " << error << "\n";
            return 1;
        }

        out << offer.sdp;
        out.flush();
        return 0;
    }

    if (parser.positionalArguments().isEmpty()) {
        parser.showHelp(1);
    }

    const ConferenceAddress address = ConferenceAddress::fromUrl(QUrl(parser.positionalArguments().constFirst()));
    if (!address.isValid()) {
        err << "Could not read a domain and room out of that URL.\n";
        return 1;
    }

    out << "domain    " << address.domain << "\n"
        << "room      " << address.roomJid() << "\n"
        << "focus     " << address.focusComponent << "\n"
        << "websocket " << address.websocketUrl.toString() << "\n\n";
    out.flush();

    JitsiConference conference;
    int exitCode = 1;

    QObject::connect(&conference, &JitsiConference::frameLogged, [&out](bool outgoing, const QString &xml) {
        out << (outgoing ? ">> " : "<< ") << xml << "\n\n";
        out.flush();
    });

    QObject::connect(&conference, &JitsiConference::statusChanged, [&out](const QString &status) {
        out << "-- " << status << "\n\n";
        out.flush();
    });

    QObject::connect(&conference, &JitsiConference::joined, [&out](const QString &jid) {
        out << "-- joined the room as " << jid << "\n\n";
        out.flush();
    });

    QObject::connect(&conference, &JitsiConference::participantJoined, [&out](const QString &nick, const QString &jid) {
        out << "-- participant " << nick << " (" << jid << ")\n\n";
        out.flush();
    });

    QObject::connect(&conference, &JitsiConference::errorOccurred, [&err, &app](const QString &message) {
        err << "error: " << message << "\n";
        err.flush();
        app.exit(1);
    });

    QObject::connect(&conference, &JitsiConference::sessionInitiateReceived,
        [&out, &err, &parser, &saveOption, &exitCode, &app](const QDomElement &jingle) {
            out << "-- the focus offered a session\n\n";
            out.flush();
            exitCode = 0;

            if (parser.isSet(saveOption)) {
                QString text;
                QTextStream stream(&text);
                jingle.save(stream, 2);

                QFile file(parser.value(saveOption));
                if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    file.write(text.toUtf8());
                    out << "-- wrote the offer to " << file.fileName() << "\n\n";
                    out.flush();
                } else {
                    err << "Could not write " << file.fileName() << "\n";
                    err.flush();
                }
            }

            app.exit(0);
        });

    const int timeout = parser.value(timeoutOption).toInt();
    QTimer::singleShot(timeout * 1000, &app, [&err, &app]() {
        err << "Gave up waiting for a session offer.\n";
        err.flush();
        app.exit(2);
    });

    conference.join(address, parser.value(nickOption));

    const int result = app.exec();
    conference.leave();
    return result == 0 ? exitCode : result;
}
