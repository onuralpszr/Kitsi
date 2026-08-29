// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QVariantList>

#include <gst/gst.h>

/**
 * The cameras and microphones GStreamer can see.
 *
 * Enumeration goes through GstDeviceMonitor rather than QtMultimedia, because the
 * elements it hands back plug straight into the capture pipeline. On a PipeWire
 * session every device comes back as a pipewiresrc.
 */
class MediaDevices : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList microphones READ microphones NOTIFY devicesChanged)

public:
    explicit MediaDevices(QObject *parent = nullptr);
    ~MediaDevices() override;

    QVariantList cameras() const;
    QVariantList microphones() const;

    /** Rescans. Called automatically on construction. */
    Q_INVOKABLE void refresh();

    /**
     * Creates a capture element for @p deviceId, or nullptr when the device is gone.
     * Ownership passes to the caller.
     */
    GstElement *createSource(const QString &deviceId) const;

Q_SIGNALS:
    void devicesChanged();

private:
    QVariantList devicesOfClass(const QString &prefix) const;

    GstDeviceMonitor *m_monitor = nullptr;
    QList<GstDevice *> m_devices;
};
