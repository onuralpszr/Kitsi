// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mediadevices.h"

#include <QCryptographicHash>
#include <QVariantMap>

#include "kitsi_media_debug.h"

namespace {
/**
 * A stable identifier for a device.
 *
 * GStreamer has no device id of its own, and display names repeat when a machine
 * has two identical cameras, so the class and name are hashed together with the
 * position the monitor reported them in.
 */
QString identifierFor(GstDevice *device, int index)
{
    gchar *name = gst_device_get_display_name(device);
    gchar *deviceClass = gst_device_get_device_class(device);

    const QString seed = QStringLiteral("%1|%2|%3")
                             .arg(QString::fromUtf8(deviceClass ? deviceClass : ""),
                                 QString::fromUtf8(name ? name : ""), QString::number(index));

    g_free(name);
    g_free(deviceClass);

    return QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
}
}

MediaDevices::MediaDevices(QObject *parent)
    : QObject(parent)
{
    refresh();
}

MediaDevices::~MediaDevices()
{
    for (GstDevice *device : std::as_const(m_devices)) {
        gst_object_unref(device);
    }
    if (m_monitor) {
        gst_device_monitor_stop(m_monitor);
        gst_object_unref(m_monitor);
    }
}

void MediaDevices::refresh()
{
    for (GstDevice *device : std::as_const(m_devices)) {
        gst_object_unref(device);
    }
    m_devices.clear();

    if (!m_monitor) {
        m_monitor = gst_device_monitor_new();
        gst_device_monitor_add_filter(m_monitor, "Video/Source", nullptr);
        gst_device_monitor_add_filter(m_monitor, "Audio/Source", nullptr);
        if (!gst_device_monitor_start(m_monitor)) {
            qCWarning(KITSI_MEDIA) << "Could not start watching for capture devices";
            gst_object_unref(m_monitor);
            m_monitor = nullptr;
            Q_EMIT devicesChanged();
            return;
        }
    }

    GList *devices = gst_device_monitor_get_devices(m_monitor);
    for (GList *entry = devices; entry; entry = entry->next) {
        m_devices.append(GST_DEVICE(entry->data));
    }
    g_list_free(devices);

    qCDebug(KITSI_MEDIA) << "Found" << m_devices.size() << "capture devices";
    Q_EMIT devicesChanged();
}

QVariantList MediaDevices::devicesOfClass(const QString &prefix) const
{
    QVariantList result;
    QStringList seen;

    for (int i = 0; i < m_devices.size(); ++i) {
        GstDevice *device = m_devices.at(i);

        gchar *rawClass = gst_device_get_device_class(device);
        const QString deviceClass = QString::fromUtf8(rawClass ? rawClass : "");
        g_free(rawClass);

        if (!deviceClass.startsWith(prefix)) {
            continue;
        }

        gchar *rawName = gst_device_get_display_name(device);
        const QString name = QString::fromUtf8(rawName ? rawName : "");
        g_free(rawName);

        // The monitor lists the same hardware once per provider, so keep the first.
        if (seen.contains(name)) {
            continue;
        }
        seen.append(name);

        QVariantMap entry;
        entry.insert(QStringLiteral("id"), identifierFor(device, i));
        entry.insert(QStringLiteral("name"), name);
        result.append(entry);
    }

    return result;
}

QVariantList MediaDevices::cameras() const { return devicesOfClass(QStringLiteral("Video/Source")); }

QVariantList MediaDevices::microphones() const { return devicesOfClass(QStringLiteral("Audio/Source")); }

GstElement *MediaDevices::createSource(const QString &deviceId) const
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (identifierFor(m_devices.at(i), i) == deviceId) {
            return gst_device_create_element(m_devices.at(i), nullptr);
        }
    }
    return nullptr;
}
