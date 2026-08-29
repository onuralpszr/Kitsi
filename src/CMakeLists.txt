# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

add_executable(kitsi)

ecm_add_qml_module(kitsi
    URI org.kde.kitsi
    VERSION 1.0
)

ecm_qt_declare_logging_category(kitsi_debug_SRCS
    HEADER kitsi_debug.h
    IDENTIFIER KITSI_MEDIA
    CATEGORY_NAME org.kde.kitsi.media
    DESCRIPTION "Kitsi media pipeline"
    EXPORT KITSI
)

target_sources(kitsi PRIVATE
    main.cpp
    media/videopipeline.cpp
    media/videopipeline.h
    ${kitsi_debug_SRCS}
)

target_include_directories(kitsi PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

ecm_target_qml_sources(kitsi SOURCES
    qml/Main.qml
)

target_link_libraries(kitsi PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    KF6::CoreAddons
    KF6::I18n
    KF6::I18nQml
    Qt6::Widgets
    KF6::ConfigCore
    PkgConfig::GStreamer
)

install(TARGETS kitsi ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
