# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

cmake_minimum_required(VERSION 3.20)

project(kitsi VERSION 0.1.0 LANGUAGES CXX)

set(QT_MIN_VERSION 6.8.0)
set(KF_MIN_VERSION 6.10.0)
set(GSTREAMER_MIN_VERSION 1.26)

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMDeprecationSettings)
include(ECMQmlModule)
include(ECMAddAppIcon)
include(ECMInstallIcons)
include(ECMQtDeclareLoggingCategory)
include(KDEClangFormat)
include(KDEGitCommitHooks)
include(ECMAddTests)
include(FeatureSummary)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core Gui Widgets Qml Quick QuickControls2 Network WebSockets Xml Test DBus)
find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS CoreAddons I18n Config Kirigami Notifications)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GStreamer REQUIRED IMPORTED_TARGET
    gstreamer-1.0>=${GSTREAMER_MIN_VERSION}
    gstreamer-video-1.0>=${GSTREAMER_MIN_VERSION}
    gstreamer-gl-1.0>=${GSTREAMER_MIN_VERSION}
    gstreamer-sdp-1.0>=${GSTREAMER_MIN_VERSION}
    gstreamer-webrtc-1.0>=${GSTREAMER_MIN_VERSION}
)

ecm_set_disabled_deprecation_versions(
    QT 6.8.0
    KF 6.10.0
)

add_definitions(-DTRANSLATION_DOMAIN=\"kitsi\")

add_subdirectory(src)
add_subdirectory(tools)

if (BUILD_TESTING)
    add_subdirectory(autotests)
endif()

ecm_install_icons(ICONS icons/sc-apps-io.github.onuralpszr.Kitsi.svg DESTINATION ${KDE_INSTALL_ICONDIR})

install(FILES io.github.onuralpszr.Kitsi.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES io.github.onuralpszr.Kitsi.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})

ki18n_install(po)

file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES src/*.cpp src/*.h tools/*.cpp tools/*.h autotests/*.cpp autotests/*.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})
kde_configure_git_pre_commit_hook(CHECKS CLANG_FORMAT)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)

ecm_qt_install_logging_categories(
    EXPORT KITSI
    FILE kitsi.categories
    DESTINATION ${KDE_INSTALL_LOGGINGCATEGORIESDIR}
)
