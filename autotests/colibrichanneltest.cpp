// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

#include "jitsi/colibrichannel.h"

/*
 * The bridge silently ignores messages it cannot read, so a malformed payload shows
 * up as video that never arrives rather than as an error. These pin the wire format.
 */
class ColibriChannelTest : public QObject
{
    Q_OBJECT

private:
    static QJsonObject parse(const QByteArray &payload) { return QJsonDocument::fromJson(payload).object(); }

private Q_SLOTS:
    void videoConstraintsAreKeyedBySourceName()
    {
        // Constraints moved from endpoint ids to source names with multi stream,
        // so getting this shape wrong is an easy and invisible mistake.
        const QByteArray payload
            = ColibriChannel::buildReceiverVideoConstraints(4, { { QStringLiteral("abcd-v0"), 720 } }, 180);
        const QJsonObject object = parse(payload);

        QCOMPARE(object.value(QStringLiteral("colibriClass")).toString(), QStringLiteral("ReceiverVideoConstraints"));
        QCOMPARE(object.value(QStringLiteral("lastN")).toInt(), 4);
        QCOMPARE(
            object.value(QStringLiteral("defaultConstraints")).toObject().value(QStringLiteral("maxHeight")).toInt(),
            180);

        const QJsonObject constraints = object.value(QStringLiteral("constraints")).toObject();
        QVERIFY(constraints.contains(QStringLiteral("abcd-v0")));
        QCOMPARE(
            constraints.value(QStringLiteral("abcd-v0")).toObject().value(QStringLiteral("maxHeight")).toInt(), 720);
    }

    void audioSubscriptionAsksForEveryone()
    {
        const QJsonObject object = parse(ColibriChannel::buildAudioSubscription());
        QCOMPARE(object.value(QStringLiteral("colibriClass")).toString(), QStringLiteral("ReceiverAudioSubscription"));
        QVERIFY(object.value(QStringLiteral("all")).toBool());
    }

    void sourceVideoTypeNamesTheSource()
    {
        const QJsonObject object
            = parse(ColibriChannel::buildSourceVideoType(QStringLiteral("abcd-v0"), QStringLiteral("camera")));
        QCOMPARE(object.value(QStringLiteral("colibriClass")).toString(), QStringLiteral("SourceVideoTypeMessage"));
        QCOMPARE(object.value(QStringLiteral("sourceName")).toString(), QStringLiteral("abcd-v0"));
        QCOMPARE(object.value(QStringLiteral("videoType")).toString(), QStringLiteral("camera"));
    }

    void readsDominantSpeaker()
    {
        ColibriChannel channel;
        QSignalSpy spy(&channel, &ColibriChannel::dominantSpeakerChanged);

        QMetaObject::invokeMethod(&channel, "handleMessage", Qt::DirectConnection,
            Q_ARG(QString,
                QStringLiteral("{\"colibriClass\":\"DominantSpeakerEndpointChangeEvent\","
                               "\"dominantSpeakerEndpoint\":\"9a461b1c\"}")));

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.constFirst().constFirst().toString(), QStringLiteral("9a461b1c"));
    }

    void readsForwardedSources()
    {
        ColibriChannel channel;
        QSignalSpy spy(&channel, &ColibriChannel::forwardedSourcesChanged);

        QMetaObject::invokeMethod(&channel, "handleMessage", Qt::DirectConnection,
            Q_ARG(QString,
                QStringLiteral("{\"colibriClass\":\"ForwardedSources\","
                               "\"forwardedSources\":[\"a-v0\",\"b-v0\"]}")));

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.constFirst().constFirst().toStringList(),
            QStringList({ QStringLiteral("a-v0"), QStringLiteral("b-v0") }));
    }

    void survivesRubbish()
    {
        ColibriChannel channel;
        QSignalSpy spy(&channel, &ColibriChannel::dominantSpeakerChanged);

        QMetaObject::invokeMethod(
            &channel, "handleMessage", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("not json")));
        QMetaObject::invokeMethod(
            &channel, "handleMessage", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("[]")));
        QMetaObject::invokeMethod(
            &channel, "handleMessage", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("{}")));

        QCOMPARE(spy.count(), 0);
    }
};

QTEST_GUILESS_MAIN(ColibriChannelTest)
#include "colibrichanneltest.moc"
