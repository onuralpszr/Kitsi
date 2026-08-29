// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>

#include <gst/gst.h>

class QQuickItem;
class QTimer;

/**
 * Owns a GStreamer pipeline that renders into a QML item through qml6glsink.
 *
 * For now the source is a test pattern. The Jitsi media path replaces the source
 * without changing how the sink is attached to QML.
 */
class VideoPipeline : public QObject
{
    Q_OBJECT

public:
    explicit VideoPipeline(QObject *parent = nullptr);
    ~VideoPipeline() override;

    /**
     * Builds the pipeline and renders into @p videoItem, which must be a
     * GstGLQt6VideoItem created by QML. Returns false and logs on failure.
     */
    bool start(QQuickItem *videoItem);
    void stop();

Q_SIGNALS:
    /** Emitted when the pipeline fails after it has started. */
    void errorOccurred(const QString &message);

private:
    void drainBus();

    GstElement *m_pipeline = nullptr;
    QTimer *m_busTimer = nullptr;
};
