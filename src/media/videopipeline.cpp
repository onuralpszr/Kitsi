// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "videopipeline.h"

#include <KLocalizedString>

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
            source ? i18n("The video display could not be prepared.") : i18n("That camera is no longer available."));
        return;
    }

    if (run(sink, source)) {
        Q_EMIT started();
    } else {
        Q_EMIT failed(m_lastFailure.isEmpty() ? i18n("The camera could not be started.") : m_lastFailure);
    }
}

bool VideoPipeline::run(GstElement *sink, GstElement *source)
{
    stop();
    m_lastFailure.clear();

    // The camera is asked on its own, before anything is joined to it.
    //
    // A camera that will not open fails the state change of whatever it is part of,
    // and the failure is not the end of it: the pipeline then puts its elements back
    // as they were, which means stopping them, and stopping the decoder means
    // waiting for the camera's own thread to let go of it. That thread is by then
    // inside the sink, waiting to be told the picture may start. Neither can move,
    // and since this thread carries every piece of media work in the program,
    // nothing else happens again either, up to and including quitting.
    //
    // On its own the camera has nothing to wait on, so the same refusal is just a
    // refusal, and it is found before there is anything to be caught in.
    if (gst_element_set_state(source, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
        m_lastFailure = i18n("The camera refused to start.");
        qCWarning(KITSI_MEDIA) << "The camera refused to start on its own, so nothing is built around it";
        gst_element_set_state(source, GST_STATE_NULL);
        discardUnused(source);
        discardUnused(sink);
        return false;
    }

    // Put down again before it joins the pipeline, so the pipeline starts it rather
    // than finding it already running: an element already producing while the ones
    // around it are still being set up is the other half of the same trap.
    gst_element_set_state(source, GST_STATE_NULL);

    GstElement *pipeline = gst_pipeline_new("preview");
    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    GstElement *scale = gst_element_factory_make("videoscale", nullptr);
    GstElement *upload = gst_element_factory_make("glupload", nullptr);
    GstElement *glconvert = gst_element_factory_make("glcolorconvert", nullptr);

    if (!pipeline || !convert || !scale || !upload || !glconvert) {
        m_lastFailure = i18n("A GStreamer element needed to show video is missing.");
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

    gst_bin_add_many(GST_BIN(pipeline), source, convert, scale, upload, glconvert, sink, nullptr);

    if (!gst_element_link_many(source, convert, scale, upload, glconvert, sink, nullptr)) {
        m_lastFailure = i18n("The camera's format could not be connected to the display.");
        qCWarning(KITSI_MEDIA) << "Could not link the preview pipeline";
        gst_object_unref(pipeline);
        return false;
    }

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        m_lastFailure = i18n("The camera refused to start.");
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

    qCDebug(KITSI_MEDIA) << "Taking the preview down";
    gst_element_set_state(m_pipeline, GST_STATE_NULL);
    gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
    qCDebug(KITSI_MEDIA) << "The preview is down";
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
