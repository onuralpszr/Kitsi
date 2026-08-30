// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mediadevices.h"

#include <QCryptographicHash>
#include <QVariantList>
#include <QVariantMap>

#include "kitsi_media_debug.h"
#include "media/camerasource.h"

namespace {
/**
 * Something about a device that does not change between runs.
 *
 * The properties a device carries depend on which provider found it, so the first
 * one that is present wins. These all name the hardware rather than describe it,
 * which is what makes them worth saving.
 */
QString stableKeyFor(GstDevice *device)
{
    GstStructure *properties = gst_device_get_properties(device);
    if (!properties) {
        return QString();
    }

    QString key;
    for (const char *field : { "object.path", "node.name", "api.v4l2.path", "device.path", "api.alsa.path" }) {
        if (const gchar *value = gst_structure_get_string(properties, field)) {
            key = QString::fromUtf8(value);
            break;
        }
    }

    gst_structure_free(properties);
    return key;
}

/**
 * A stable identifier for a device.
 *
 * GStreamer has no device id of its own and display names repeat when a machine has
 * two identical cameras, so the class and name are hashed together with whatever the
 * provider knows about where the device actually is. Falling back to the position in
 * the list is a last resort, because that is exactly what stops a saved choice from
 * surviving a reboot.
 */
QString identifierFor(GstDevice *device, int index)
{
    gchar *name = gst_device_get_display_name(device);
    gchar *deviceClass = gst_device_get_device_class(device);

    QString key = stableKeyFor(device);
    if (key.isEmpty()) {
        key = QString::number(index);
    }

    const QString seed
        = QStringLiteral("%1|%2|%3")
              .arg(QString::fromUtf8(deviceClass ? deviceClass : ""), QString::fromUtf8(name ? name : ""), key);

    g_free(name);
    g_free(deviceClass);

    return QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
}

/** Orders devices so that the same machine always presents the same list. */
bool sortsBefore(GstDevice *left, GstDevice *right)
{
    const auto describe = [](GstDevice *device) {
        gchar *deviceClass = gst_device_get_device_class(device);
        gchar *name = gst_device_get_display_name(device);
        const QString text = QStringLiteral("%1|%2|%3")
                                 .arg(QString::fromUtf8(deviceClass ? deviceClass : ""),
                                     QString::fromUtf8(name ? name : ""), stableKeyFor(device));
        g_free(deviceClass);
        g_free(name);
        return text;
    };

    return describe(left) < describe(right);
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

    // The monitor hands devices back in whatever order its providers answered, so
    // they are sorted here to keep both the list and the saved choices settled.
    std::sort(m_devices.begin(), m_devices.end(), sortsBefore);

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

QString MediaDevices::nodeNameFor(const QString &deviceId) const
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (identifierFor(m_devices.at(i), i) != deviceId) {
            continue;
        }

        GstStructure *properties = gst_device_get_properties(m_devices.at(i));
        if (!properties) {
            return QString();
        }

        QString name;
        if (const gchar *value = gst_structure_get_string(properties, "node.name")) {
            name = QString::fromUtf8(value);
        }
        gst_structure_free(properties);
        return name;
    }
    return QString();
}

GstElement *MediaDevices::createCameraAsIs(const QString &deviceId) const
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (identifierFor(m_devices.at(i), i) != deviceId) {
            continue;
        }

        // The kind of picture, without a size or a rate: enough for pipewiresrc to
        // negotiate, loose enough for a device somebody else opened first.
        GstCaps *offered = gst_device_get_caps(m_devices.at(i));
        GstCaps *wanted = CameraSource::anyFormatLike(offered);
        if (offered) {
            gst_caps_unref(offered);
        }

        gchar *text = wanted ? gst_caps_to_string(wanted) : g_strdup("(nothing suitable)");
        qCDebug(KITSI_MEDIA) << "Taking the camera as it is:" << text;
        g_free(text);

        return CameraSource::wrap(gst_device_create_element(m_devices.at(i), nullptr), wanted);
    }
    return nullptr;
}

GstCaps *MediaDevices::preferredCapsFor(const QString &deviceId, int maxHeight) const
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (identifierFor(m_devices.at(i), i) != deviceId) {
            continue;
        }

        GstCaps *offered = gst_device_get_caps(m_devices.at(i));
        GstCaps *wanted = CameraSource::bestFormat(offered, maxHeight);
        if (offered) {
            gst_caps_unref(offered);
        }
        return wanted;
    }
    return nullptr;
}

GstElement *MediaDevices::createCamera(const QString &deviceId, int maxHeight) const
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (identifierFor(m_devices.at(i), i) != deviceId) {
            continue;
        }

        GstElement *source = gst_device_create_element(m_devices.at(i), nullptr);
        if (!source) {
            return nullptr;
        }

        GstCaps *offered = gst_device_get_caps(m_devices.at(i));
        GstCaps *wanted = CameraSource::bestFormat(offered, maxHeight);
        if (offered) {
            gst_caps_unref(offered);
        }

        if (wanted) {
            gchar *text = gst_caps_to_string(wanted);
            qCDebug(KITSI_MEDIA) << "Asking the camera for" << text;
            g_free(text);
        } else {
            qCWarning(KITSI_MEDIA) << "The camera offered no format worth choosing, letting it decide";
        }

        return CameraSource::wrap(source, wanted);
    }
    return nullptr;
}
