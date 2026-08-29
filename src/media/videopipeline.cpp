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

bool VideoPipeline::start(QQuickItem *videoItem)
{
    if (!videoItem) {
        qCWarning(KITSI_MEDIA) << "No video item to render into";
        return false;
    }

    stop();

    GError *error = nullptr;
    m_pipeline = gst_parse_launch("videotestsrc is-live=true pattern=smpte "
                                  "! video/x-raw,width=1280,height=720,framerate=30/1 "
                                  "! glupload ! glcolorconvert ! qml6glsink name=sink",
        &error);
    if (!m_pipeline) {
        qCWarning(KITSI_MEDIA) << "Failed to build pipeline:" << (error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }
    g_clear_error(&error);

    GstElement *sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "sink");
    if (!sink) {
        qCWarning(KITSI_MEDIA) << "qml6glsink is missing from the pipeline";
        stop();
        return false;
    }

    g_object_set(sink, "widget", videoItem, nullptr);

    // The qml sink has to reach READY before any other GL element so that it can
    // share the GstGLDisplay Qt is already using. Starting the whole pipeline
    // first gives us two GL contexts and no picture.
    const GstStateChangeReturn sinkState = gst_element_set_state(sink, GST_STATE_READY);
    gst_object_unref(sink);

    if (sinkState == GST_STATE_CHANGE_FAILURE) {
        qCWarning(KITSI_MEDIA) << "qml6glsink refused to enter the ready state";
        stop();
        return false;
    }

    if (gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        qCWarning(KITSI_MEDIA) << "Pipeline refused to start";
        stop();
        return false;
    }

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

    // Polling the bus rather than installing a GLib watch keeps this working
    // whatever event dispatcher Qt picked.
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
