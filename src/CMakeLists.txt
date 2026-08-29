# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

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
    sdp/jinglesdp.cpp
    sdp/jinglesdp.h
    ${kitsi_debug_SRCS}
)

target_include_directories(kitsicore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
)

target_link_libraries(kitsicore PUBLIC
    Qt6::Core
    Qt6::Network
    Qt6::WebSockets
    Qt6::Xml
)

add_executable(kitsi)

ecm_add_qml_module(kitsi
    URI org.kde.kitsi
    VERSION 1.0
)

target_sources(kitsi PRIVATE
    main.cpp
    media/videopipeline.cpp
    media/videopipeline.h
)

ecm_target_qml_sources(kitsi SOURCES
    qml/Main.qml
)

target_link_libraries(kitsi PRIVATE
    kitsicore
    Qt6::Gui
    Qt6::Widgets
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    KF6::CoreAddons
    KF6::I18n
    KF6::I18nQml
    KF6::ConfigCore
    PkgConfig::GStreamer
)

install(TARGETS kitsi ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
