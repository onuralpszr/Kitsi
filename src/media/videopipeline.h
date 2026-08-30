// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>

#include <gst/gst.h>

class QTimer;

Q_DECLARE_METATYPE(GstElement *)

/**
 * A GStreamer pipeline that renders into a QML item through qml6glsink.
 *
 * This lives on the media thread and is driven by queued calls, never directly.
 * Changing the state of a pipeline blocks until every element agrees, and a
 * qml6glsink cannot agree until Qt's render thread has given it a context, which
 * that thread will not do while the interface thread is blocked waiting. Asking
 * for a state change from the interface thread is therefore a deadlock waiting for
 * the wrong moment, so nothing here is called from it.
 */
class VideoPipeline : public QObject
{
    Q_OBJECT

public:
    explicit VideoPipeline(QObject *parent = nullptr);
    ~VideoPipeline() override;

public Q_SLOTS:
    /**
     * Draws @p source into @p sink, reporting the outcome by signal.
     *
     * Takes ownership of both. The sink arrives already built and in READY: it
     * borrows Qt's OpenGL context, which only the thread owning the scene graph can
     * hand it, so it cannot be made here.
     */
    void startCapture(GstElement *sink, GstElement *source);

    void stop();

Q_SIGNALS:
    /** The picture is on its way. */
    void started();
    /** Nothing will be shown, and why. */
    void failed(const QString &reason);
    void errorOccurred(const QString &message);

private:
    bool run(GstElement *sink, GstElement *source);
    void drainBus();

    /** Why the last attempt failed, so the interface can say something useful. */
    QString m_lastFailure;
    GstElement *m_pipeline = nullptr;
    QTimer *m_busTimer = nullptr;
};
