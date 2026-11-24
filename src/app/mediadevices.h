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
    explicit MediaDevices(QObject *parent);
    ~MediaDevices() override;

    /** The one instance the interface and the call share. */
    static MediaDevices *instance();
    static MediaDevices *create(QQmlEngine *, QJSEngine *);

    /**
     * Lists the cameras behind a camera portal connection, taking ownership of @p fd.
     *
     * Inside a sandbox the cameras are only visible through the connection the portal
     * hands out, so the regular monitor never sees them.
     */
    void addPortalCameras(int fd);

    QVariantList cameras() const;
    QVariantList microphones() const;

    /** Rescans. Called automatically on construction. */
    Q_INVOKABLE void refresh();

    /**
     * Creates a capture element for @p deviceId, or nullptr when the device is gone.
     * Ownership passes to the caller.
     */
    GstElement *createSource(const QString &deviceId) const;

    /**
     * Creates a camera for @p deviceId that produces raw video at a usable size and
     * rate, or nullptr when the device is gone. Ownership passes to the caller.
     *
     * Left to itself a camera negotiates the first format both ends can agree on,
     * which on a typical webcam is the largest uncompressed one: 1920x1080 at five
     * frames a second. Picking the format deliberately is what makes the picture
     * move. @p maxHeight caps how tall a picture is worth asking for.
     */
    GstElement *createCamera(const QString &deviceId, int maxHeight = 720) const;

    /**
     * Creates a camera for @p deviceId that takes whatever format the device is
     * already producing, for when asking for a particular one was refused.
     */
    GstElement *createCameraAsIs(const QString &deviceId) const;

    /**
     * The PipeWire node a camera lives on, or an empty string when it has none.
     *
     * The portal hands back a connection rather than a device, so this is how the
     * camera the user picked is found again on the other side of it.
     */
    QString nodeNameFor(const QString &deviceId) const;

    /** The format to ask @p deviceId for, or null when the device is unknown. */
    GstCaps *preferredCapsFor(const QString &deviceId, int maxHeight = 720) const;

Q_SIGNALS:
    void devicesChanged();

private:
    QVariantList devicesOfClass(const QString &prefix) const;

    GstDeviceMonitor *m_monitor = nullptr;
    QList<GstDevice *> m_devices;
    GstDeviceProvider *m_portalProvider = nullptr;
    int m_portalFd = -1;
    bool m_stopPortalProvider = false;
};
