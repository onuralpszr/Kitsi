// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include <gst/gst.h>

#include "media/camerasource.h"

/*
 * Picking a camera format, against the shapes real cameras actually describe
 * themselves with. Left to itself the negotiation lands on 1080p at five frames a
 * second, which is the bug these cases exist to keep fixed.
 */
class CameraSourceTest : public QObject
{
    Q_OBJECT

private:
    /** The format chosen for @p description, as a readable string. */
    static QString chosen(const char *description, int maxHeight = 720)
    {
        GstCaps *offered = gst_caps_from_string(description);
        GstCaps *best = CameraSource::bestFormat(offered, maxHeight);
        gst_caps_unref(offered);

        if (!best) {
            return QString();
        }

        gchar *text = gst_caps_to_string(best);
        const QString result = QString::fromUtf8(text);
        g_free(text);
        gst_caps_unref(best);
        return result;
    }

private Q_SLOTS:
    void initTestCase() { gst_init(nullptr, nullptr); }

    void prefersAMovingPictureOverALargeOne()
    {
        // What a typical webcam offers: JPEG at full rate, raw only at a crawl.
        const QString best = chosen("image/jpeg, width=(int)1280, height=(int)720, framerate=(fraction)30/1;"
                                    "video/x-raw, width=(int)1920, height=(int)1080, framerate=(fraction)5/1;"
                                    "video/x-raw, width=(int)1280, height=(int)720, framerate=(fraction)10/1");

        QVERIFY(best.contains(QStringLiteral("image/jpeg")));
        QVERIFY(best.contains(QStringLiteral("height=(int)720")));
        QVERIFY(best.contains(QStringLiteral("framerate=(fraction)30/1")));
    }

    void takesTheTallestPictureThatStillMoves()
    {
        const QString best = chosen("video/x-raw, width=(int)640, height=(int)480, framerate=(fraction)30/1;"
                                    "video/x-raw, width=(int)1280, height=(int)720, framerate=(fraction)30/1;"
                                    "video/x-raw, width=(int)320, height=(int)240, framerate=(fraction)30/1");

        QVERIFY(best.contains(QStringLiteral("height=(int)720")));
    }

    void staysWithinTheHeightItWasGiven()
    {
        const QString best = chosen("video/x-raw, width=(int)1280, height=(int)720, framerate=(fraction)30/1;"
                                    "video/x-raw, width=(int)640, height=(int)480, framerate=(fraction)30/1",
            480);

        QVERIFY(best.contains(QStringLiteral("height=(int)480")));
    }

    void readsRangesAndListsAsWellAsFixedValues()
    {
        // Cameras behind a converter describe themselves in ranges rather than in
        // the discrete sizes the hardware actually has.
        const QString best = chosen("video/x-raw, width=(int)[ 320, 4096 ], height=(int)[ 240, 2160 ], "
                                    "framerate=(fraction){ 15/1, 30/1 }");

        // The top of each range, clipped to what a conference can use.
        QVERIFY(best.contains(QStringLiteral("width=(int)1280")));
        QVERIFY(best.contains(QStringLiteral("height=(int)720")));
        QVERIFY(best.contains(QStringLiteral("framerate=(fraction)30/1")));
    }

    void neverAsksForMoreThanThirtyFramesASecond()
    {
        const QString best = chosen("video/x-raw, width=(int)640, height=(int)480, framerate=(fraction)[ 1/1, 120/1 ]");

        QVERIFY(best.contains(QStringLiteral("framerate=(fraction)30/1")));
    }

    void settlesForASlowFormatWhenThereIsNothingElse()
    {
        // Better a slow picture than none, so the cap on framerate is a preference
        // and not a requirement.
        const QString best = chosen("video/x-raw, width=(int)1280, height=(int)720, framerate=(fraction)5/1");

        QVERIFY(best.contains(QStringLiteral("framerate=(fraction)5/1")));
    }

    void ignoresFormatsNothingCanBeDoneWith()
    {
        QVERIFY(chosen("video/x-bayer, width=(int)640, height=(int)480, framerate=(fraction)30/1").isEmpty());
        QVERIFY(chosen("video/x-raw, width=(int)640, height=(int)480").isEmpty());
        QVERIFY(CameraSource::bestFormat(nullptr) == nullptr);
    }

    void leavesTheCameraToDecideWhenEverythingIsTooLarge()
    {
        // A camera that only does 4K has nothing on offer within our limits, and
        // saying so is better than asking for a size it cannot produce.
        QVERIFY(chosen("video/x-raw, width=(int)3840, height=(int)2160, framerate=(fraction)30/1").isEmpty());
    }

    void decodesOnlyWhenTheChosenFormatIsCompressed()
    {
        // fakesrc will agree to produce anything, which is what lets the shape of
        // the bin be checked without a camera that really does emit JPEG.
        const auto elementCount = [](GstCaps *wanted) {
            GstElement *source = gst_element_factory_make("fakesrc", nullptr);
            GstElement *bin = CameraSource::wrap(source, wanted);
            if (!bin) {
                return -1;
            }
            const int count = static_cast<int>(GST_BIN_NUMCHILDREN(GST_BIN(bin)));
            gst_object_unref(bin);
            return count;
        };

        // Source and capsfilter for raw, plus a decoder when the frames are JPEG.
        QCOMPARE(elementCount(gst_caps_from_string("video/x-raw, width=(int)640, height=(int)480")), 2);
        QCOMPARE(elementCount(gst_caps_from_string("image/jpeg, width=(int)640, height=(int)480")), 3);
        // With no format chosen there is nothing to filter and nothing to decode.
        QCOMPARE(elementCount(nullptr), 1);
    }

    void publishesASourcePadWhateverItWrapped()
    {
        GstElement *bin = CameraSource::wrap(gst_element_factory_make("fakesrc", nullptr),
            gst_caps_from_string("image/jpeg, width=(int)640, height=(int)480"));
        QVERIFY(bin);

        // Without this the bin cannot be linked to anything at all.
        GstPad *pad = gst_element_get_static_pad(bin, "src");
        QVERIFY(pad);
        gst_object_unref(pad);
        gst_object_unref(bin);
    }
};

QTEST_GUILESS_MAIN(CameraSourceTest)
#include "camerasourcetest.moc"
