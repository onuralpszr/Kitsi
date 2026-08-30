// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "videopipeline.h"

#include <QQuickItem>
#include <QTimer>

#include "kitsi_media_debug.h"

namespace {
/** Frees an element that was made but never handed to a bin. */
void discardUnused(GstElement *element)
{
    if (element) {
        gst_object_unref(element);
    }
}
}

VideoPipeline::VideoPipeline(QObject *parent)
    : QObject(parent)
    , m_busTimer(new QTimer(this))
{
    m_busTimer->setInterval(200);
    connect(m_busTimer, &QTimer::timeout, this, &VideoPipeline::drainBus);
}

VideoPipeline::~VideoPipeline() { stop(); }

void VideoPipeline::startCapture(GstElement *sink, GstElement *source)
{
    if (!source || !sink) {
        discardUnused(source);
        discardUnused(sink);
        Q_EMIT failed(
            source ? tr("The video display could not be prepared.") : tr("That camera is no longer available."));
        return;
    }

    if (run(sink, source)) {
        Q_EMIT started();
    } else {
        Q_EMIT failed(m_lastFailure.isEmpty() ? tr("The camera could not be started.") : m_lastFailure);
    }
}

bool VideoPipeline::run(GstElement *sink, GstElement *source)
{
    stop();
    m_lastFailure.clear();

    GstElement *pipeline = gst_pipeline_new("preview");
    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    GstElement *scale = gst_element_factory_make("videoscale", nullptr);
    GstElement *upload = gst_element_factory_make("glupload", nullptr);
    GstElement *glconvert = gst_element_factory_make("glcolorconvert", nullptr);

    if (!pipeline || !convert || !scale || !upload || !glconvert) {
        m_lastFailure = tr("A GStreamer element needed to show video is missing.");
        qCWarning(KITSI_MEDIA) << "A GStreamer element needed for preview is missing";
        // Unref whatever did get made so a missing plugin does not leak.
        const auto discard = discardUnused;
        discard(source);
        discard(sink);
        discard(convert);
        discard(scale);
        discard(upload);
        discard(glconvert);
        discard(sink);
        discard(pipeline);
        return false;
    }

    // Same ordering as every other sink: READY first, on this thread, so it takes
    // the context Qt already has.
    if (gst_element_set_state(sink, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE) {
        m_lastFailure = tr("The video display could not be prepared.");
        qCWarning(KITSI_MEDIA) << "The preview sink could not take Qt's OpenGL context";
        gst_object_unref(pipeline);
        discardUnused(source);
        discardUnused(sink);
        return false;
    }

    gst_bin_add_many(GST_BIN(pipeline), source, convert, scale, upload, glconvert, sink, nullptr);

    if (!gst_element_link_many(source, convert, scale, upload, glconvert, sink, nullptr)) {
        m_lastFailure = tr("The camera's format could not be connected to the display.");
        qCWarning(KITSI_MEDIA) << "Could not link the preview pipeline";
        gst_object_unref(pipeline);
        return false;
    }

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        m_lastFailure = tr("The camera refused to start.");
        qCWarning(KITSI_MEDIA) << "The camera refused to start";
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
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
