// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>

#include <gst/gst.h>

class QQuickItem;
class QTimer;

/**
 * A GStreamer pipeline that renders into a QML item through qml6glsink.
 *
 * Today this drives the local camera preview. The conference video path reuses the
 * same sink attachment, so only the source end changes.
 */
class VideoPipeline : public QObject
{
    Q_OBJECT

public:
    explicit VideoPipeline(QObject *parent = nullptr);
    ~VideoPipeline() override;

    /**
     * Shows @p source in @p videoItem. Takes ownership of @p source, which must be
     * an unparented capture element. Returns false and reports on failure.
     */
    bool startCapture(QQuickItem *videoItem, GstElement *source);

    /** Shows a test pattern, used when there is no camera to show. */
    bool startTestPattern(QQuickItem *videoItem);

    void stop();
    bool isRunning() const;

Q_SIGNALS:
    void errorOccurred(const QString &message);

private:
    bool run(QQuickItem *videoItem, GstElement *source);
    void drainBus();

    GstElement *m_pipeline = nullptr;
    QTimer *m_busTimer = nullptr;
};
