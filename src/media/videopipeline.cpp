// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "videopipeline.h"

#include <QQuickItem>
#include <QTimer>

#include "kitsi_media_debug.h"

VideoPipeline::VideoPipeline(QObject *parent)
    : QObject(parent)
    , m_busTimer(new QTimer(this))
{
    m_busTimer->setInterval(200);
    connect(m_busTimer, &QTimer::timeout, this, &VideoPipeline::drainBus);
}

VideoPipeline::~VideoPipeline() { stop(); }

bool VideoPipeline::isRunning() const { return m_pipeline != nullptr; }

bool VideoPipeline::startTestPattern(QQuickItem *videoItem)
{
    GstElement *source = gst_element_factory_make("videotestsrc", nullptr);
    if (!source) {
        Q_EMIT errorOccurred(QStringLiteral("The GStreamer test source is missing"));
        return false;
    }
    g_object_set(source, "is-live", TRUE, nullptr);
    return run(videoItem, source);
}

bool VideoPipeline::startCapture(QQuickItem *videoItem, GstElement *source)
{
    if (!source) {
        Q_EMIT errorOccurred(QStringLiteral("That capture device is no longer available"));
        return false;
    }
    return run(videoItem, source);
}

bool VideoPipeline::run(QQuickItem *videoItem, GstElement *source)
{
    if (!videoItem) {
        gst_object_unref(source);
        Q_EMIT errorOccurred(QStringLiteral("There is nowhere to draw the video"));
        return false;
    }

    stop();

    GstElement *pipeline = gst_pipeline_new("preview");
    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    GstElement *scale = gst_element_factory_make("videoscale", nullptr);
    GstElement *upload = gst_element_factory_make("glupload", nullptr);
    GstElement *glconvert = gst_element_factory_make("glcolorconvert", nullptr);
    GstElement *sink = gst_element_factory_make("qml6glsink", nullptr);

    if (!pipeline || !convert || !scale || !upload || !glconvert || !sink) {
        qCWarning(KITSI_MEDIA) << "A GStreamer element needed for preview is missing";
        // Unref whatever did get made so a missing plugin does not leak.
        const auto discard = [](GstElement *element) {
            if (element) {
                gst_object_unref(element);
            }
        };
        discard(source);
        discard(convert);
        discard(scale);
        discard(upload);
        discard(glconvert);
        discard(sink);
        discard(pipeline);
        Q_EMIT errorOccurred(QStringLiteral("Kitsi is missing a GStreamer plugin needed to show video"));
        return false;
    }

    g_object_set(sink, "widget", videoItem, nullptr);

    gst_bin_add_many(GST_BIN(pipeline), source, convert, scale, upload, glconvert, sink, nullptr);

    if (!gst_element_link_many(source, convert, scale, upload, glconvert, sink, nullptr)) {
        qCWarning(KITSI_MEDIA) << "Could not link the preview pipeline";
        gst_object_unref(pipeline);
        Q_EMIT errorOccurred(QStringLiteral("Kitsi could not connect the camera to the display"));
        return false;
    }

    // The qml sink has to reach READY before the other GL elements so that it can
    // share the display connection Qt is already using. Starting the pipeline as a
    // whole first gives two GL contexts and no picture.
    if (gst_element_set_state(sink, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE) {
        gst_object_unref(pipeline);
        Q_EMIT errorOccurred(QStringLiteral("The video display could not be prepared"));
        return false;
    }

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
        Q_EMIT errorOccurred(QStringLiteral("The camera refused to start"));
        return false;
    }

    m_pipeline = pipeline;
    m_busTimer->start();
    return true;
}

void VideoPipeline::stop()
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
}

void VideoPipeline::drainBus()
{
    if (!m_pipeline) {
        return;
    }

    GstBus *bus = gst_element_get_bus(m_pipeline);
    if (!bus) {
        return;
    }

    // Polling rather than installing a GLib watch keeps this working whatever
    // event dispatcher Qt picked.
    while (GstMessage *message
        = gst_bus_pop_filtered(bus, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_WARNING))) {
        GError *error = nullptr;
        gchar *debug = nullptr;

        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            gst_message_parse_error(message, &error, &debug);
            const QString text = QString::fromUtf8(error ? error->message : "unknown error");
            qCWarning(KITSI_MEDIA) << "Pipeline error:" << text << "detail:" << (debug ? debug : "none");
            Q_EMIT errorOccurred(text);
        } else {
            gst_message_parse_warning(message, &error, &debug);
            qCWarning(KITSI_MEDIA) << "Pipeline warning:" << (error ? error->message : "unknown warning");
        }

        g_clear_error(&error);
        g_free(debug);
        gst_message_unref(message);
    }

    gst_object_unref(bus);
}
