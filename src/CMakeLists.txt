# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

include(ECMSetupVersion)
ecm_setup_version(${PROJECT_VERSION} VARIABLE_PREFIX KITSI VERSION_HEADER kitsi_version.h)

ecm_qt_declare_logging_category(kitsi_debug_SRCS
    HEADER kitsi_media_debug.h
    IDENTIFIER KITSI_MEDIA
    CATEGORY_NAME org.kde.kitsi.media
    DESCRIPTION "Kitsi media pipeline"
    EXPORT KITSI
)

ecm_qt_declare_logging_category(kitsi_debug_SRCS
    HEADER kitsi_xmpp_debug.h
    IDENTIFIER KITSI_XMPP
    CATEGORY_NAME org.kde.kitsi.xmpp
    DESCRIPTION "Kitsi XMPP signaling"
    EXPORT KITSI
)

ecm_qt_declare_logging_category(kitsi_debug_SRCS
    HEADER kitsi_jitsi_debug.h
    IDENTIFIER KITSI_JITSI
    CATEGORY_NAME org.kde.kitsi.jitsi
    DESCRIPTION "Kitsi conference control"
    EXPORT KITSI
)

# Shared between the application and the protocol probe.
add_library(kitsicore STATIC)

target_sources(kitsicore PRIVATE
    xmpp/xmppsocket.cpp
    xmpp/xmppsocket.h
    xmpp/xmppclient.cpp
    xmpp/xmppclient.h
    jitsi/jitsiconference.cpp
    jitsi/jitsiconference.h
    jitsi/colibrichannel.cpp
    jitsi/colibrichannel.h
    sdp/jinglesdp.cpp
    sdp/jinglesdp.h
    portal/cameraportal.cpp
    portal/cameraportal.h
    portal/screenportal.cpp
    portal/screenportal.h
    media/camerasource.cpp
    media/camerasource.h
    media/mediasession.cpp
    media/mediasession.h
    ${kitsi_debug_SRCS}
)

target_include_directories(kitsicore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
)

# The GStreamer WebRTC API is explicitly marked unstable and warns without this.
target_compile_definitions(kitsicore PUBLIC GST_USE_UNSTABLE_API)

target_link_libraries(kitsicore PUBLIC
    Qt6::Core
    Qt6::DBus
    Qt6::Network
    Qt6::WebSockets
    Qt6::Xml
    KF6::I18n
    PkgConfig::GStreamer
)

add_executable(kitsi)

ecm_add_qml_module(kitsi
    URI org.kde.kitsi
    VERSION 1.0
)

target_sources(kitsi PRIVATE
    main.cpp
    app/conferencecontroller.cpp
    app/conferencecontroller.h
    app/conferencemodels.cpp
    app/conferencemodels.h
    app/gravatar.cpp
    app/gravatar.h
    app/mediadevices.cpp
    app/mediadevices.h
    media/videopipeline.cpp
    media/videopipeline.h
)

ecm_target_qml_sources(kitsi SOURCES
    qml/Main.qml
    qml/PrejoinPage.qml
    qml/ConferencePage.qml
    qml/CallControl.qml
    qml/SettingsDialog.qml
)

# The generated QML type registration includes these headers by bare name.
target_include_directories(kitsi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app
    ${CMAKE_CURRENT_SOURCE_DIR}/media
)

target_link_libraries(kitsi PRIVATE
    kitsicore
    Qt6::Gui
    Qt6::Widgets
    Qt6::DBus
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    KF6::CoreAddons
    KF6::I18n
    KF6::I18nQml
    KF6::ConfigCore
    KF6::Kirigami
    PkgConfig::GStreamer
)

install(TARGETS kitsi ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
