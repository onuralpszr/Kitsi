// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>

#include <KAboutData>
#include <KLocalizedQmlContext>
#include <KLocalizedString>

#include <gst/gst.h>

#include "kitsi_version.h"

int main(int argc, char *argv[])
{
    gst_init(&argc, &argv);

    // qml6glsink only works on the OpenGL scene graph backend, so ask for it
    // before the first window is created.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);

    QApplication app(argc, argv);

    KLocalizedString::setApplicationDomain(QByteArrayLiteral("kitsi"));

    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(QStringLiteral("org.kde.desktop"));
    }

    KAboutData about(QStringLiteral("kitsi"), i18nc("@title", "Kitsi"), QStringLiteral(KITSI_VERSION_STRING),
        i18n("A native Jitsi Meet client for Plasma"), KAboutLicense::GPL_V3, i18n("© 2026 Onuralp SEZER"));
    about.addAuthor(QStringLiteral("Onuralp SEZER"), i18nc("@info:credit", "Maintainer"),
        QStringLiteral("thunderbirdtr@fedoraproject.org"));
    about.setDesktopFileName(QStringLiteral("io.github.onuralpszr.Kitsi"));
    QGuiApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("io.github.onuralpszr.Kitsi")));
    KAboutData::setApplicationData(about);

    // Creating the element forces the plugin to load, which is what registers
    // GstGLQt6VideoItem with QML.
    GstElement *probe = gst_element_factory_make("qml6glsink", nullptr);
    if (!probe) {
        qWarning("Kitsi needs the GStreamer qml6 plugin (qml6glsink) to show video.");
        return 1;
    }
    gst_object_unref(probe);

    QQmlApplicationEngine engine;
    KLocalization::setupLocalizedContext(&engine);

    engine.loadFromModule("org.kde.kitsi", "Main");
    if (engine.rootObjects().isEmpty()) {
        qWarning("Kitsi could not load its interface. Run with QT_LOGGING_RULES=\"qt.qml*=true\" for detail.");
        return 1;
    }

    return app.exec();
}
